/* minuser.dll: the window manager of a process that has the screen to itself.
 *
 * On a phone this DLL works together with a desktop process and win32k; here every window, queue and timer is the
 * process's own, and what comes from outside -- the screen's size, touches, keys -- comes from Vindu. */
#define _USER32_
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include "../vindu.h"
#include <intrin.h>
#include <windowsx.h>

typedef struct Class { struct Class *next; ATOM atom; WNDCLASSEXW c; WCHAR name[128]; } Class;
typedef struct Prop { struct Prop *next; WCHAR name[80]; ATOM atom; HANDLE value; } Prop;
typedef struct Wnd {
    HWND h, parent, owner;
    Class *cls;
    WNDPROC proc;
    DWORD style, ex, tid, band;
    LONG_PTR user, id;
    HINSTANCE inst;
    RECT r;
    WCHAR text[128];
    DWORD inputTo;          /* the thread that sees the window's pointers first (DirectManipulation's), and what it says of each message */
    DWORD (WINAPI *decide)(const MSG *m, void *context);
    void *decideContext;
    Prop *props;
    BYTE *extra;
    BOOL dead, active;
    BYTE paint;             /* what WM_PAINT is owed for: 1 it was asked for (RDW_INTERNALPAINT), 2 something is invalid */
} Wnd;
typedef struct Msg { struct Msg *next; MSG m; struct Sent *sent; struct Queue *owner; BOOL settled; POINTER_INFO info; } Msg;  /* info: a pointer message's; owner: a pointer message on its way through another thread, whose window it is for */
typedef struct Sent { HANDLE done; LRESULT result; DWORD from; SENDASYNCPROC cb; ULONG_PTR data; BOOL wait; } Sent;
typedef struct Timer { struct Timer *next; HWND h; UINT_PTR id; UINT ms; ULONGLONG due; TIMERPROC proc; BOOL told; } Timer;
#define MAXPTR 16
typedef struct Queue {
    struct Queue *next;
    DWORD tid;
    HANDLE event;
    Msg *first, *last, *sentFirst, *sentLast;
    Timer *timers;
    BOOL quit, paint;       /* paint: some window may be owed a WM_PAINT */
    int quitCode, inSend;
    HWND focus, active, capture;
    MSG cur;
    LPARAM extra;
    DPI_AWARENESS_CONTEXT dpi;
    HANDLE port;            /* a completion port that CoreMessaging posts to from anywhere; it wakes this thread too */
    DWORD fresh;            /* kinds (QS_) of what has come since the thread last looked: a wait ends by these, not by what lies there known */
    BOOL paintTold;         /* the owed WM_PAINT is among what it knows of */
    Msg *heldFirst, *heldLast;  /* pointer messages for other threads' windows that this one has not decided on */
    Msg *asked;             /* the message that is being decided on */
    POINTER_INFO seen[MAXPTR];  /* each pointer as it was when the last message of it that this thread has read came */
    HWND told, idle;        /* who hears of that, by message 0x60 with 1; and who wants 0x60 with 0 once there is nothing else */
} Queue;

#define MAXWND 1024
static CRITICAL_SECTION g_cs;
static Wnd *g_wnd[MAXWND];
static Class *g_classes;
static Queue *g_queues;
static DWORD g_tls;
static UINT_PTR g_nextTimer = 0x7000;
static VINDU_SCREEN g_screen = {720, 1280, 192, 60};
static HWND g_desktop, g_foreground;
static ATOM g_nextAtom = 0xC100;
static HANDLE g_inputThread;
/* TALK=1 tools/build-guest.sh minuser: every message is logged */
#ifdef TALKS
#define TALK vlog
#else
#define TALK(...) ((void)0)
#endif
#define MONITOR ((HMONITOR)0x10001)
#define WM_VINDU_BACK 0x7EFF
#define WM_VINDU_KEYBOARD 0x7EFE
#define LOCK EnterCriticalSection(&g_cs)
#define UNLOCK LeaveCriticalSection(&g_cs)

