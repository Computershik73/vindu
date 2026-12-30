// ALPC, the kernel's messages between Windows' processes, among the threads of this one. RPC, COM's calls between
// apartments and CoreMessaging are made of it; a system service that an app cannot do without runs in the app's process
// (guest/vindurt) and is spoken to in this way, as if it were elsewhere.
#include <algorithm>

#include "nt.h"

bool condWait(Thread* t, u64 deadline);
u64 deadlineOf(const i64* timeout);

namespace {

struct Head { u16 data, total, type, dataInfo; ClientId client; u32 id, view; };  // PORT_MESSAGE
static_assert(sizeof(Head) == 24, "PORT_MESSAGE");
enum { REQUEST = 1, REPLY = 2, DATAGRAM = 3, PORT_CLOSED = 5, CONNECT = 10, CONNECT_REPLY = 11, CONTINUES = 0x2000 };
enum : u32 { F_REPLY = 1, F_RELEASE = 0x10000, F_SYNC = 0x20000, F_ALERTABLE = 0x200000 };
enum : u32 { A_SECURITY = 0x80000000, A_VIEW = 0x40000000, A_CONTEXT = 0x20000000, A_HANDLE = 0x10000000, A_TOKEN = 0x8000000,
             A_DIRECT = 0x4000000, A_WORK = 0x2000000 };

struct Attributes { u32 allocated, valid; };
struct ViewAttr { u32 flags, section; gva base; u32 size; };
struct ContextAttr { gva port, message; u32 sequence, id, callback; };
struct HandleAttr { u32 flags, handle, type, access; };

struct Port;
struct Message {
    std::vector<u8> bytes;  // with its head
    u32 id = 0;
    Port* from = nullptr;   // who sent it, referenced
    Port* to = nullptr;     // the communication port it came in by: whose context the receiver gets
    gva context = 0;        // the sender's own word for it, given back with the answer
    Thread* waiter = nullptr;
    Message* answer = nullptr;
    bool refused = false;
    u32 has = 0;
    ViewAttr view{};
    Obj* object = nullptr;
    HandleAttr handle{};
    Head& head() { return *reinterpret_cast<Head*>(bytes.data()); }
    ~Message();
};

struct Port : Obj {
    enum Kind { Connection, Server, Client } kind;
    Port* peer = nullptr;       // not referenced; both forget the other when one goes
    Port* listener = nullptr;   // a server's communication port: its messages are in the connection port's queue
    gva context = 0;
    std::vector<Message*> queue;
    IoPort* completion = nullptr;
    u32 completionKey = 0, sequence = 0, maxLength = 0;
    bool closed = false, connected = false;
    explicit Port(Kind k) : Obj(OT::Port), kind(k) {}
    ~Port() override;
    Port* box() { return listener ? listener : this; }
    bool ready(Thread*) override { return !box()->queue.empty(); }
};

std::map<u32, Message*> g_open;  // messages that somebody has received and that an answer may still come to
u32 g_nextId = 0x10;

Message::~Message() {
    if (from) unref(from);
    if (to) unref(to);
    if (object) unref(object);
    delete answer;
}

void deliver(Port* p, Message* m) {
    Port* b = p->box();
    b->queue.push_back(m);
    signalObj(b);
    if (p != b) signalObj(p);
    if (b->completion) post(b->completion, Completion{b->completionKey, m->id, ST_OK, 0});
}

void hangUp(Port* p) {  // the other side is told, and whoever still waits for an answer of ours
    if (p->closed) return;
    p->closed = true;
    if (Port* q = p->peer) {
        q->peer = nullptr;
        p->peer = nullptr;
        if (!q->closed) {
            Message* m = new Message;
            m->bytes.resize(sizeof(Head));
            m->head().total = sizeof(Head);
            m->head().type = PORT_CLOSED;
            m->head().client = ClientId{0x100, 0};
            m->to = q;
            ref(q);
            deliver(q, m);
        }
    }
    for (auto& o : g_open)
        if (o.second->waiter && (o.second->to == p || o.second->from == p)) {
            o.second->refused = true;
            pthread_cond_signal(&o.second->waiter->cv);
        }
}

Port::~Port() {
    hangUp(this);
    for (Message* m : queue)
        if (!m->waiter) delete m;
    if (completion) unref(completion);
    if (listener) unref(listener);
}

gva attribute(gva at, u32 flag) {  // where an attribute is among those there is room for
    Attributes* a = G<Attributes>(at);
    static const struct { u32 flag, size; } order[] = {{A_SECURITY, 12}, {A_VIEW, 16}, {A_CONTEXT, 20}, {A_HANDLE, 16}, {A_TOKEN, 24}, {A_DIRECT, 4}, {A_WORK, 8}};
    gva p = at + 8;
    for (auto& o : order) {
        if (!(a->allocated & o.flag)) continue;
        if (o.flag == flag) return p;
        p += o.size;
    }
    return 0;
}

Message* take(gva msg, gva attrs, Port* from) {
    Message* m = new Message;
    if (msg) {
        const Head* h = G<Head>(msg);
        u32 n = std::max<u32>(h->total, sizeof(Head));
        m->bytes.assign(G<u8>(msg), G<u8>(msg) + n);
        m->head().total = n;
    } else {
        m->bytes.resize(sizeof(Head));
        m->head().total = sizeof(Head);
    }
    m->from = from;
    if (from) ref(from);
    if (attrs) {
        Attributes* a = G<Attributes>(attrs);
        if (a->valid & A_CONTEXT)
            if (gva p = attribute(attrs, A_CONTEXT)) m->context = G<ContextAttr>(p)->message;
        if (a->valid & A_VIEW)
            if (gva p = attribute(attrs, A_VIEW)) m->view = *G<ViewAttr>(p), m->has |= A_VIEW;
        if (a->valid & A_HANDLE)
            if (gva p = attribute(attrs, A_HANDLE)) {
                m->handle = *G<HandleAttr>(p);
                m->object = byHandle(m->handle.handle);
                if (m->object) ref(m->object), m->has |= A_HANDLE;
            }
    }
    return m;
}

u32 give(Message* m, Port* p, gva buffer, gva room, gva attrs) {
    u32 n = m->bytes.size();
    if (room) {
        u32 had = *G<u32>(room);
        *G<u32>(room) = n;
        if (had < n) return ST_BUFFER_TOO_SMALL;
    }
    m->head().id = m->id;
    memcpy(G<void>(buffer), m->bytes.data(), n);
    if (attrs) {
        Attributes* a = G<Attributes>(attrs);
        a->valid = 0;
        if (gva x = attribute(attrs, A_CONTEXT)) {
            Port* own = m->to ? m->to : p;
            *G<ContextAttr>(x) = ContextAttr{own->context, m->context, ++own->sequence, m->id, 0};
            a->valid |= A_CONTEXT;
        }
        if (m->has & A_VIEW)
            if (gva x = attribute(attrs, A_VIEW)) *G<ViewAttr>(x) = m->view, a->valid |= A_VIEW;
        if (m->has & A_HANDLE)
            if (gva x = attribute(attrs, A_HANDLE)) {
                HandleAttr h = m->handle;
                ref(m->object);
                h.handle = addHandle(m->object);
                *G<HandleAttr>(x) = h;
                a->valid |= A_HANDLE;
            }
        // Who sends, for those who serve only: rpcrt4 has no room for it in the callers' frames, though it says that it has.
        if (gva x = p->kind == Port::Client ? 0 : attribute(attrs, A_TOKEN)) {
            u64 v[3] = {0x1234, 0x3E7, 1};
            memcpy(G<void>(x), v, 24);
            a->valid |= A_TOKEN;
        }
    }
    return ST_OK;
}

wstr portName(const wstr& n) { return lower(n); }

}  // namespace

SYS(NtAlpcCreatePort) {  // *port, attributes, port attributes
    Lock l;
    const ObjAttr* oa = a[1] ? G<ObjAttr>(a[1]) : nullptr;
    wstr n = objectName(oa);
    if (g_trace || g_snaps) logf("vindu: ALPC port %s", narrow(n).c_str());
    if (!n.empty() && findNamed(n)) return ST_NAME_COLLISION;
    Port* p = new Port(Port::Connection);
    if (a[2]) p->maxLength = G<u32>(a[2])[4];
    if (!n.empty()) setNamed(n, p);
    *G<u32>(a[0]) = addHandle(p);
    return ST_OK;
}

static u32 connect(Thread* t, gva handle, const wstr& name, u32 flags, gva msg, gva room, gva outAttrs, gva inAttrs, gva timeout) {
    Obj* o = findNamed(portName(name));
    if (g_trace || g_snaps) logf("vindu: ALPC connection to %s%s", narrow(name).c_str(), o ? "" : " (absent)");
    if (!o || o->type != OT::Port) return ST_NAME_NOT_FOUND;
    Port *s = static_cast<Port*>(o), *c = new Port(Port::Client);
    if (s->kind != Port::Connection) return ST_NAME_NOT_FOUND;
    Message* m = take(msg, outAttrs, c);
    m->id = g_nextId += 4;
    m->head().type = CONNECT | CONTINUES;
    m->head().client = ClientId{0x100, t->tid};
    g_open[m->id] = m;
    bool sync = flags & F_SYNC;
    if (sync) m->waiter = t;
    u32 h = addHandle(c);
    *G<u32>(handle) = h;
    deliver(s, m);
    if (!sync) return ST_OK;
    u64 deadline = deadlineOf(timeout ? G<i64>(timeout) : nullptr);
    while (!m->answer && !m->refused)
        if (!condWait(t, deadline)) break;
    u32 st = ST_OK;
    if (m->answer) st = msg ? give(m->answer, c, msg, room, inAttrs) : static_cast<u32>(ST_OK);
    else st = m->refused ? 0xC0000041 : static_cast<u32>(ST_TIMEOUT);  // STATUS_PORT_CONNECTION_REFUSED
    g_open.erase(m->id);
    auto& q = s->queue;
    q.erase(std::remove(q.begin(), q.end(), m), q.end());
    delete m;
    return st;
}
SYS(NtAlpcConnectPort) {  // *port, name, attributes, port attributes, flags, sid, message, *size, out, in, timeout
    Lock l;
    return connect(a.t, a[0], text(G<UStr>(a[1])), a[4], a[6], a[7], a[8], a[9], a[10]);
}
SYS(NtAlpcConnectPortEx) {  // *port, connection attributes, client attributes, port attributes, flags, sd, message, *size, out, in, timeout
    Lock l;
    return connect(a.t, a[0], objectName(G<ObjAttr>(a[1])), a[4], a[6], a[7], a[8], a[9], a[10]);
}