static void *zalloc(SIZE_T n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void zfree(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }
static int same(const WCHAR *a, const WCHAR *b) { return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL; }
static void copyw(WCHAR *d, const WCHAR *s, int n) { int i = 0; if (s) for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static int lenw(const WCHAR *s) { int n = 0; if (s) while (s[n]) n++; return n; }

static Queue *queueOf(DWORD tid) {
    Queue *q;
    for (q = g_queues; q; q = q->next) if (q->tid == tid) return q;
    return NULL;
}
static Queue *myQueue(void) {
    Queue *q = (Queue *)TlsGetValue(g_tls);
    if (!q) {
        q = (Queue *)zalloc(sizeof *q);
        q->tid = GetCurrentThreadId();
        q->event = CreateEventW(NULL, FALSE, FALSE, NULL);
        q->dpi = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE;
        LOCK;
        q->next = g_queues;
        g_queues = q;
        UNLOCK;
        TlsSetValue(g_tls, q);
        ((void **)NtCurrentTeb())[16] = q;  /* Win32ThreadInfo: a thread that has to do with windows */
    }
    return q;
}
static Wnd *get(HWND h) {
    UINT_PTR i = ((UINT_PTR)h & 0xFFFF) / 2;
    Wnd *w = i < MAXWND ? g_wnd[i] : NULL;
    if (!w || w->h != h) { SetLastError(ERROR_INVALID_WINDOW_HANDLE); return NULL; }
    return w;
}

/* ---- atoms and registered messages ---- */
typedef struct Name { struct Name *next; ATOM a; WCHAR n[128]; } Name;
static Name *g_names;
static ATOM intern(const WCHAR *s) {
    Name *n;
    LOCK;
    for (n = g_names; n; n = n->next) if (same(n->n, s)) break;
    if (!n) {
        n = (Name *)zalloc(sizeof *n);
        n->a = g_nextAtom++;
        copyw(n->n, s, 128);
        n->next = g_names;
        g_names = n;
    }
    UNLOCK;
    return n->a;
}
static ATOM internA(const char *s) {
    WCHAR w[128];
    if (!MultiByteToWideChar(CP_ACP, 0, s, -1, w, 128)) w[0] = 0;
    return intern(w);
}
static const WCHAR *atomName(ATOM a) {
    Name *n;
    for (n = g_names; n; n = n->next) if (n->a == a) return n->n;
    return NULL;
}
UINT WINAPI RegisterWindowMessageW(LPCWSTR s) { return intern(s); }
UINT WINAPI RegisterWindowMessageA(LPCSTR s) { return internA(s); }
UINT WINAPI RegisterClipboardFormatW(LPCWSTR s) { return intern(s); }
UINT WINAPI RegisterClipboardFormatA(LPCSTR s) { return internA(s); }
int WINAPI GetClipboardFormatNameW(UINT f, LPWSTR b, int n) { const WCHAR *s = atomName((ATOM)f); copyw(b, s, n); return lenw(b); }

/* ---- classes ---- */
static Class *findClass(LPCWSTR n) {
    Class *c;
    for (c = g_classes; c; c = c->next) if (IS_INTRESOURCE(n) ? c->atom == (ATOM)(UINT_PTR)n : same(c->name, n)) return c;
    return NULL;
}
ATOM WINAPI RegisterClassExW(const WNDCLASSEXW *k) {
    Class *c;
    LOCK;
    c = IS_INTRESOURCE(k->lpszClassName) ? NULL : findClass(k->lpszClassName);
    if (c) { UNLOCK; SetLastError(ERROR_CLASS_ALREADY_EXISTS); return 0; }
    c = (Class *)zalloc(sizeof *c);
    c->c = *k;
    if (IS_INTRESOURCE(k->lpszClassName)) copyw(c->name, atomName((ATOM)(UINT_PTR)k->lpszClassName), 128);
    else copyw(c->name, k->lpszClassName, 128);
    c->c.lpszClassName = c->name;
    c->atom = intern(c->name);
    c->next = g_classes;
    g_classes = c;
    UNLOCK;
    return c->atom;
}
ATOM WINAPI RegisterClassW(const WNDCLASSW *k) {
    WNDCLASSEXW x;
    x.cbSize = sizeof x; x.style = k->style; x.lpfnWndProc = k->lpfnWndProc; x.cbClsExtra = k->cbClsExtra; x.cbWndExtra = k->cbWndExtra;
    x.hInstance = k->hInstance; x.hIcon = k->hIcon; x.hCursor = k->hCursor; x.hbrBackground = k->hbrBackground;
    x.lpszMenuName = k->lpszMenuName; x.lpszClassName = k->lpszClassName; x.hIconSm = NULL;
    return RegisterClassExW(&x);
}
BOOL WINAPI UnregisterClassW(LPCWSTR n, HINSTANCE i) { return TRUE; }
BOOL WINAPI GetClassInfoExW(HINSTANCE i, LPCWSTR n, LPWNDCLASSEXW o) {
    Class *c = findClass(n);
    if (!c) { SetLastError(ERROR_CLASS_DOES_NOT_EXIST); return FALSE; }
    *o = c->c;
    return c->atom;
}
BOOL WINAPI GetClassInfoW(HINSTANCE i, LPCWSTR n, LPWNDCLASSW o) {
    Class *c = findClass(n);
    if (!c) { SetLastError(ERROR_CLASS_DOES_NOT_EXIST); return FALSE; }
    memcpy(o, &c->c.style, sizeof *o);
    return c->atom;
}
int WINAPI GetClassNameW(HWND h, LPWSTR b, int n) { Wnd *w = get(h); if (!w) return 0; copyw(b, w->cls->name, n); return lenw(b); }
UINT WINAPI RealGetWindowClassW(HWND h, LPWSTR b, UINT n) { return GetClassNameW(h, b, n); }

/* ---- messages ---- */
static LRESULT call(Wnd *w, UINT m, WPARAM a, LPARAM b) { TALK("minuser: %x gets %x (%x, %x)", w->h, m, a, b); return w->proc ? w->proc(w->h, m, a, b) : 0; }
LRESULT WINAPI CallWindowProcW(WNDPROC p, HWND h, UINT m, WPARAM a, LPARAM b) { return p(h, m, a, b); }

static void wake(Queue *q) { SetEvent(q->event); }
static void append(Msg **first, Msg **last, Msg *m) { if (*last) (*last)->next = m; else *first = m; *last = m; }

static DWORD kindOf(UINT m) {
    if (m >= 0x0240 && m <= 0x0257) return QS_POINTER | QS_TOUCH;
    if (m >= WM_KEYFIRST && m <= WM_KEYLAST) return QS_KEY;
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) return QS_MOUSE;
    return QS_POSTMESSAGE | QS_ALLPOSTMESSAGE;
}
static DWORD kindsOf(UINT lo, UINT hi) {  /* those that a look for these messages may find */
    DWORD k = QS_POSTMESSAGE | QS_ALLPOSTMESSAGE;
    if (!lo && !hi) return ~0u;
    if (lo <= 0x0257 && hi >= 0x0240) k |= QS_POINTER | QS_TOUCH;
    if (lo <= WM_KEYLAST && hi >= WM_KEYFIRST) k |= QS_KEY;
    if (lo <= WM_MOUSELAST && hi >= WM_MOUSEFIRST) k |= QS_MOUSE;
    if (lo <= WM_PAINT && hi >= WM_PAINT) k |= QS_PAINT;
    if (lo <= WM_TIMER && hi >= WM_TIMER) k |= QS_TIMER;
    return k;
}
static BOOL post(Queue *q, HWND h, UINT m, WPARAM a, LPARAM b, Sent *s) {
    Msg *n = (Msg *)zalloc(sizeof *n);
    if (!n) return FALSE;
    TALK("minuser: post %x to %x (%x, %x) from %x to %x", m, h, a, b, GetCurrentThreadId(), q->tid);
    n->m.hwnd = h; n->m.message = m; n->m.wParam = a; n->m.lParam = b; n->m.time = GetTickCount();
    n->sent = s;
    LOCK;
    if (s) append(&q->sentFirst, &q->sentLast, n); else append(&q->first, &q->last, n);
    q->fresh |= s ? QS_SENDMESSAGE : kindOf(m);
    UNLOCK;
    wake(q);
    return TRUE;
}
/* What was posted to the port: with key 1 comes a node, which goes to the list that CoreMessaging keeps for the thread (its
   address is in the TEB); the window it named gets a message when the list was empty. */
LONG NTAPI NtCreateIoCompletion(HANDLE *h, ACCESS_MASK a, void *oa, ULONG threads);
LONG NTAPI NtRemoveIoCompletionEx(HANDLE h, void *info, ULONG n, ULONG *got, LARGE_INTEGER *timeout, BOOLEAN alertable);
static void drain(Queue *q) {
    struct { ULONG_PTR key; void **node; LONG status; ULONG_PTR info; } c;
    ULONG n;
    LARGE_INTEGER now = {0};
    while (q->port && NtRemoveIoCompletionEx(q->port, &c, 1, &n, &now, FALSE) == 0 && n) {
        void **list = *(void ***)((BYTE *)NtCurrentTeb() + 0x7C0);
        if (c.key != 1 || !c.node || !list) continue;
        *c.node = list[1];
        list[1] = c.node;
        if (!*c.node && q->told) post(q, q->told, 0x60, 1, 0, NULL);
    }
}
HANDLE WINAPI ord_2612(HWND h) {
    Queue *q = myQueue();
    if (!q->port) NtCreateIoCompletion(&q->port, 0x1F0003, NULL, 1);
    q->told = h;
    return q->port;
}
BOOL WINAPI ord_2613(HWND h) { Queue *q = myQueue(); if (q->told == h) q->told = NULL; return TRUE; }
DWORD WINAPI ord_2582(HWND h) {
    Wnd *w = get(h);
    Queue *q = w ? queueOf(w->tid) : NULL;
    if (!q) return 0;
    q->idle = h;
    q->fresh |= QS_POSTMESSAGE;
    wake(q);
    return 2;
}
static BOOL doSent(Queue *q) {  /* the messages other threads sent: handled whenever this one waits or looks */
    BOOL any = FALSE;
    for (;;) {
        Msg *m;
        Wnd *w;
        LRESULT r;
        LOCK;
        m = q->sentFirst;
        if (m && !(q->sentFirst = m->next)) q->sentLast = NULL;
        UNLOCK;
        if (!m) return any;
        any = TRUE;
        w = get(m->m.hwnd);
        q->inSend++;
        r = w ? call(w, m->m.message, m->m.wParam, m->m.lParam) : 0;
        q->inSend--;
        if (m->sent) {
            if (m->sent->wait) { m->sent->result = r; SetEvent(m->sent->done); }
            else { if (m->sent->cb) m->sent->cb(m->m.hwnd, m->m.message, m->sent->data, r); zfree(m->sent); }
        }
        zfree(m);
    }
}
LRESULT WINAPI SendMessageW(HWND h, UINT m, WPARAM a, LPARAM b) {
    Wnd *w = get(h);
    Queue *q, *me = myQueue();
    Sent s = {0};
    if (!w) return 0;
    if (w->tid == me->tid) return call(w, m, a, b);
    q = queueOf(w->tid);
    if (!q) return 0;
    s.done = CreateEventW(NULL, TRUE, FALSE, NULL);
    s.wait = TRUE;
    s.from = me->tid;
    post(q, h, m, a, b, &s);
    for (;;) {
        HANDLE e[2];
        e[0] = s.done; e[1] = me->event;
        if (WaitForMultipleObjects(2, e, FALSE, INFINITE) == WAIT_OBJECT_0) break;
        doSent(me);
    }
    wake(me);
    CloseHandle(s.done);
    return s.result;
}
LRESULT WINAPI SendMessageTimeoutW(HWND h, UINT m, WPARAM a, LPARAM b, UINT f, UINT t, PDWORD_PTR r) {
    LRESULT v;
    if (!get(h)) return 0;
    v = SendMessageW(h, m, a, b);
    if (r) *r = v;
    return 1;
}
BOOL WINAPI SendNotifyMessageW(HWND h, UINT m, WPARAM a, LPARAM b) {
    Wnd *w = get(h);
    Sent *s;
    if (!w) return FALSE;
    if (w->tid == GetCurrentThreadId()) { call(w, m, a, b); return TRUE; }
    s = (Sent *)zalloc(sizeof *s);
    return queueOf(w->tid) && post(queueOf(w->tid), h, m, a, b, s);
}
BOOL WINAPI SendMessageCallbackW(HWND h, UINT m, WPARAM a, LPARAM b, SENDASYNCPROC cb, ULONG_PTR d) {
    Wnd *w = get(h);
    Sent *s;
    if (!w) return FALSE;
    /* A phone's user32 does not call a window of the same thread here and now, and CoreMessaging counts on it. */
    s = (Sent *)zalloc(sizeof *s);
    s->cb = cb; s->data = d;
    return queueOf(w->tid) && post(queueOf(w->tid), h, m, a, b, s);
}
BOOL WINAPI PostMessageW(HWND h, UINT m, WPARAM a, LPARAM b) {
    Wnd *w;
    if (h == HWND_BROADCAST) return TRUE;
    if (!h) return post(myQueue(), NULL, m, a, b, NULL);
    w = get(h);
    return w && queueOf(w->tid) && post(queueOf(w->tid), h, m, a, b, NULL);
}
BOOL WINAPI PostThreadMessageW(DWORD tid, UINT m, WPARAM a, LPARAM b) {
    Queue *q;
    if (tid == GetCurrentThreadId()) myQueue();
    q = queueOf(tid);
    if (!q) { SetLastError(ERROR_INVALID_THREAD_ID); return FALSE; }
    return post(q, NULL, m, a, b, NULL);
}
void WINAPI PostQuitMessage(int code) { Queue *q = myQueue(); q->quit = TRUE; q->quitCode = code; q->fresh |= QS_POSTMESSAGE; wake(q); }

/* ---- pointers that another thread sees first ----
   DirectManipulation, which scrolls, takes the pointers of a thread into one of its own: there each message gets one of four answers. A
   finger that scrolls never reaches the app's window, one that taps does, a little later. */
enum { IMMEDIATE, REASSIGN, DISCARD, RETAIN };  /* for that thread itself; to whose window it is; to nobody; to be said later (#2505) */
static void settle(Msg *m, DWORD answer) {  /* m is in no list any more; LOCK held */
    if (answer == REASSIGN) {
        Queue *q = m->owner;
        m->owner = NULL; m->next = NULL; m->settled = FALSE;
        append(&q->first, &q->last, m);
        q->fresh |= kindOf(m->m.message);
        wake(q);
    } else zfree(m);
}
/* A thread that asks about a pointer is told of the message that it has at hand: the finger may long be up again. */
static void pointerSeen(Queue *q, const Msg *m) {
    int i, room = 0;
    if (!m->info.pointerId) return;
    for (i = MAXPTR - 1; i >= 0; i--) {
        if (q->seen[i].pointerId == m->info.pointerId) { q->seen[i] = m->info; return; }
        if (!q->seen[i].pointerId || (q->seen[i].pointerFlags & POINTER_FLAG_UP)) room = i;
    }
    q->seen[room] = m->info;
}
static void decide(Queue *q) {
    for (;;) {
        Msg *m, *p = NULL;
        Wnd *w;
        DWORD answer;
        LOCK;
        for (m = q->first; m && (!m->owner || m->settled); p = m, m = m->next) {}
        q->asked = m;
        UNLOCK;
        if (!m) return;
        w = get(m->m.hwnd);
        pointerSeen(q, m);
        answer = w && w->decide ? w->decide(&m->m, w->decideContext) : REASSIGN;
        TALK("minuser: pointer message %x, answer %u", m->m.message, answer, 0, 0);
        LOCK;
        if (answer == IMMEDIATE) m->settled = TRUE;
        else {
            for (p = NULL; (p ? p->next : q->first) != m; p = p ? p->next : q->first) {}
            if (p) p->next = m->next; else q->first = m->next;
            if (q->last == m) q->last = p;
            m->next = NULL;
            if (answer == RETAIN) append(&q->heldFirst, &q->heldLast, m); else settle(m, answer);
        }
        UNLOCK;
    }
}
BOOL WINAPI ord_2505(const MSG *m, DWORD answer) {  /* a held message, and those before it, have their answer now */
    Queue *q = myQueue();
    Msg *x;
    BOOL last = FALSE;
    LOCK;
    for (x = q->heldFirst; x && !(x->m.hwnd == m->hwnd && x->m.message == m->message && x->m.wParam == m->wParam && x->m.lParam == m->lParam && x->m.time == m->time); x = x->next) {}
    if (x && answer != RETAIN)
        do {
            Msg *f = q->heldFirst;
            last = f == x;
            if (!(q->heldFirst = f->next)) q->heldLast = NULL;
            settle(f, answer);
        } while (!last);
    UNLOCK;
    if (!x) SetLastError(ERROR_INVALID_PARAMETER);
    return x != NULL;
}
BOOL WINAPI ord_2503(DWORD to, DWORD (WINAPI *f)(const MSG *, void *), void *context, HWND from, DWORD what, DWORD zero) {
    Wnd *w = get(from);
    vlog("minuser: the pointers of %x go to thread %x first", from, to);
    if (!w || !f) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    LOCK;
    w->inputTo = to; w->decide = f; w->decideContext = context;
    UNLOCK;
    return TRUE;
}
BOOL WINAPI ord_2504(HWND from, DWORD answer) {
    Wnd *w = get(from);
    Queue *to;
    Msg **p, *m;
    if (!w || !w->decide) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    LOCK;
    to = queueOf(w->inputTo);
    w->decide = NULL; w->inputTo = 0;
    if (to) {
        for (p = &to->heldFirst; (m = *p) != NULL;) if (m->m.hwnd == from) { *p = m->next; settle(m, answer); } else p = &m->next;
        to->heldLast = NULL;
        for (m = to->heldFirst; m; m = m->next) to->heldLast = m;
    }
    UNLOCK;
    return TRUE;
}
/* Who hears of every message before and after its window. */
static BOOL (WINAPI *g_before)(const MSG *m, LRESULT *r);
static void (WINAPI *g_after)(LRESULT r, BOOL handled, const MSG *m);
BOOL WINAPI ord_2587(BOOL on, void *before, void *after) {
    g_before = on ? (BOOL (WINAPI *)(const MSG *, LRESULT *))before : NULL;
    g_after = on ? (void (WINAPI *)(LRESULT, BOOL, const MSG *))after : NULL;
    return TRUE;
}
BOOL WINAPI ord_2516(UINT n, const UINT *ids, const void *what) { return TRUE; }  /* what these pointers do now; nobody else asks */
static BOOL postPointer(HWND h, UINT m, WPARAM a, LPARAM b, const POINTER_INFO *info) {
    Wnd *w = get(h);
    Queue *q = w ? queueOf(w->tid) : NULL, *to = q && w->decide ? queueOf(w->inputTo) : NULL;
    Msg *l;
    if (!q) return FALSE;
    LOCK;
    if (!to || to == q) to = q, q = NULL;
    l = to->last;
    if (m == WM_POINTERUPDATE && l && l->m.message == m && l->m.hwnd == h && l->m.wParam == a && l->owner == q && !l->settled && l != to->asked) {
        l->m.lParam = b; l->m.time = GetTickCount(); l->info = *info;  /* a move that nobody has read yet goes on to here */
        l->m.pt.x = info->ptPixelLocation.x; l->m.pt.y = info->ptPixelLocation.y;
    } else {
        post(to, h, m, a, b, NULL);
        to->last->owner = q;
        to->last->info = *info;
    }
    UNLOCK;
    return TRUE;
}

static BOOL fits(const MSG *m, HWND h, UINT lo, UINT hi) {
    if (h == (HWND)-1 ? m->hwnd != NULL : (h && m->hwnd != h)) return FALSE;
    return (!lo && !hi) || (m->message >= lo && m->message <= hi);
}
static BOOL take(Queue *q, MSG *o, HWND h, UINT lo, UINT hi, BOOL remove, DWORD kinds) {
    Msg *m, *p = NULL;
    Timer *t, *best = NULL;
    drain(q);
    doSent(q);
    if (kindsOf(lo, hi) & kinds & QS_POINTER) decide(q);
    LOCK;
    for (m = q->first; m; p = m, m = m->next)
        if (fits(&m->m, h, lo, hi) && (kindOf(m->m.message) & kinds) && (!m->owner || m->settled)) {
            *o = m->m;
            pointerSeen(q, m);
            if (remove) {
                if (p) p->next = m->next; else q->first = m->next;
                if (q->last == m) q->last = p;
                q->cur = m->m;
                zfree(m);
            }
            UNLOCK;
            return TRUE;
        }
    if (q->quit && !q->first && (kinds & QS_POSTMESSAGE)) {
        memset(o, 0, sizeof *o);
        o->message = WM_QUIT; o->wParam = q->quitCode;
        if (remove) q->quit = FALSE;
        UNLOCK;
        return TRUE;
    }
    if (q->paint && (kinds & QS_PAINT) && ((!lo && !hi) || (lo <= WM_PAINT && hi >= WM_PAINT))) {
        int i;
        for (i = 1; i < MAXWND; i++) {
            Wnd *w = g_wnd[i];
            if (!w || !w->paint || w->tid != q->tid || w->dead || !(w->style & WS_VISIBLE) || (h && w->h != h)) continue;
            memset(o, 0, sizeof *o);
            o->hwnd = w->h; o->message = WM_PAINT; o->time = GetTickCount();
            if (remove) w->paint &= ~1, q->paintTold = FALSE;
            UNLOCK;
            return TRUE;
        }
        if (!h) q->paint = FALSE;
    }
    if (q->idle && (kinds & QS_POSTMESSAGE) && ((!lo && !hi) || (lo <= 0x60 && hi >= 0x60)) && (!h || h == q->idle)) {
        memset(o, 0, sizeof *o);
        o->hwnd = q->idle; o->message = 0x60; o->time = GetTickCount();
        q->idle = NULL;
        UNLOCK;
        return TRUE;
    }
    if ((kinds & QS_TIMER) && ((!lo && !hi) || (lo <= WM_TIMER && hi >= WM_TIMER))) {
        ULONGLONG now = GetTickCount64();
        for (t = q->timers; t; t = t->next) if (t->due <= now && (!h || t->h == h) && (!best || t->due < best->due)) best = t;
        if (best) {
            memset(o, 0, sizeof *o);
            o->hwnd = best->h; o->message = WM_TIMER; o->wParam = best->id; o->lParam = (LPARAM)best->proc; o->time = (DWORD)now;
            if (remove) best->due = now + best->ms, best->told = FALSE;
            UNLOCK;
            return TRUE;
        }
    }
    q->fresh &= ~(kindsOf(lo, hi) & kinds);  /* it has seen that there is nothing for it */
    UNLOCK;
    return FALSE;
}
static DWORD untilTimer(Queue *q, DWORD ms, BOOL told) {  /* told: those too that the thread knows to be due */
    ULONGLONG now = GetTickCount64();
    Timer *t;
    LOCK;
    for (t = q->timers; t; t = t->next) {
        DWORD left = t->due <= now ? 0 : (DWORD)(t->due - now);
        if (left < ms && (left || told || !t->told)) ms = left;
    }
    UNLOCK;
    return ms;
}
BOOL WINAPI PeekMessageW(LPMSG m, HWND h, UINT lo, UINT hi, UINT f) { return take(myQueue(), m, h, lo, hi, f & PM_REMOVE, HIWORD(f) ? HIWORD(f) : ~0u); }
BOOL WINAPI GetMessageW(LPMSG m, HWND h, UINT lo, UINT hi) {
    Queue *q = myQueue();
    while (!take(q, m, h, lo, hi, TRUE, ~0u)) {
        HANDLE e[2];
        e[0] = q->event; e[1] = q->port;
        WaitForMultipleObjects(q->port ? 2 : 1, e, FALSE, untilTimer(q, INFINITE, TRUE));
    }
    return m->message != WM_QUIT;
}
static BOOL paints(Queue *q) {
    BOOL any = FALSE;
    int i;
    if (!q->paint) return FALSE;
    LOCK;
    for (i = 1; i < MAXWND && !any; i++) any = g_wnd[i] && g_wnd[i]->paint && g_wnd[i]->tid == q->tid && !g_wnd[i]->dead && (g_wnd[i]->style & WS_VISIBLE);
    UNLOCK;
    return any;
}
static DWORD present(Queue *q) {  /* the kinds of all that is there; what the thread has not been told of is put down as fresh */
    DWORD k = 0;
    Timer *t;
    Msg *m;
    ULONGLONG now = GetTickCount64();
    BOOL paint;
    drain(q);
    paint = paints(q);
    LOCK;
    for (m = q->first; m; m = m->next) k |= kindOf(m->m.message);
    if (q->sentFirst) k |= QS_SENDMESSAGE;
    if (q->idle || q->quit) k |= QS_POSTMESSAGE;
    if (paint) {
        k |= QS_PAINT;
        if (!q->paintTold) q->fresh |= QS_PAINT, q->paintTold = TRUE;
    }
    for (t = q->timers; t; t = t->next)
        if (t->due <= now) {
            k |= QS_TIMER;
            if (!t->told) q->fresh |= QS_TIMER, t->told = TRUE;
        }
    UNLOCK;
    return k;
}
DWORD WINAPI MsgWaitForMultipleObjectsEx(DWORD n, const HANDLE *h, DWORD ms, DWORD mask, DWORD flags) {
    Queue *q = myQueue();
    HANDLE all[MAXIMUM_WAIT_OBJECTS];
    ULONGLONG end = ms == INFINITE ? ~0ull : GetTickCount64() + ms;
    DWORD i, r;
    if (n + 1 >= MAXIMUM_WAIT_OBJECTS) return WAIT_FAILED;
    for (i = 0; i < n; i++) all[i] = h[i];
    all[n] = q->event;
    all[n + 1] = q->port;
    for (;;) {
        ULONGLONG now = GetTickCount64();
        DWORD left = end == ~0ull ? INFINITE : end > now ? (DWORD)(end - now) : 0, t;
        if (n && !(flags & MWMO_WAITALL)) {  /* an object that is ready goes before a message */
            r = WaitForMultipleObjectsEx(n, all, FALSE, 0, flags & MWMO_ALERTABLE);
            if (r != WAIT_TIMEOUT) return r;
        }
        if (mask) {
            DWORD there = present(q);
            if ((flags & MWMO_INPUTAVAILABLE ? there : there & q->fresh) & (mask | QS_SENDMESSAGE)) return WAIT_OBJECT_0 + n;
            if (there) TALK("minuser: sleeps, though there is %x, for %x, flags %x, from %x", there, mask, flags, (UINT)(UINT_PTR)_ReturnAddress());
        }
        if (!left) return WAIT_TIMEOUT;
        t = mask ? untilTimer(q, left, FALSE) : left;
        r = WaitForMultipleObjectsEx(n + (q->port ? 2 : 1), all, FALSE, t, flags & MWMO_ALERTABLE);
        if (r != WAIT_TIMEOUT && r != WAIT_OBJECT_0 + n && r != WAIT_OBJECT_0 + n + 1) return r;
    }
}
DWORD WINAPI MsgWaitForMultipleObjects(DWORD n, const HANDLE *h, BOOL all, DWORD ms, DWORD mask) {
    return MsgWaitForMultipleObjectsEx(n, h, ms, mask, all ? MWMO_WAITALL : 0);
}
DWORD WINAPI MITWaitForMultipleObjectsEx(DWORD n, const HANDLE *h, BOOL all, DWORD ms, BOOL alertable) {
    return WaitForMultipleObjectsEx(n, h, all, ms, alertable);
}
BOOL WINAPI WaitMessage(void) { return MsgWaitForMultipleObjectsEx(0, NULL, INFINITE, QS_ALLINPUT, 0) != WAIT_FAILED; }
DWORD WINAPI ord_2541(UINT f) { Queue *q = myQueue(); DWORD k = present(q); return MAKELONG(k & q->fresh & f, k & f); }
DWORD WINAPI GetQueueStatus(UINT f) { DWORD k = ord_2541(f); myQueue()->fresh &= ~f; return k; }  /* the same, and what was new is no more */
BOOL WINAPI TranslateMessage(const MSG *m) { return FALSE; }  /* the input thread sends the characters itself */
LRESULT WINAPI DispatchMessageW(const MSG *m) {
    Wnd *w;
    LRESULT r = 0;
    BOOL handled = FALSE;
    if (m->message == WM_TIMER && m->lParam) { ((TIMERPROC)m->lParam)(m->hwnd, WM_TIMER, m->wParam, GetTickCount()); return 0; }
    if (!m->hwnd) return 0;
    if (m->message == WM_VINDU_BACK) {  /* on the window's thread, where the app's handlers want to be called */
        BOOL (WINAPI *back)(void) = (BOOL (WINAPI *)(void))GetProcAddress(GetModuleHandleW(L"vindurt.dll"), "VinduBack");
        if (!back || !back()) NtVinduTell(4, 0, 0);
        return 0;
    }
    if (m->message == WM_VINDU_KEYBOARD) {
        void (WINAPI *covers)(int) = (void (WINAPI *)(int))GetProcAddress(GetModuleHandleW(L"vindurt.dll"), "VinduKeyboard");
        if (covers) covers((int)m->lParam);
        return 0;
    }
    if (g_before && g_before(m, &r)) handled = TRUE;
    else { w = get(m->hwnd); r = w ? call(w, m->message, m->wParam, m->lParam) : 0; }
    if (g_after) g_after(r, handled, m);
    return r;
}
DWORD WINAPI InSendMessageEx(LPVOID r) { return myQueue()->inSend ? ISMEX_SEND : ISMEX_NOSEND; }
BOOL WINAPI InSendMessage(void) { return myQueue()->inSend != 0; }
LPARAM WINAPI GetMessageExtraInfo(void) { return myQueue()->extra; }
LPARAM WINAPI SetMessageExtraInfo(LPARAM l) { Queue *q = myQueue(); LPARAM o = q->extra; q->extra = l; return o; }
LONG WINAPI GetMessageTime(void) { return myQueue()->cur.time; }
DWORD WINAPI GetMessagePos(void) { return 0; }
BOOL WINAPI GetCurrentInputMessageSource(void *s) { ((DWORD *)s)[0] = 0; ((DWORD *)s)[1] = 0; return TRUE; }
BOOL WINAPI IsGUIThread(BOOL make) { if (make) myQueue(); return TlsGetValue(g_tls) != NULL; }

UINT_PTR WINAPI SetCoalescableTimer(HWND h, UINT_PTR id, UINT ms, TIMERPROC p, ULONG tolerance) {
    Wnd *w = h ? get(h) : NULL;
    Queue *q = w ? queueOf(w->tid) : myQueue();
    Timer *t;
    if (!q) return 0;
    LOCK;
    for (t = q->timers; t; t = t->next) if (t->h == h && t->id == id && (h || id)) break;
    if (!t) {
        t = (Timer *)zalloc(sizeof *t);
        t->h = h;
        t->id = h ? id : ++g_nextTimer;
        t->next = q->timers;
        q->timers = t;
    }
    t->ms = ms < 10 ? 10 : ms;
    t->due = GetTickCount64() + t->ms;
    t->told = FALSE;
    t->proc = p;
    id = t->id;
    UNLOCK;
    wake(q);
    return id ? id : 1;
}
UINT_PTR WINAPI SetTimer(HWND h, UINT_PTR id, UINT ms, TIMERPROC p) { return SetCoalescableTimer(h, id, ms, p, 0); }
BOOL WINAPI KillTimer(HWND h, UINT_PTR id) {
    Queue *q;
    Timer **p, *t;
    LOCK;
    for (q = g_queues; q; q = q->next)
        for (p = &q->timers; (t = *p) != NULL; p = &t->next)
            if (t->h == h && t->id == id) { *p = t->next; zfree(t); UNLOCK; return TRUE; }
    UNLOCK;
    return FALSE;
}

/* ---- windows ---- */
static DWORD WINAPI inputThread(void *p);
static void clientOf(Wnd *w, RECT *r) { r->left = r->top = 0; r->right = w->r.right - w->r.left; r->bottom = w->r.bottom - w->r.top; }

static HWND create(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int cx, int cy, HWND parent, HMENU menu, HINSTANCE inst, void *param, DWORD band) {
    Class *c;
    Wnd *w;
    CREATESTRUCTW cs;
    int i;
    BOOL message = parent == HWND_MESSAGE;
    myQueue();
    LOCK;
    c = findClass(cls);
    if (!c) {
        UNLOCK;
        if (IS_INTRESOURCE(cls)) vlog("minuser: no window class %x", (UINT)(UINT_PTR)cls); else vlog("minuser: no window class %S", cls);
        SetLastError(ERROR_CANNOT_FIND_WND_CLASS);
        return NULL;
    }
    for (i = 1; i < MAXWND && g_wnd[i]; i++) {}
    if (i == MAXWND) { UNLOCK; SetLastError(ERROR_NO_MORE_USER_HANDLES); return NULL; }
    w = (Wnd *)zalloc(sizeof *w);
    w->h = (HWND)(UINT_PTR)(0x10000 | i * 2);
    g_wnd[i] = w;
    UNLOCK;
    if (x == CW_USEDEFAULT) x = y = 0;
    if (cx == CW_USEDEFAULT) cx = g_screen.width, cy = g_screen.height;
    if (style & WS_CHILD || message) w->parent = parent; else w->owner = parent;
    w->cls = c; w->proc = c->c.lpfnWndProc; w->style = style & ~WS_VISIBLE; w->ex = ex; w->tid = GetCurrentThreadId(); w->band = band ? band : 1;
    w->id = (LONG_PTR)menu; w->inst = inst;
    SetRect(&w->r, x, y, x + cx, y + cy);
    if (c->c.cbWndExtra) w->extra = (BYTE *)zalloc(c->c.cbWndExtra);
    if (name && !IS_INTRESOURCE(name)) copyw(w->text, name, 128);
    vlog("minuser: window %p of class %S, \"%S\", %d,%d %dx%d, style %x, band %u", w->h, c->name, w->text, x, y, cx, cy, style, band);
    cs.lpCreateParams = param; cs.hInstance = inst; cs.hMenu = menu; cs.hwndParent = parent; cs.cy = cy; cs.cx = cx; cs.y = y; cs.x = x;
    cs.style = style; cs.lpszName = name; cs.lpszClass = c->name; cs.dwExStyle = ex;
    if (!call(w, WM_NCCREATE, 0, (LPARAM)&cs)) { DestroyWindow(w->h); return NULL; }
    if (call(w, WM_CREATE, 0, (LPARAM)&cs) == -1) { DestroyWindow(w->h); return NULL; }
    if (!message) {
        call(w, WM_SIZE, SIZE_RESTORED, MAKELPARAM(cx, cy));
        call(w, WM_MOVE, 0, MAKELPARAM(x, y));
        if (style & WS_VISIBLE) ShowWindow(w->h, SW_SHOW);
    }
    return w->h;
}
HWND WINAPI CreateWindowExW(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD s, int x, int y, int cx, int cy, HWND p, HMENU m, HINSTANCE i, LPVOID v) {
    return create(ex, c, n, s, x, y, cx, cy, p, m, i, v, 0);
}
HWND WINAPI CreateWindowInBand(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD s, int x, int y, int cx, int cy, HWND p, HMENU m, HINSTANCE i, LPVOID v, DWORD band) {
    return create(ex, c, n, s, x, y, cx, cy, p, m, i, v, band);
}
HWND WINAPI CreateWindowInBandEx(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD s, int x, int y, int cx, int cy, HWND p, HMENU m, HINSTANCE i, LPVOID v, DWORD band, DWORD type) {
    return create(ex, c, n, s, x, y, cx, cy, p, m, i, v, band);
}
BOOL WINAPI DestroyWindow(HWND h) {
    Wnd *w = get(h);
    Prop *p;
    int i;
    if (!w || w->dead) return FALSE;
    w->dead = TRUE;
    for (i = 1; i < MAXWND; i++) if (g_wnd[i] && (g_wnd[i]->parent == h || g_wnd[i]->owner == h) && g_wnd[i]->tid == w->tid) DestroyWindow(g_wnd[i]->h);
    call(w, WM_DESTROY, 0, 0);
    call(w, WM_NCDESTROY, 0, 0);
    LOCK;
    if (g_foreground == h) g_foreground = NULL;
    g_wnd[((UINT_PTR)h & 0xFFFF) / 2] = NULL;
    while ((p = w->props) != NULL) { w->props = p->next; zfree(p); }
    UNLOCK;
    zfree(w->extra);
    zfree(w);
    return TRUE;
}
BOOL WINAPI IsWindow(HWND h) { DWORD e = GetLastError(); BOOL r = get(h) != NULL; SetLastError(e); return r; }
BOOL WINAPI IsWindowVisible(HWND h) {
    Wnd *w = get(h);
    while (w && w->style & WS_VISIBLE) { if (!(w->style & WS_CHILD)) return TRUE; w = get(w->parent); }
    return FALSE;
}
BOOL WINAPI IsWindowEnabled(HWND h) { Wnd *w = get(h); return w && !(w->style & WS_DISABLED); }
BOOL WINAPI EnableWindow(HWND h, BOOL on) {
    Wnd *w = get(h);
    BOOL was = w && (w->style & WS_DISABLED);
    if (w) { if (on) w->style &= ~WS_DISABLED; else w->style |= WS_DISABLED; if (was == !!on) call(w, WM_ENABLE, on, 0); }
    return was;
}
BOOL WINAPI IsWindowInDestroy(HWND h) { Wnd *w = get(h); return !w || w->dead; }
BOOL WINAPI IsWindowUnicode(HWND h) { return TRUE; }
BOOL WINAPI IsIconic(HWND h) { return FALSE; }
BOOL WINAPI IsZoomed(HWND h) { return FALSE; }

static void activate(Wnd *w) {
    Queue *q = queueOf(w->tid);
    if (w->active || !q) return;
    w->active = TRUE;
    q->active = w->h;
    g_foreground = w->h;
    if (w->tid == GetCurrentThreadId()) {
        call(w, WM_ACTIVATEAPP, TRUE, 0);
        call(w, WM_NCACTIVATE, TRUE, 0);
        call(w, WM_ACTIVATE, WA_ACTIVE, 0);
        SetFocus(w->h);
    } else {
        PostMessageW(w->h, WM_ACTIVATEAPP, TRUE, 0);
        PostMessageW(w->h, WM_ACTIVATE, WA_ACTIVE, 0);
    }
}
BOOL WINAPI SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT f) {
    Wnd *w = get(h);
    WINDOWPOS p;
    BOOL shown;
    if (!w) return FALSE;
    p.hwnd = h; p.hwndInsertAfter = after; p.x = f & SWP_NOMOVE ? w->r.left : x; p.y = f & SWP_NOMOVE ? w->r.top : y;
    p.cx = f & SWP_NOSIZE ? w->r.right - w->r.left : cx; p.cy = f & SWP_NOSIZE ? w->r.bottom - w->r.top : cy; p.flags = f;
    vlog("minuser: SetWindowPos of %x: %d,%d %dx%d, flags %x", h, p.x, p.y, p.cx, p.cy, f);
    if (w->tid == GetCurrentThreadId() && !(f & SWP_NOSENDCHANGING)) call(w, WM_WINDOWPOSCHANGING, 0, (LPARAM)&p);
    if (p.x == w->r.left && p.y == w->r.top) p.flags |= SWP_NOMOVE;
    if (p.cx == w->r.right - w->r.left && p.cy == w->r.bottom - w->r.top) p.flags |= SWP_NOSIZE;
    shown = !(w->style & WS_VISIBLE) && (p.flags & SWP_SHOWWINDOW);
    SetRect(&w->r, p.x, p.y, p.x + p.cx, p.y + p.cy);
    if (p.flags & SWP_SHOWWINDOW) w->style |= WS_VISIBLE;
    if (p.flags & SWP_HIDEWINDOW) w->style &= ~WS_VISIBLE;
    if (w->tid == GetCurrentThreadId()) call(w, WM_WINDOWPOSCHANGED, 0, (LPARAM)&p);
    if (shown && !(w->style & WS_CHILD) && !(p.flags & SWP_NOACTIVATE)) activate(w);
    return TRUE;
}
BOOL WINAPI MoveWindow(HWND h, int x, int y, int cx, int cy, BOOL r) { return SetWindowPos(h, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE); }
BOOL WINAPI ShowWindow(HWND h, int c) {
    Wnd *w = get(h);
    BOOL was;
    if (!w) return FALSE;
    was = (w->style & WS_VISIBLE) != 0;
    vlog("minuser: ShowWindow of %x: %d, was %d", h, c, was);
    if ((c != SW_HIDE) == was) return was;
    call(w, WM_SHOWWINDOW, c != SW_HIDE, 0);
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | (c == SW_HIDE ? SWP_HIDEWINDOW | SWP_NOACTIVATE : SWP_SHOWWINDOW) |
                 (c == SW_SHOWNA || c == SW_SHOWNOACTIVATE ? SWP_NOACTIVATE : 0));
    return was;
}
HDWP WINAPI BeginDeferWindowPos(int n) { return (HDWP)1; }
HDWP WINAPI DeferWindowPos(HDWP d, HWND h, HWND a, int x, int y, int cx, int cy, UINT f) { SetWindowPos(h, a, x, y, cx, cy, f); return d; }
BOOL WINAPI EndDeferWindowPos(HDWP d) { return TRUE; }

LRESULT WINAPI DefWindowProcW(HWND h, UINT m, WPARAM a, LPARAM b) {
    Wnd *w = get(h);
    if (!w) return 0;
    switch (m) {
    case WM_NCCREATE: return TRUE;
    case WM_PAINT: w->paint &= ~2; return 0;
    case WM_WINDOWPOSCHANGED: {
        WINDOWPOS *p = (WINDOWPOS *)b;
        if (!(p->flags & SWP_NOSIZE)) call(w, WM_SIZE, SIZE_RESTORED, MAKELPARAM(p->cx, p->cy));
        if (!(p->flags & SWP_NOMOVE)) call(w, WM_MOVE, 0, MAKELPARAM(p->x, p->y));
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_NCACTIVATE: return TRUE;
    case WM_ACTIVATE: if (LOWORD(a) != WA_INACTIVE) SetFocus(h); return 0;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_ERASEBKGND: return 1;
    case WM_SETTEXT: copyw(w->text, (const WCHAR *)b, 128); return TRUE;
    case WM_GETTEXT: copyw((WCHAR *)b, w->text, (int)a); return lenw((WCHAR *)b);
    case WM_GETTEXTLENGTH: return lenw(w->text);
    case WM_MOUSEACTIVATE: case WM_POINTERACTIVATE: return MA_ACTIVATE;
    }
    return 0;
}

static LONG_PTR longOf(HWND h, int i, BOOL set, LONG_PTR v) {
    Wnd *w = get(h);
    LONG_PTR *p, o;
    if (!w) return 0;
    switch (i) {
    case GWL_STYLE: p = (LONG_PTR *)&w->style; break;
    case GWL_EXSTYLE: p = (LONG_PTR *)&w->ex; break;
    case GWLP_USERDATA: p = &w->user; break;
    case GWLP_WNDPROC: p = (LONG_PTR *)&w->proc; break;
    case GWLP_ID: p = &w->id; break;
    case GWLP_HINSTANCE: p = (LONG_PTR *)&w->inst; break;
    case GWLP_HWNDPARENT: p = (LONG_PTR *)(w->style & WS_CHILD ? &w->parent : &w->owner); break;
    default:
        if (i < 0 || !w->extra || i + 4 > w->cls->c.cbWndExtra) { SetLastError(ERROR_INVALID_INDEX); return 0; }
        p = (LONG_PTR *)(w->extra + i);
    }
    o = *p;
    SetLastError(0);
    if (set) *p = v;
    return o;
}
#undef GetWindowLongPtrW
#undef SetWindowLongPtrW
#undef GetWindowLongPtrA
#undef SetWindowLongPtrA
LONG WINAPI GetWindowLongW(HWND h, int i) { return (LONG)longOf(h, i, FALSE, 0); }
LONG WINAPI SetWindowLongW(HWND h, int i, LONG v) { return (LONG)longOf(h, i, TRUE, v); }
LONG WINAPI GetWindowLongA(HWND h, int i) { return (LONG)longOf(h, i, FALSE, 0); }
LONG WINAPI SetWindowLongA(HWND h, int i, LONG v) { return (LONG)longOf(h, i, TRUE, v); }
LONG WINAPI GetWindowLongPtrW(HWND h, int i) { return (LONG)longOf(h, i, FALSE, 0); }
LONG WINAPI SetWindowLongPtrW(HWND h, int i, LONG v) { return (LONG)longOf(h, i, TRUE, v); }
LONG WINAPI GetWindowLongPtrA(HWND h, int i) { return (LONG)longOf(h, i, FALSE, 0); }
LONG WINAPI SetWindowLongPtrA(HWND h, int i, LONG v) { return (LONG)longOf(h, i, TRUE, v); }

static Prop *prop(Wnd *w, LPCWSTR n) {
    Prop *p;
    for (p = w->props; p; p = p->next) if (IS_INTRESOURCE(n) ? p->atom == (ATOM)(UINT_PTR)n : (!p->atom && same(p->name, n))) return p;
    return NULL;
}
BOOL WINAPI SetPropW(HWND h, LPCWSTR n, HANDLE v) {
    Wnd *w = get(h);
    Prop *p;
    if (!w) return FALSE;
    LOCK;
    p = prop(w, n);
    if (!p) {
        p = (Prop *)zalloc(sizeof *p);
        if (IS_INTRESOURCE(n)) p->atom = (ATOM)(UINT_PTR)n; else copyw(p->name, n, 80);
        p->next = w->props;
        w->props = p;
    }
    p->value = v;
    UNLOCK;
    return TRUE;
}
HANDLE WINAPI GetPropW(HWND h, LPCWSTR n) { Wnd *w = get(h); Prop *p = w ? prop(w, n) : NULL; return p ? p->value : NULL; }
int WINAPI EnumPropsExW(HWND h, PROPENUMPROCEXW f, LPARAM l) {  /* of a copy, for the callback may take them away */
    Wnd *w = get(h);
    Prop *all = NULL, *p;
    int n = 0, i, answer = -1;
    if (!w) return -1;
    LOCK;
    for (p = w->props; p; p = p->next) n++;
    if (n) all = (Prop *)zalloc(n * sizeof *all);
    for (p = w->props, i = 0; all && p; p = p->next) all[i++] = *p;
    UNLOCK;
    for (i = 0; all && i < n; i++) {
        answer = f(h, all[i].atom ? (LPWSTR)MAKEINTRESOURCEW(all[i].atom) : all[i].name, all[i].value, l);
        if (!answer) break;
    }
    if (all) zfree(all);
    return answer;
}
HANDLE WINAPI RemovePropW(HWND h, LPCWSTR n) {
    Wnd *w = get(h);
    Prop **p, *x;
    HANDLE v = NULL;
    if (!w) return NULL;
    LOCK;
    x = prop(w, n);
    if (x) { v = x->value; for (p = &w->props; *p != x; p = &(*p)->next) {} *p = x->next; zfree(x); }
    UNLOCK;
    return v;
}
BOOL WINAPI GetWindowRect(HWND h, LPRECT r) { Wnd *w = get(h); if (w) *r = w->r; return w != NULL; }
BOOL WINAPI GetClientRect(HWND h, LPRECT r) { Wnd *w = get(h); if (w) clientOf(w, r); return w != NULL; }
BOOL WINAPI ClientToScreen(HWND h, LPPOINT p) { Wnd *w = get(h); if (w) p->x += w->r.left, p->y += w->r.top; return w != NULL; }
BOOL WINAPI ScreenToClient(HWND h, LPPOINT p) { Wnd *w = get(h); if (w) p->x -= w->r.left, p->y -= w->r.top; return w != NULL; }
int WINAPI MapWindowPoints(HWND a, HWND b, LPPOINT p, UINT n) {
    Wnd *x = a ? get(a) : NULL, *y = b ? get(b) : NULL;
    LONG dx = (x ? x->r.left : 0) - (y ? y->r.left : 0), dy = (x ? x->r.top : 0) - (y ? y->r.top : 0);
    while (n--) p->x += dx, p->y += dy, p++;
    return MAKELONG(dx, dy);
}
BOOL WINAPI LogicalToPhysicalPoint(HWND h, LPPOINT p) { return TRUE; }
BOOL WINAPI PhysicalToLogicalPoint(HWND h, LPPOINT p) { return TRUE; }
BOOL WINAPI LogicalToPhysicalPointForPerMonitorDPI(HWND h, LPPOINT p) { return TRUE; }
BOOL WINAPI PhysicalToLogicalPointForPerMonitorDPI(HWND h, LPPOINT p) { return TRUE; }
DWORD WINAPI GetWindowThreadProcessId(HWND h, LPDWORD pid) { Wnd *w = get(h); if (!w) return 0; if (pid) *pid = GetCurrentProcessId(); return w->tid; }
HWND WINAPI GetDesktopWindow(void) { return g_desktop; }
HWND WINAPI GetShellWindow(void) { return NULL; }
HWND WINAPI GetTaskmanWindow(void) { return NULL; }
BOOL WINAPI SetTaskmanWindow(HWND h) { return TRUE; }
HWND WINAPI GetForegroundWindow(void) { return g_foreground; }
BOOL WINAPI SetForegroundWindow(HWND h) { Wnd *w = get(h); if (w) activate(w); return w != NULL; }
BOOL WINAPI AllowSetForegroundWindow(DWORD p) { return TRUE; }
HWND WINAPI GetFocus(void) { return myQueue()->focus; }
HWND WINAPI SetFocus(HWND h) {
    Queue *q = myQueue();
    HWND was = q->focus;
    Wnd *w;
    if (was == h) return was;
    q->focus = h;
    if (was && (w = get(was)) != NULL) call(w, WM_KILLFOCUS, (WPARAM)h, 0);
    if (h && (w = get(h)) != NULL) call(w, WM_SETFOCUS, (WPARAM)was, 0);
    return was;
}
HWND WINAPI GetActiveWindow(void) { return myQueue()->active; }
HWND WINAPI SetActiveWindow(HWND h) { HWND o = myQueue()->active; Wnd *w = h ? get(h) : NULL; if (w) activate(w); return o; }
HWND WINAPI GetCapture(void) { return myQueue()->capture; }
HWND WINAPI SetCapture(HWND h) { Queue *q = myQueue(); HWND o = q->capture; q->capture = h; return o; }
BOOL WINAPI ReleaseCapture(void) { myQueue()->capture = NULL; return TRUE; }
HWND WINAPI GetParent(HWND h) { Wnd *w = get(h); return !w ? NULL : w->style & WS_CHILD ? w->parent : w->style & WS_POPUP ? w->owner : NULL; }
HWND WINAPI SetParent(HWND h, HWND p) { Wnd *w = get(h); HWND o; if (!w) return NULL; o = w->parent; w->parent = p; return o; }
HWND WINAPI GetAncestor(HWND h, UINT f) {
    if (h == g_desktop) return NULL;
    Wnd *w = get(h);
    if (!w) return NULL;
    if (f == GA_PARENT) return w->style & WS_CHILD ? w->parent : g_desktop;
    while (w->style & WS_CHILD && get(w->parent)) w = get(w->parent);
    if (f == GA_ROOTOWNER) while (w->owner && get(w->owner)) w = get(w->owner);
    return w->h;
}
HWND WINAPI GetWindow(HWND h, UINT c) {
    Wnd *w = get(h);
    int i, me = (int)((UINT_PTR)h & 0xFFFF) / 2;
    if (!w) return NULL;
    if (c == GW_OWNER) return w->owner;
    if (c == GW_CHILD) { for (i = 1; i < MAXWND; i++) if (g_wnd[i] && g_wnd[i]->style & WS_CHILD && g_wnd[i]->parent == h) return g_wnd[i]->h; return NULL; }
    if (c == GW_HWNDNEXT) for (i = me + 1; i < MAXWND; i++) if (g_wnd[i] && g_wnd[i]->parent == w->parent) return g_wnd[i]->h;
    if (c == GW_HWNDPREV) for (i = me - 1; i > 0; i--) if (g_wnd[i] && g_wnd[i]->parent == w->parent) return g_wnd[i]->h;
    if (c == GW_HWNDFIRST) for (i = 1; i < MAXWND; i++) if (g_wnd[i] && g_wnd[i]->parent == w->parent) return g_wnd[i]->h;
    return NULL;
}
HWND WINAPI GetTopWindow(HWND h) { return h ? GetWindow(h, GW_CHILD) : g_foreground; }
BOOL WINAPI IsChild(HWND p, HWND h) { Wnd *w = get(h); while (w && w->style & WS_CHILD) { if (w->parent == p) return TRUE; w = get(w->parent); } return FALSE; }
static BOOL each(WNDENUMPROC f, LPARAM l, HWND parent, DWORD tid) {
    int i;
    for (i = 1; i < MAXWND; i++) {
        Wnd *w = g_wnd[i];
        if (!w || w->h == g_desktop || (parent ? !IsChild(parent, w->h) : (w->style & WS_CHILD) != 0) || (tid && w->tid != tid)) continue;
        if (!f(w->h, l)) return FALSE;
    }
    return TRUE;
}
BOOL WINAPI EnumWindows(WNDENUMPROC f, LPARAM l) { return each(f, l, NULL, 0); }
BOOL WINAPI EnumChildWindows(HWND p, WNDENUMPROC f, LPARAM l) { return each(f, l, p, 0); }
BOOL WINAPI EnumThreadWindows(DWORD t, WNDENUMPROC f, LPARAM l) { return each(f, l, NULL, t); }
HWND WINAPI FindWindowExW(HWND p, HWND after, LPCWSTR c, LPCWSTR n) {
    int i;
    for (i = 1; i < MAXWND; i++) {
        Wnd *w = g_wnd[i];
        if (w && w->parent == p && (!c || (IS_INTRESOURCE(c) ? w->cls->atom == (ATOM)(UINT_PTR)c : same(w->cls->name, c))) && (!n || same(w->text, n)) && w->h > after) return w->h;
    }
    return NULL;
}
HWND WINAPI FindWindowW(LPCWSTR c, LPCWSTR n) { return FindWindowExW(NULL, NULL, c, n); }
HWND WINAPI WindowFromPoint(POINT p) {
    int i;
    for (i = MAXWND - 1; i > 0; i--) { Wnd *w = g_wnd[i]; if (w && w->h != g_desktop && w->parent != HWND_MESSAGE && w->style & WS_VISIBLE && PtInRect(&w->r, p)) return w->h; }
    return NULL;
}
int WINAPI GetWindowTextW(HWND h, LPWSTR b, int n) { Wnd *w = get(h); if (!w) return 0; copyw(b, w->text, n); return lenw(b); }
int WINAPI GetWindowTextLengthW(HWND h) { Wnd *w = get(h); return w ? lenw(w->text) : 0; }
BOOL WINAPI SetWindowTextW(HWND h, LPCWSTR s) { Wnd *w = get(h); if (w) copyw(w->text, s, 128); return w != NULL; }
BOOL WINAPI GetWindowInfo(HWND h, PWINDOWINFO i) {
    Wnd *w = get(h);
    if (!w) return FALSE;
    i->rcWindow = i->rcClient = w->r; i->dwStyle = w->style; i->dwExStyle = w->ex; i->dwWindowStatus = w->active;
    i->cxWindowBorders = i->cyWindowBorders = 0; i->atomWindowType = w->cls->atom; i->wCreatorVersion = 0x0A00;
    return TRUE;
}
BOOL WINAPI GetWindowBand(HWND h, DWORD *b) { Wnd *w = get(h); if (w) *b = w->band; return w != NULL; }
BOOL WINAPI SetWindowBand(HWND h, HWND a, DWORD b) { Wnd *w = get(h); if (w) w->band = b; return w != NULL; }
BOOL WINAPI GetGUIThreadInfo(DWORD t, PGUITHREADINFO i) {
    Queue *q = t ? queueOf(t) : g_foreground ? queueOf(GetWindowThreadProcessId(g_foreground, NULL)) : NULL;
    DWORD n = i->cbSize;
    memset(i, 0, sizeof *i);
    i->cbSize = n;
    if (q) i->hwndActive = q->active, i->hwndFocus = q->focus, i->hwndCapture = q->capture;
    return q != NULL;
}
/* Nothing draws through GDI here, so a region is all or nothing. XAML has its frames by RDW_INTERNALPAINT. */
BOOL WINAPI RedrawWindow(HWND h, const RECT *r, HRGN g, UINT f) {
    Wnd *w = get(h);
    Queue *q = w ? queueOf(w->tid) : NULL;
    if (!q) return FALSE;
    LOCK;
    if (f & RDW_VALIDATE) w->paint &= ~2;
    if (f & RDW_NOINTERNALPAINT) w->paint &= ~1;
    if (f & RDW_INVALIDATE) w->paint |= 2;
    if (f & RDW_INTERNALPAINT) w->paint |= 1;
    if (w->paint) q->paint = TRUE, q->paintTold = FALSE;
    UNLOCK;
    if ((f & RDW_UPDATENOW) && w->paint && w->tid == GetCurrentThreadId()) { w->paint &= ~1; call(w, WM_PAINT, 0, 0); }
    else if (w->paint) wake(q);
    return TRUE;
}
BOOL WINAPI InvalidateRect(HWND h, const RECT *r, BOOL e) { return RedrawWindow(h, r, NULL, RDW_INVALIDATE); }
BOOL WINAPI ValidateRect(HWND h, const RECT *r) { return RedrawWindow(h, r, NULL, RDW_VALIDATE); }
BOOL WINAPI UpdateWindow(HWND h) { return RedrawWindow(h, NULL, NULL, RDW_UPDATENOW); }
HDC WINAPI GetDC(HWND h) { return (HDC)0x01010001; }
HDC WINAPI GetDCEx(HWND h, HRGN r, DWORD f) { return (HDC)0x01010001; }
HDC WINAPI GetWindowDC(HWND h) { return (HDC)0x01010001; }
int WINAPI ReleaseDC(HWND h, HDC d) { return 1; }
BOOL WINAPI SetLayeredWindowAttributes(HWND h, COLORREF c, BYTE a, DWORD f) { return TRUE; }

/* ---- rectangles ---- */
BOOL WINAPI SetRect(LPRECT r, int a, int b, int c, int d) { r->left = a; r->top = b; r->right = c; r->bottom = d; return TRUE; }
BOOL WINAPI SetRectEmpty(LPRECT r) { return SetRect(r, 0, 0, 0, 0); }
BOOL WINAPI CopyRect(LPRECT d, const RECT *s) { *d = *s; return TRUE; }
BOOL WINAPI IsRectEmpty(const RECT *r) { return r->left >= r->right || r->top >= r->bottom; }
BOOL WINAPI PtInRect(const RECT *r, POINT p) { return p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom; }
BOOL WINAPI EqualRect(const RECT *a, const RECT *b) { return a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom; }
BOOL WINAPI OffsetRect(LPRECT r, int x, int y) { r->left += x; r->right += x; r->top += y; r->bottom += y; return TRUE; }
BOOL WINAPI InflateRect(LPRECT r, int x, int y) { r->left -= x; r->right += x; r->top -= y; r->bottom += y; return TRUE; }
BOOL WINAPI IntersectRect(LPRECT d, const RECT *a, const RECT *b) {
    RECT r;
    SetRect(&r, max(a->left, b->left), max(a->top, b->top), min(a->right, b->right), min(a->bottom, b->bottom));
    if (IsRectEmpty(&r)) { SetRectEmpty(d); return FALSE; }
    *d = r;
    return TRUE;
}
BOOL WINAPI UnionRect(LPRECT d, const RECT *a, const RECT *b) {
    RECT r;
    if (IsRectEmpty(a)) r = *b; else if (IsRectEmpty(b)) r = *a;
    else SetRect(&r, min(a->left, b->left), min(a->top, b->top), max(a->right, b->right), max(a->bottom, b->bottom));
    *d = r;
    return !IsRectEmpty(&r);
}
BOOL WINAPI SubtractRect(LPRECT d, const RECT *a, const RECT *b) {
    RECT i, r = *a;
    if (IntersectRect(&i, a, b)) {
        if (EqualRect(&i, a)) SetRectEmpty(&r);
        else if (i.top == a->top && i.bottom == a->bottom) { if (i.left == a->left) r.left = i.right; else if (i.right == a->right) r.right = i.left; }
        else if (i.left == a->left && i.right == a->right) { if (i.top == a->top) r.top = i.bottom; else if (i.bottom == a->bottom) r.bottom = i.top; }
    }
    *d = r;
    return !IsRectEmpty(&r);
}

/* ---- the screen ---- */
int WINAPI GetSystemMetrics(int i) {
    switch (i) {
    case SM_CXSCREEN: case SM_CXVIRTUALSCREEN: case SM_CXFULLSCREEN: case SM_CXMAXIMIZED: return g_screen.width;
    case SM_CYSCREEN: case SM_CYVIRTUALSCREEN: case SM_CYFULLSCREEN: case SM_CYMAXIMIZED: return g_screen.height;
    case SM_CMONITORS: case SM_SAMEDISPLAYFORMAT: return 1;
    case SM_CXDRAG: case SM_CYDRAG: case SM_CXDOUBLECLK: case SM_CYDOUBLECLK: return 4;
    case SM_DIGITIZER: return NID_INTEGRATED_TOUCH | NID_MULTI_INPUT | NID_READY;
    case SM_MAXIMUMTOUCHES: return 10;
    case SM_CXICON: case SM_CYICON: case SM_CXCURSOR: case SM_CYCURSOR: return 32;
    case SM_CXSMICON: case SM_CYSMICON: return 16;
    case SM_CXVSCROLL: case SM_CYHSCROLL: return 17;
    }
    return 0;
}
BOOL WINAPI GetMonitorInfoW(HMONITOR m, LPMONITORINFO i) {
    SetRect(&i->rcMonitor, 0, 0, g_screen.width, g_screen.height);
    i->rcWork = i->rcMonitor;
    i->dwFlags = MONITORINFOF_PRIMARY;
    if (i->cbSize >= sizeof(MONITORINFOEXW)) copyw(((MONITORINFOEXW *)i)->szDevice, L"\\\\.\\DISPLAY1", 32);
    return TRUE;
}
HMONITOR WINAPI MonitorFromPoint(POINT p, DWORD f) { return MONITOR; }
HMONITOR WINAPI MonitorFromRect(const RECT *r, DWORD f) { return MONITOR; }
HMONITOR WINAPI MonitorFromWindow(HWND h, DWORD f) { return MONITOR; }
BOOL WINAPI EnumDisplayMonitors(HDC d, const RECT *c, MONITORENUMPROC f, LPARAM l) {
    RECT r;
    SetRect(&r, 0, 0, g_screen.width, g_screen.height);
    return f(MONITOR, NULL, &r, l);
}
BOOL WINAPI EnumDisplaySettingsExW(LPCWSTR n, DWORD i, DEVMODEW *m, DWORD f) {
    if (i != 0 && i != ENUM_CURRENT_SETTINGS && i != ENUM_REGISTRY_SETTINGS) return FALSE;
    m->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_POSITION | DM_DISPLAYORIENTATION;
    m->dmBitsPerPel = 32; m->dmPelsWidth = g_screen.width; m->dmPelsHeight = g_screen.height; m->dmDisplayFrequency = g_screen.refresh;
    m->dmPosition.x = m->dmPosition.y = 0; m->dmDisplayOrientation = 0; m->dmDisplayFlags = 0;
    return TRUE;
}
BOOL WINAPI EnumDisplaySettingsW(LPCWSTR n, DWORD i, DEVMODEW *m) { return EnumDisplaySettingsExW(n, i, m, 0); }
BOOL WINAPI EnumDisplayDevicesW(LPCWSTR n, DWORD i, PDISPLAY_DEVICEW d, DWORD f) {
    if (i) return FALSE;
    copyw(d->DeviceName, n ? L"\\\\.\\DISPLAY1\\Monitor0" : L"\\\\.\\DISPLAY1", 32);
    copyw(d->DeviceString, n ? L"Phone" : L"Vindu", 128);
    d->StateFlags = DISPLAY_DEVICE_ATTACHED_TO_DESKTOP | DISPLAY_DEVICE_PRIMARY_DEVICE;
    d->DeviceID[0] = d->DeviceKey[0] = 0;
    return TRUE;
}
HRESULT WINAPI GetDpiForMonitorInternal(HMONITOR m, int type, UINT *x, UINT *y) { *x = *y = g_screen.dpi; return TRUE; }
UINT WINAPI GetDpiForWindow(HWND h) { return g_screen.dpi; }
UINT WINAPI GetDpiForSystem(void) { return g_screen.dpi; }
BOOL WINAPI SetProcessDPIAware(void) { return TRUE; }
BOOL WINAPI IsProcessDPIAware(void) { return TRUE; }
BOOL WINAPI SetProcessDpiAwarenessInternal(int v) { return TRUE; }
BOOL WINAPI GetProcessDpiAwarenessInternal(HANDLE p, int *v) { *v = 2; return TRUE; }
DPI_AWARENESS_CONTEXT WINAPI GetThreadDpiAwarenessContext(void) { return DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE; }
DPI_AWARENESS_CONTEXT WINAPI SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT c) { return DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE; }
DPI_AWARENESS_CONTEXT WINAPI GetWindowDpiAwarenessContext(HWND h) { return DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE; }
DPI_AWARENESS WINAPI GetAwarenessFromDpiAwarenessContext(DPI_AWARENESS_CONTEXT c) { return DPI_AWARENESS_PER_MONITOR_AWARE; }
BOOL WINAPI AreDpiAwarenessContextsEqual(DPI_AWARENESS_CONTEXT a, DPI_AWARENESS_CONTEXT b) { return a == b; }
DWORD WINAPI GetSysColor(int i) { return i == COLOR_WINDOWTEXT || i == COLOR_BTNTEXT ? 0 : i == COLOR_HIGHLIGHT ? 0xD77800 : 0xFFFFFF; }
HBRUSH WINAPI GetSysColorBrush(int i) { return (HBRUSH)0x01100001; }
static BOOL parameters(UINT a, UINT b, void *p, BOOL wide) {
    switch (a) {
    case SPI_GETWORKAREA: SetRect((RECT *)p, 0, 0, g_screen.width, g_screen.height); return TRUE;
    case SPI_GETHIGHCONTRAST: { HIGHCONTRASTW *h = (HIGHCONTRASTW *)p; h->dwFlags = 0; h->lpszDefaultScheme = NULL; return TRUE; }
    case SPI_GETCLIENTAREAANIMATION: case SPI_GETFONTSMOOTHING: case SPI_GETUIEFFECTS: case SPI_GETCURSORSHADOW: *(BOOL *)p = TRUE; return TRUE;
    case SPI_GETFONTSMOOTHINGTYPE: *(UINT *)p = FE_FONTSMOOTHINGSTANDARD; return TRUE;
    case SPI_GETFONTSMOOTHINGCONTRAST: *(UINT *)p = 1400; return TRUE;
    case SPI_GETWHEELSCROLLLINES: case SPI_GETWHEELSCROLLCHARS: *(UINT *)p = 3; return TRUE;
    case SPI_GETMOUSEHOVERTIME: *(UINT *)p = 400; return TRUE;
    case SPI_GETMOUSEHOVERWIDTH: case SPI_GETMOUSEHOVERHEIGHT: *(UINT *)p = 4; return TRUE;
    case SPI_GETCARETWIDTH: *(DWORD *)p = 1; return TRUE;
    case SPI_GETMESSAGEDURATION: *(ULONG *)p = 5; return TRUE;
    case SPI_GETKEYBOARDDELAY: *(int *)p = 1; return TRUE;
    case SPI_GETKEYBOARDSPEED: *(DWORD *)p = 31; return TRUE;
    case SPI_GETSCREENREADER: case SPI_GETKEYBOARDCUES: case SPI_GETDISABLEOVERLAPPEDCONTENT: *(BOOL *)p = FALSE; return TRUE;
    case SPI_GETCONTACTVISUALIZATION: case SPI_GETGESTUREVISUALIZATION: *(ULONG *)p = 0; return TRUE;
    }
    vlog("minuser: SystemParametersInfo %x", a);
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}
BOOL WINAPI SystemParametersInfoW(UINT a, UINT b, PVOID p, UINT f) { return parameters(a, b, p, TRUE); }
BOOL WINAPI SystemParametersInfoA(UINT a, UINT b, PVOID p, UINT f) { return parameters(a, b, p, FALSE); }
LONG WINAPI GetDisplayConfigBufferSizes(UINT32 f, UINT32 *paths, UINT32 *modes) { *paths = 1; *modes = 2; return 0; }
LONG WINAPI QueryDisplayConfig(UINT32 f, UINT32 *np, DISPLAYCONFIG_PATH_INFO *p, UINT32 *nm, DISPLAYCONFIG_MODE_INFO *m, DISPLAYCONFIG_TOPOLOGY_ID *t) {
    if (*np < 1 || *nm < 2) return ERROR_INSUFFICIENT_BUFFER;
    memset(p, 0, sizeof *p);
    memset(m, 0, 2 * sizeof *m);
    p->sourceInfo.adapterId.LowPart = p->targetInfo.adapterId.LowPart = 0x1000;
    p->sourceInfo.statusFlags = DISPLAYCONFIG_SOURCE_IN_USE;
    p->targetInfo.modeInfoIdx = 1;
    p->targetInfo.outputTechnology = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL;
    p->targetInfo.rotation = DISPLAYCONFIG_ROTATION_IDENTITY;
    p->targetInfo.scaling = DISPLAYCONFIG_SCALING_IDENTITY;
    p->targetInfo.refreshRate.Numerator = g_screen.refresh; p->targetInfo.refreshRate.Denominator = 1;
    p->targetInfo.targetAvailable = TRUE;
    p->targetInfo.statusFlags = DISPLAYCONFIG_TARGET_IN_USE;
    p->flags = DISPLAYCONFIG_PATH_ACTIVE;
    m[0].infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE; m[0].adapterId.LowPart = 0x1000;
    m[0].sourceMode.width = g_screen.width; m[0].sourceMode.height = g_screen.height; m[0].sourceMode.pixelFormat = DISPLAYCONFIG_PIXELFORMAT_32BPP;
    m[1].infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET; m[1].adapterId.LowPart = 0x1000;
    m[1].targetMode.targetVideoSignalInfo.vSyncFreq.Numerator = g_screen.refresh; m[1].targetMode.targetVideoSignalInfo.vSyncFreq.Denominator = 1;
    m[1].targetMode.targetVideoSignalInfo.activeSize.cx = g_screen.width; m[1].targetMode.targetVideoSignalInfo.activeSize.cy = g_screen.height;
    *np = 1; *nm = 2;
    if (t) *t = DISPLAYCONFIG_TOPOLOGY_INTERNAL;
    return 0;
}
LONG WINAPI DisplayConfigGetDeviceInfo(DISPLAYCONFIG_DEVICE_INFO_HEADER *h) {
    memset(h + 1, 0, h->size - sizeof *h);
    if (h->type == DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME) copyw(((DISPLAYCONFIG_SOURCE_DEVICE_NAME *)h)->viewGdiDeviceName, L"\\\\.\\DISPLAY1", 32);
    return 0;
}