SYS(NtAlpcAcceptConnectPort) {  // *port, connection port, flags, attributes, port attributes, context, request, its attributes, accept
    Lock l;
    Port* s = as<Port>(a[1], OT::Port);
    if (!s) return ST_INVALID_HANDLE;
    auto it = g_open.find(G<Head>(a[6])->id);
    if (it == g_open.end()) return 0xC000000B;
    Message* m = it->second;
    if (!(a[8] & 0xFF)) {
        if (m->waiter) {
            m->refused = true;
            pthread_cond_signal(&m->waiter->cv);
        } else {
            Port* c = m->from;
            hangUp(c);
            c->closed = false;
            Message* no = new Message;
            no->bytes.resize(sizeof(Head));
            no->head().total = sizeof(Head);
            no->head().type = PORT_CLOSED;
            deliver(c, no);
            g_open.erase(it);
            delete m;
        }
        return ST_OK;
    }
    Port* p = new Port(Port::Server);
    p->listener = s->box();
    ref(p->listener);
    p->context = a[5];
    p->peer = m->from;
    p->connected = true;
    m->from->peer = p;
    m->from->connected = true;
    *G<u32>(a[0]) = addHandle(p);
    Message* r = take(a[6], a[7], p);
    r->id = m->id;
    r->head().type = CONNECT_REPLY;
    r->context = m->context;
    if (m->waiter) {
        m->answer = r;
        pthread_cond_signal(&m->waiter->cv);
    } else {
        Port* c = m->from;
        r->to = c;
        ref(c);
        g_open.erase(it);
        deliver(c, r);
        delete m;
    }
    return ST_OK;
}