/* ---- cursor, keys, clipboard, hooks: a phone has little of these ---- */
BOOL WINAPI GetCursorPos(LPPOINT p) { p->x = p->y = 0; return TRUE; }
BOOL WINAPI SetCursorPos(int x, int y) { return TRUE; }
HCURSOR WINAPI LoadCursorW(HINSTANCE i, LPCWSTR n) { return (HCURSOR)0x00010003; }
HCURSOR WINAPI LoadCursorA(HINSTANCE i, LPCSTR n) { return (HCURSOR)0x00010003; }
HCURSOR WINAPI SetCursor(HCURSOR c) { return (HCURSOR)0x00010003; }
HCURSOR WINAPI GetCursor(void) { return (HCURSOR)0x00010003; }
BOOL WINAPI DestroyCursor(HCURSOR c) { return TRUE; }
int WINAPI ShowCursor(BOOL b) { return -1; }
BOOL WINAPI ClipCursor(const RECT *r) { return TRUE; }
BOOL WINAPI GetClipCursor(LPRECT r) { return SetRect(r, 0, 0, g_screen.width, g_screen.height); }
static BYTE g_keys[256];
SHORT WINAPI GetKeyState(int k) { return g_keys[k & 255] & 0x80 ? (SHORT)0x8000 : 0; }
SHORT WINAPI GetAsyncKeyState(int k) { return GetKeyState(k); }
BOOL WINAPI GetKeyboardState(PBYTE b) { memcpy(b, g_keys, 256); return TRUE; }
HHOOK WINAPI SetWindowsHookExW(int i, HOOKPROC p, HINSTANCE h, DWORD t) { return (HHOOK)0x1; }
BOOL WINAPI UnhookWindowsHookEx(HHOOK h) { return TRUE; }
LRESULT WINAPI CallNextHookEx(HHOOK h, int c, WPARAM a, LPARAM b) { return 0; }
HWINEVENTHOOK WINAPI SetWinEventHook(DWORD a, DWORD b, HMODULE m, WINEVENTPROC p, DWORD x, DWORD y, DWORD f) { return (HWINEVENTHOOK)0x1; }
BOOL WINAPI UnhookWinEvent(HWINEVENTHOOK h) { return TRUE; }
void WINAPI NotifyWinEvent(DWORD e, HWND h, LONG o, LONG c) {}
BOOL WINAPI IsWinEventHookInstalled(DWORD e) { return FALSE; }
BOOL WINAPI OpenClipboard(HWND h) { return TRUE; }
BOOL WINAPI CloseClipboard(void) { return TRUE; }
BOOL WINAPI EmptyClipboard(void) { return TRUE; }
HANDLE WINAPI SetClipboardData(UINT f, HANDLE h) { return h; }
HANDLE WINAPI GetClipboardData(UINT f) { return NULL; }
BOOL WINAPI IsClipboardFormatAvailable(UINT f) { return FALSE; }
int WINAPI CountClipboardFormats(void) { return 0; }
HPOWERNOTIFY WINAPI RegisterPowerSettingNotification(HANDLE h, LPCGUID g, DWORD f) { return (HPOWERNOTIFY)0x1; }
BOOL WINAPI UnregisterPowerSettingNotification(HPOWERNOTIFY h) { return TRUE; }
BOOL WINAPI RegisterRawInputDevices(PCRAWINPUTDEVICE d, UINT n, UINT s) { return TRUE; }
UINT WINAPI GetRawInputDeviceList(PRAWINPUTDEVICELIST d, PUINT n, UINT s) { *n = 0; return 0; }
BOOL WINAPI RegisterTouchHitTestingWindow(HWND h, ULONG v) { return TRUE; }
BOOL WINAPI RegisterTouchWindow(HWND h, ULONG v) { return TRUE; }
BOOL WINAPI RegisterClosestInteractiveBoundsWindow(HWND h, BOOL v) { return TRUE; }
BOOL WINAPI SetWindowFeedbackSetting(HWND h, FEEDBACK_TYPE t, DWORD f, UINT32 n, const void *v) { return TRUE; }
BOOL WINAPI GetWindowFeedbackSetting(HWND h, FEEDBACK_TYPE t, DWORD f, UINT32 *n, void *v) { return FALSE; }
BOOL WINAPI EnableMouseInPointer(BOOL b) { return TRUE; }
BOOL WINAPI IsMouseInPointerEnabled(void) { return TRUE; }
BOOL WINAPI RegisterNavigationWindowHandle(HWND h) { return TRUE; }
BOOL WINAPI UnregisterNavigationWindowHandle(HWND h) { return TRUE; }

/* ---- pointers ---- */
static POINTER_INFO g_ptr[MAXPTR];
static UINT g_ptrCount[MAXPTR];
static int ptr(UINT id) { int i; for (i = 0; i < MAXPTR; i++) if (g_ptr[i].pointerId == id && id) return i; return -1; }
static const POINTER_INFO *pointer(UINT id) {
    Queue *q = myQueue();
    int i;
    for (i = 0; i < MAXPTR; i++) if (id && q->seen[i].pointerId == id) return &q->seen[i];
    if ((i = ptr(id)) >= 0) return &g_ptr[i];
    SetLastError(ERROR_INVALID_PARAMETER);
    return NULL;
}
static void touchOf(const POINTER_INFO *p, POINTER_TOUCH_INFO *t) {
    memset(t, 0, sizeof *t);
    t->pointerInfo = *p;
    t->touchMask = TOUCH_MASK_CONTACTAREA;
    SetRect(&t->rcContact, p->ptPixelLocation.x - 10, p->ptPixelLocation.y - 10, p->ptPixelLocation.x + 10, p->ptPixelLocation.y + 10);
    t->rcContactRaw = t->rcContact;
    t->pressure = 512;
}
BOOL WINAPI GetPointerType(UINT32 id, POINTER_INPUT_TYPE *t) { *t = PT_TOUCH; return pointer(id) != NULL; }
BOOL WINAPI GetPointerInfoHistory(UINT32 id, UINT32 *n, POINTER_INFO *o) {
    const POINTER_INFO *p = pointer(id);
    if (!p) return FALSE;
    if (*n && o) *o = *p;
    *n = 1;
    return TRUE;
}
BOOL WINAPI GetPointerTouchInfoHistory(UINT32 id, UINT32 *n, POINTER_TOUCH_INFO *o) {
    const POINTER_INFO *p = pointer(id);
    if (!p) return FALSE;
    if (*n && o) touchOf(p, o);
    *n = 1;
    return TRUE;
}
BOOL WINAPI GetPointerInfo(UINT32 id, POINTER_INFO *o) { UINT32 n = 1; return GetPointerInfoHistory(id, &n, o); }
BOOL WINAPI GetPointerTouchInfo(UINT32 id, POINTER_TOUCH_INFO *t) { UINT32 n = 1; return GetPointerTouchInfoHistory(id, &n, t); }
BOOL WINAPI GetPointerFrameArrivalTimes(UINT32 id, UINT32 n, UINT64 *times) {  /* in performance counts */
    const POINTER_INFO *p = pointer(id);
    UINT32 i;
    if (!p) return FALSE;
    for (i = 0; i < n; i++) times[i] = p->PerformanceCount;
    return TRUE;
}
BOOL WINAPI GetPointerFrameInfo(UINT32 id, UINT32 *n, POINTER_INFO *o) { return GetPointerInfoHistory(id, n, o); }
BOOL WINAPI GetPointerFrameTouchInfo(UINT32 id, UINT32 *n, POINTER_TOUCH_INFO *o) { return GetPointerTouchInfoHistory(id, n, o); }
BOOL WINAPI GetPointerFrameInfoHistory(UINT32 id, UINT32 *e, UINT32 *n, POINTER_INFO *o) {
    UINT32 one = *e && *n;
    if (!GetPointerInfoHistory(id, &one, o)) return FALSE;
    *e = *n = 1;
    return TRUE;
}
BOOL WINAPI GetPointerPenInfo(UINT32 id, POINTER_PEN_INFO *o) { return FALSE; }
BOOL WINAPI GetPointerCursorId(UINT32 id, UINT32 *c) { *c = 0; return TRUE; }
static const HANDLE TOUCHDEV = (HANDLE)0x20001;
static void device(POINTER_DEVICE_INFO *d) {
    memset(d, 0, sizeof *d);
    d->displayOrientation = 1; d->device = TOUCHDEV; d->pointerDeviceType = POINTER_DEVICE_TYPE_TOUCH; d->monitor = MONITOR; d->maxActiveContacts = 10;
    copyw(d->productString, L"Touch screen", 520);
}
BOOL WINAPI GetPointerDevices(UINT32 *n, POINTER_DEVICE_INFO *d) { if (d && *n) device(d); *n = 1; return TRUE; }
BOOL WINAPI GetPointerDevice(HANDLE h, POINTER_DEVICE_INFO *d) { device(d); return TRUE; }
BOOL WINAPI GetPointerDeviceRects(HANDLE h, RECT *a, RECT *b) { SetRect(a, 0, 0, g_screen.width, g_screen.height); *b = *a; return TRUE; }
/* What the screen reports of a finger, by the pages of HID: where it is, that it touches, which finger it is. */
static const struct { USHORT page, usage; } g_reports[] = {{1, 0x30}, {1, 0x31}, {0x0D, 0x42}, {0x0D, 0x51}};
BOOL WINAPI GetPointerDeviceProperties(HANDLE h, UINT32 *n, POINTER_DEVICE_PROPERTY *p) {
    UINT32 i, room = p ? *n : 0;
    for (i = 0; i < ARRAYSIZE(g_reports) && i < room; i++) {
        memset(p + i, 0, sizeof *p);
        p[i].logicalMax = p[i].physicalMax = i == 0 ? g_screen.width : i == 1 ? g_screen.height : i == 2 ? 1 : 0xFFFF;
        p[i].usagePageId = g_reports[i].page; p[i].usageId = g_reports[i].usage;
    }
    *n = ARRAYSIZE(g_reports);
    return TRUE;
}
BOOL WINAPI GetRawPointerDeviceData(UINT32 id, UINT32 history, UINT32 n, POINTER_DEVICE_PROPERTY *p, LONG *v) {
    const POINTER_INFO *q = pointer(id);
    UINT32 h, k;
    if (!q) return FALSE;
    for (h = 0; h < history; h++)
        for (k = 0; k < n; k++) {
            UINT u = p[k].usagePageId << 16 | p[k].usageId;
            *v++ = u == 0x10030 ? q->ptPixelLocationRaw.x : u == 0x10031 ? q->ptPixelLocationRaw.y
                 : u == 0xD0042 ? (q->pointerFlags & POINTER_FLAG_INCONTACT) != 0 : u == 0xD0051 ? (LONG)id : 0;
        }
    return TRUE;
}
BOOL WINAPI GetPointerDeviceFields(HANDLE h, void *a, void *b) { return FALSE; }
BOOL WINAPI GetPointerInputTransform(UINT32 id, UINT32 n, INPUT_TRANSFORM *t) {  /* every window lies as the screen does */
    UINT32 i, k;
    for (i = 0; i < n; i++)
        for (k = 0; k < 16; k++) ((float *)(t + i))[k] = k % 5 ? 0.0f : 1.0f;
    return TRUE;
}
BOOL WINAPI SkipPointerFrameMessages(UINT32 id) { return TRUE; }