// Sends one message: an answer, a request or a datagram. Of a request whose answer the thread waits for, *asked is the message.
static u32 sendMessage(Thread* t, Port* p, u32 flags, gva message, gva attributes, Message** asked) {
    Head* h = G<Head>(message);
    auto it = h->id ? g_open.find(h->id) : g_open.end();
    if (it != g_open.end() && !(it->second->from == p && p->kind == Port::Client)) {  // an answer
        Message* q = it->second;
        Message* r = take(message, attributes, p);
        r->id = q->id;
        r->head().type = REPLY;
        r->head().client = ClientId{0x100, t->tid};
        r->context = q->context;
        g_open.erase(it);
        if (q->waiter) {
            q->answer = r;  // whoever waits deletes both
            pthread_cond_signal(&q->waiter->cv);
        } else {
            r->to = q->from;
            ref(r->to);
            deliver(r->to, r);
            delete q;
        }
        return ST_OK;
    }
    if (h->id && it == g_open.end()) return 0xC0000703;  // STATUS_REPLY_MESSAGE_MISMATCH
    Port* to = p->kind == Port::Connection ? p : p->peer;  // a connection port's own messages come back to it
    if (p->closed || !to) return 0xC0000700;               // STATUS_LPC_REPLY_LOST: nobody is there
    Message* m = take(message, attributes, p);
    m->id = g_nextId += 4;
    bool sync = flags & F_SYNC, final = flags & F_RELEASE;
    m->head().type = final ? DATAGRAM : REQUEST | CONTINUES;
    m->head().client = ClientId{0x100, t->tid};
    m->to = to;
    ref(to);
    if (!final) g_open[m->id] = m;
    if (sync) m->waiter = t;
    h->id = m->id;
    if (sync && asked) *asked = m;
    deliver(to, m);
    return ST_OK;
}

u32 alpcSend(Thread* t, u32 port, u32 flags, gva message) {  // what a worker of a pool has left to be sent on its way back
    Port* p = as<Port>(port, OT::Port);
    return p ? sendMessage(t, p, flags & ~F_SYNC, message, 0, nullptr) : static_cast<u32>(ST_INVALID_HANDLE);
}

SYS(NtAlpcSendWaitReceivePort) {  // port, flags, send, its attributes, receive, *size, its attributes, timeout
    Lock l;
    Port* p = as<Port>(a[0], OT::Port);
    if (!p) return ST_INVALID_HANDLE;
    ref(p);
    struct Drop { Port* p; ~Drop() { unref(p); } } drop{p};
    u32 flags = a[1];
    const i64* timeout = a[7] ? G<i64>(a[7]) : nullptr;
    if (a[2]) {
        Message* m = nullptr;
        u32 st = sendMessage(a.t, p, flags, a[2], a[3], &m);
        if (st) return st;
        if (m) {
            Port* to = p->peer;
            u64 deadline = deadlineOf(timeout);
            while (!m->answer && !m->refused)
                if (!condWait(a.t, deadline)) break;
            st = m->answer ? (a[4] ? give(m->answer, p, a[4], a[5], a[6]) : static_cast<u32>(ST_OK)) : m->refused ? 0xC0000253 : static_cast<u32>(ST_TIMEOUT);
            g_open.erase(m->id);
            if (to) {
                auto& q = to->box()->queue;
                q.erase(std::remove(q.begin(), q.end(), m), q.end());
            }
            delete m;
            return st;
        }
    }
    if (!a[4]) return ST_OK;
    Port* b = p->box();
    Obj* o = b;
    while (b->queue.empty()) {
        if (p->closed) return 0xC0000037;  // STATUS_PORT_DISCONNECTED
        u32 st = waitFor(a.t, &o, 1, false, flags & F_ALERTABLE, timeout);
        if (st) return st;
    }
    Message* m = b->queue.front();
    u32 st = give(m, p, a[4], a[5], a[6]);
    if (st) return st;
    b->queue.erase(b->queue.begin());
    if (!g_open.count(m->id) || g_open[m->id] != m) delete m;  // nothing can come back to it
    return ST_OK;
}