static HWND mainWindow(POINT p) {
    HWND h = g_foreground;
    return h && IsWindow(h) ? h : WindowFromPoint(p);
}
static DWORD WINAPI inputThread(void *x) {
    VINDU_INPUT i;
    myQueue();
    while (!NtVinduInput(&i)) {
        POINT p;
        HWND h;
        int k;
        p.x = i.x; p.y = i.y;
        h = mainWindow(p);
        if (!h) continue;
        if (i.kind >= 1 && i.kind <= 3) {
            UINT id = i.id + 1, f = 0;
            k = ptr(id);
            if (k < 0) for (k = 0; k < MAXPTR - 1 && g_ptr[k].pointerId; k++) {}
            f = POINTER_FLAG_PRIMARY | POINTER_FLAG_CONFIDENCE | POINTER_FLAG_FIRSTBUTTON | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
            if (i.kind == 1) f |= POINTER_FLAG_NEW | POINTER_FLAG_DOWN; else if (i.kind == 2) f |= POINTER_FLAG_UPDATE;
            else f = POINTER_FLAG_PRIMARY | POINTER_FLAG_CONFIDENCE | POINTER_FLAG_UP;
            LOCK;
            g_ptr[k].pointerType = PT_TOUCH; g_ptr[k].pointerId = id; g_ptr[k].frameId = ++g_ptrCount[k]; g_ptr[k].pointerFlags = f;
            g_ptr[k].sourceDevice = TOUCHDEV; g_ptr[k].hwndTarget = h; g_ptr[k].ptPixelLocation = p; g_ptr[k].ptPixelLocationRaw = p;
            g_ptr[k].ptHimetricLocation.x = MulDiv(p.x, 2540, g_screen.dpi); g_ptr[k].ptHimetricLocation.y = MulDiv(p.y, 2540, g_screen.dpi);
            g_ptr[k].ptHimetricLocationRaw = g_ptr[k].ptHimetricLocation;
            g_ptr[k].dwTime = GetTickCount(); g_ptr[k].historyCount = 1;
            QueryPerformanceCounter((LARGE_INTEGER *)&g_ptr[k].PerformanceCount);
            g_ptr[k].ButtonChangeType = i.kind == 1 ? POINTER_CHANGE_FIRSTBUTTON_DOWN : i.kind == 3 ? POINTER_CHANGE_FIRSTBUTTON_UP : POINTER_CHANGE_NONE;
            UNLOCK;
            if (i.kind == 1) postPointer(h, WM_POINTERENTER, MAKEWPARAM(id, f), MAKELPARAM(p.x, p.y), &g_ptr[k]);
            postPointer(h, i.kind == 1 ? WM_POINTERDOWN : i.kind == 2 ? WM_POINTERUPDATE : WM_POINTERUP, MAKEWPARAM(id, f), MAKELPARAM(p.x, p.y), &g_ptr[k]);
            if (i.kind == 3) postPointer(h, WM_POINTERLEAVE, MAKEWPARAM(id, f), MAKELPARAM(p.x, p.y), &g_ptr[k]);
        } else if (i.kind == 4 || i.kind == 5) {
            g_keys[i.id & 255] = i.kind == 4 ? 0x80 : 0;
            PostMessageW(h, i.kind == 4 ? WM_KEYDOWN : WM_KEYUP, i.id, i.kind == 4 ? 1 : 0xC0000001);
            if (i.kind == 4 && (i.id == VK_BACK || i.id == VK_TAB || i.id == VK_RETURN || i.id == VK_ESCAPE)) PostMessageW(h, WM_CHAR, i.id, 1);
        } else if (i.kind == 6) {
            /* As a letter that no key stands for comes in Windows. Without a key before it a text box takes it for a part of the last one. */
            PostMessageW(h, WM_KEYDOWN, VK_PACKET, 1);
            PostMessageW(h, WM_CHAR, i.id, 1);
            PostMessageW(h, WM_KEYUP, VK_PACKET, 0xC0000001);
        } else if (i.kind == 8) {
            PostMessageW(h, WM_VINDU_BACK, 0, 0);
        } else if (i.kind == 11) {
            PostMessageW(h, WM_VINDU_KEYBOARD, 0, i.y);
        } else if (i.kind == 7) {
            NtVinduScreen(&g_screen);
            PostMessageW(h, WM_DISPLAYCHANGE, 32, MAKELPARAM(g_screen.width, g_screen.height));
        }
    }
    return 0;
}

/* The phone's input lives in CoreUIComponents, and it is user32 that starts it, once, before the first window that has a view. */
static BOOL CALLBACK startInput(PINIT_ONCE once, PVOID p, PVOID *out) {
    typedef HRESULT (WINAPI *START)(void);
    HMODULE ui = LoadLibraryExW(L"CoreUIComponents.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    START start = ui ? (START)GetProcAddress(ui, "MinUserInputInitialize") : NULL;
    if (start) vlog("minuser: the phone's input: %08x", start());
    return TRUE;
}
BOOL WINAPI ConfigureDesktop(int width, int height) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, startInput, NULL, NULL);
    return TRUE;
}

/* A window's root of composition: the core has it (core/nt/dcomp.cpp). */
static FARPROC win32u(const char *name) { return GetProcAddress(GetModuleHandleW(L"win32u.dll"), name); }
BOOL WINAPI CreateDCompositionHwndTarget(HWND h, BOOL top, HANDLE *target) {
    BOOL (WINAPI *f)(HWND, BOOL, HANDLE *) = (BOOL (WINAPI *)(HWND, BOOL, HANDLE *))win32u("NtUserCreateDCompositionHwndTarget");
    vlog("minuser: the target of composition of window %x", h);
    return f ? f(h, top, target) : FALSE;
}
BOOL WINAPI DestroyDCompositionHwndTarget(HWND h, BOOL top) { return TRUE; }
BOOL WINAPI ord_2604(HWND h, DWORD what) { return TRUE; }  /* navigation with a gamepad: none here */