SYS(NtAlpcDisconnectPort) {
    Lock l;
    Port* p = as<Port>(a[0], OT::Port);
    if (!p) return ST_INVALID_HANDLE;
    hangUp(p);
    return ST_OK;
}
SYS(NtAlpcSetInformation) {
    Lock l;
    Port* p = as<Port>(a[0], OT::Port);
    if (!p) return ST_INVALID_HANDLE;
    if (a[1] == 2) {  // a completion port that is told of each message
        const u32* i = G<u32>(a[2]);
        IoPort* c = as<IoPort>(i[1], OT::IoPort);
        if (!c) return ST_INVALID_HANDLE;
        ref(c);
        Port* b = p->box();
        if (b->completion) unref(b->completion);
        b->completion = c;
        b->completionKey = i[0];
        for (Message* m : b->queue) post(c, Completion{b->completionKey, m->id, ST_OK, 0});
        return ST_OK;
    }
    if (g_trace || g_snaps) logf("vindu: NtAlpcSetInformation class %u", a[1]);
    return ST_NOT_SUPPORTED;
}
SYS(NtAlpcQueryInformation) {
    Lock l;
    Port* p = as<Port>(a[0], OT::Port);
    if (a[1] == 0) {
        if (!p) return ST_INVALID_HANDLE;
        u32* o = G<u32>(a[2]);
        o[0] = 0;
        o[1] = p->sequence;
        o[2] = p->context;
        if (a[4]) *G<u32>(a[4]) = 12;
        return ST_OK;
    }
    logf("vindu: NtAlpcQueryInformation class %u", a[1]);
    return ST_NOT_SUPPORTED;
}
extern const u8 SID_USER[28];
SYS(NtAlpcQueryInformationMessage) {  // port, message, class, buffer, size, *needed
    if (a[2] == 0) {  // the sender's SID
        if (a[5]) *G<u32>(a[5]) = 28;
        if (a[4] < 28) return ST_BUFFER_TOO_SMALL;
        memcpy(G<void>(a[3]), SID_USER, 28);
        return ST_OK;
    }
    logf("vindu: NtAlpcQueryInformationMessage class %u", a[2]);
    return ST_NOT_SUPPORTED;
}
SYS(NtAlpcCancelMessage) { return ST_OK; }
SYS(NtAlpcImpersonateClientOfPort) {
    a.t->impersonates = true;
    return ST_OK;
}
SYS(NtAlpcImpersonateClientContainerOfPort) { return ST_OK; }
SYS(NtAlpcCreateSecurityContext) {
    static u32 n;
    G<u32>(a[2])[2] = ++n;
    return ST_OK;
}
SYS(NtAlpcDeleteSecurityContext) { return ST_OK; }
SYS(NtAlpcRevokeSecurityContext) { return ST_OK; }
SYS(NtAlpcCreateResourceReserve) {
    static u32 n;
    *G<u32>(a[3]) = ++n;
    return ST_OK;
}
SYS(NtAlpcDeleteResourceReserve) { return ST_OK; }
SYS(NtAlpcOpenSenderProcess) {
    Lock l;
    *G<u32>(a[0]) = addHandle(new Simple(OT::Process));
    return ST_OK;
}
SYS(NtAlpcOpenSenderThread) {
    Lock l;
    ref(a.t);
    *G<u32>(a[0]) = addHandle(a.t);
    return ST_OK;
}

// Sections for data too large for a message: both sides are in one address space, so one piece of memory serves both.
static std::map<u32, u32> g_sections;  // number -> size
SYS(NtAlpcCreatePortSection) {  // port, flags, section, size, *number, *real size
    Lock l;
    static u32 n = 0x100;
    u32 size = (a[3] + 0xFFFF) & ~0xFFFFu;
    g_sections[++n] = size;
    *G<u32>(a[4]) = n;
    *G<u32>(a[5]) = size;
    return ST_OK;
}
SYS(NtAlpcDeletePortSection) { return ST_OK; }
SYS(NtAlpcCreateSectionView) {  // port, flags, view
    Lock l;
    ViewAttr* v = G<ViewAttr>(a[2]);
    v->size = (v->size + 0xFFF) & ~0xFFFu;
    v->base = vmReserve(0, v->size, PG_RW, MEM_MAPPED_, true, false);
    return v->base ? ST_OK : ST_NO_MEMORY;
}
SYS(NtAlpcDeleteSectionView) {  // port, flags, base: the other side may still have it, so it stays
    return ST_OK;
}