LPVOID __stdcall missing(const char *name) { vlog("minuser: %s is asked for, and is not there yet", name); SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return NULL; }
BOOL WINAPI ModerncoreUserInit(void) { return TRUE; }
BOOL WINAPI UserClientDllInitialize(void) { return TRUE; }

LONG WINAPI GdiDllInitialize(HINSTANCE i, DWORD why);  /* gdi32's; it is for user32 to call it */
BOOL WINAPI DllMain(HINSTANCE i, DWORD why, LPVOID r) {
    if (why == DLL_PROCESS_ATTACH) GdiDllInitialize(i, why);
    if (why == DLL_PROCESS_ATTACH) {
        static WNDCLASSEXW d, m;
        InitializeCriticalSection(&g_cs);
        g_tls = TlsAlloc();
        NtVinduScreen(&g_screen);
        d.cbSize = sizeof d; d.lpfnWndProc = DefWindowProcW; d.lpszClassName = L"#32769";
        RegisterClassExW(&d);
        g_desktop = create(0, L"#32769", NULL, WS_POPUP, 0, 0, g_screen.width, g_screen.height, NULL, NULL, i, NULL, 1);
        get(g_desktop)->style |= WS_VISIBLE;
        m = d;
        m.lpszClassName = L"Message";
        RegisterClassExW(&m);
        g_inputThread = CreateThread(NULL, 0x20000, inputThread, NULL, 0, NULL);
    }
    return TRUE;
}
