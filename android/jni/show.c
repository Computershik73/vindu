/* The activity's end of the line to vindu-run (core/nt/link.cpp): starts it, copies its pictures to the Surface, passes touches on. */
#include <android/native_window_jni.h>
#include <arm_neon.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <sys/wait.h>
#include <unistd.h>

#include "sound.h"

typedef struct { uint32_t kind, a, b, c, d; } Message;                                /* from the program */
typedef struct { uint32_t kind, id; int32_t x, y; uint32_t time, flags; } Input;      /* to it */
typedef struct {
    int line;
    pid_t pid;
    pthread_mutex_t lock;
    ANativeWindow *window;
    uint8_t *memory;
    size_t bytes;
    uint32_t width, height, stride, slots;
    Sound *sound;
    int quiet;
    int last;                                                                          /* the picture on the screen */
} Host;

static void say(Host *h, uint32_t kind, uint32_t id, int x, int y, uint32_t time) {
    Input i = {kind, id, x, y, time, 0};
    while (send(h->line, &i, sizeof i, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
}

/* The picture to the window; the lock is held. The program's pixels are B, G, R, A, Android's R, G, B, X. */
static void draw(Host *h) {
    ANativeWindow_Buffer b;
    if (!h->window || !h->memory || h->last < 0) return;
    ANativeWindow_setBuffersGeometry(h->window, h->width, h->height, WINDOW_FORMAT_RGBX_8888);
    if (ANativeWindow_lock(h->window, &b, NULL)) return;
    const uint8_t *from = h->memory + (size_t)h->stride * h->height * h->last;
    uint32_t rows = (uint32_t)b.height < h->height ? (uint32_t)b.height : h->height, n = (uint32_t)b.width < h->width ? (uint32_t)b.width : h->width;
    for (uint32_t y = 0; y < rows; y++) {
        const uint8_t *s = from + (size_t)y * h->stride;
        uint8_t *d = (uint8_t *)b.bits + (size_t)y * b.stride * 4;
        uint32_t x = 0;
        for (; x + 16 <= n; x += 16, s += 64, d += 64) {
            uint8x16x4_t p = vld4q_u8(s);
            uint8x16_t t = p.val[0];
            p.val[0] = p.val[2];
            p.val[2] = t;
            vst4q_u8(d, p);
        }
        for (; x < n; x++, s += 4, d += 4) d[0] = s[2], d[1] = s[1], d[2] = s[0], d[3] = 255;
    }
    ANativeWindow_unlockAndPost(h->window);
}

/* fds: open files that the program is to have under the same numbers. Gives 0 when it cannot be started. */
JNIEXPORT jlong JNICALL Java_app_vindu_runtime_Show_start(JNIEnv *env, jclass c, jobjectArray command, jstring folder, jstring log, jintArray fds) {
    int pair[2], n = (*env)->GetArrayLength(env, command), k = (*env)->GetArrayLength(env, fds);
    char **argv = calloc(n + 1, sizeof *argv);
    jint keep[16];
    if (!argv || k > 16 || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return 0;
    (*env)->GetIntArrayRegion(env, fds, 0, k, keep);
    for (int i = 0; i < n; i++) {
        jstring s = (*env)->GetObjectArrayElement(env, command, i);
        const char *u = (*env)->GetStringUTFChars(env, s, NULL);
        argv[i] = strdup(u);
        (*env)->ReleaseStringUTFChars(env, s, u);
        (*env)->DeleteLocalRef(env, s);
    }
    const char *dir = (*env)->GetStringUTFChars(env, folder, NULL), *to = (*env)->GetStringUTFChars(env, log, NULL);
    long most = sysconf(_SC_OPEN_MAX);
    if (most < 0 || most > 4096) most = 4096;
    /* Out of the way of number 3, which the line has over there. */
    int line = fcntl(pair[1], F_DUPFD_CLOEXEC, 64), text = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0660);
    pid_t pid = fork();
    if (!pid) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        for (int s = 1; s < 32; s++) signal(s, SIG_DFL);
        dup2(line, 3);
        if (text >= 0) dup2(text, 1), dup2(text, 2);
        for (int f = 4; f < most; f++) {
            int kept = 0;
            for (int i = 0; i < k; i++) kept |= keep[i] == f;
            if (kept) fcntl(f, F_SETFD, 0); else syscall(__NR_close, f);  /* bionic's close() looks whose it is, and may abort */
        }
        if (chdir(dir)) {}
        execv(argv[0], argv);
        _exit(127);
    }
    (*env)->ReleaseStringUTFChars(env, folder, dir);
    (*env)->ReleaseStringUTFChars(env, log, to);
    close(pair[1]);
    if (line >= 0) close(line);
    if (text >= 0) close(text);
    for (int i = 0; i < n; i++) free(argv[i]);
    free(argv);
    Host *h = pid < 0 ? NULL : calloc(1, sizeof *h);
    if (!h) { close(pair[0]); return 0; }
    pthread_mutex_init(&h->lock, NULL);
    h->line = pair[0];
    h->pid = pid;
    h->last = -1;
    return (jlong)(intptr_t)h;
}

/* A name is looked up here: only Android's own libc knows the way to its servers, its private DNS and its VPN. Each on a thread of its own. */
typedef struct { int line; uint32_t id, family; char name[512]; } Question;
static void *lookUp(void *p) {
    enum { MOST = 32 };
    struct { Input head; uint8_t address[MOST][16]; } a = {{101, 0, 0, 0, 0, 0}, {{0}}};
    Question *q = p;
    struct addrinfo hint = {0}, *all = NULL;
    hint.ai_family = q->family == 6 ? AF_INET6 : AF_INET;
    hint.ai_socktype = SOCK_STREAM;
    a.head.id = q->id;
    if (!getaddrinfo(q->name, NULL, &hint, &all))
        for (struct addrinfo *i = all; i && a.head.x < MOST; i = i->ai_next) {
            if (i->ai_family != hint.ai_family) continue;
            if (q->family == 6) memcpy(a.address[a.head.x++], &((struct sockaddr_in6 *)i->ai_addr)->sin6_addr, 16);
            else memcpy(a.address[a.head.x++], &((struct sockaddr_in *)i->ai_addr)->sin_addr, 4);
        }
    if (all) freeaddrinfo(all);
    while (send(q->line, &a, sizeof a.head + a.head.x * 16, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
    close(q->line);
    free(q);
    return NULL;
}
static void ask(Host *h, const Message *m, const char *name, size_t room) {
    Question *q = calloc(1, sizeof *q);
    pthread_t t;
    if (!q) return;
    q->line = fcntl(h->line, F_DUPFD_CLOEXEC, 0);  /* (the line may be gone before the answer) */
    q->id = m->a, q->family = m->b;
    if (m->c <= room && m->c < sizeof q->name) memcpy(q->name, name, m->c);
    if (pthread_create(&t, NULL, lookUp, q)) lookUp(q); else pthread_detach(t);
}

/* Shows the program until it ends, on a thread of its own: gives its exit code, or 256 and the signal that killed it. */
JNIEXPORT jint JNICALL Java_app_vindu_runtime_Show_run(JNIEnv *env, jobject me, jlong host) {
    Host *h = (Host *)(intptr_t)host;
    jmethodID shown = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, me), "shown", "()V"), told = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, me), "told", "(II)V"),
              keep = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, me), "keep", "(JIZ[B)V");
    int first = 1, status = 0;
    enum { MORE = 65536 };                                                             /* a name to look up, or an app's passwords */
    char *more = malloc(MORE);
    while (more) {
        Message m;
        struct iovec v[2] = {{&m, sizeof m}, {more, MORE}};
        union { struct cmsghdr align; char room[CMSG_SPACE(sizeof(int))]; } u;
        struct msghdr g = {0};
        int fd = -1;
        g.msg_iov = v, g.msg_iovlen = 2, g.msg_control = &u, g.msg_controllen = sizeof u;
        ssize_t n = recvmsg(h->line, &g, MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (struct cmsghdr *c = CMSG_FIRSTHDR(&g); c; c = CMSG_NXTHDR(&g, c))
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(c), sizeof fd);
        if (n < (ssize_t)sizeof m) continue;
        pthread_mutex_lock(&h->lock);
        if (m.kind == 1 && fd >= 0) {
            if (h->memory) munmap(h->memory, h->bytes);
            h->width = m.a, h->height = m.b, h->stride = m.c, h->slots = m.d, h->last = -1;
            h->bytes = (size_t)m.c * m.b * m.d;
            h->memory = mmap(NULL, h->bytes, PROT_READ, MAP_SHARED, fd, 0);
            if (h->memory == MAP_FAILED) h->memory = NULL;
        } else if (m.kind == 2 && m.a < h->slots) {
            int before = h->last;
            h->last = m.a;
            draw(h);
            if (before >= 0) say(h, 100, before, 0, 0, 0);  /* that one may be drawn over */
        }
        if (m.kind == 7 && fd >= 0 && !h->sound) h->sound = soundOpen(fd, m.b, h->quiet);
        Sound *sound = h->sound;
        pthread_mutex_unlock(&h->lock);
        if (m.kind == 8) soundWanted(sound, m.a);
        if (m.kind == 9) ask(h, &m, more, n - sizeof m);
        if (m.kind == 10 && m.c <= n - sizeof m) {
            jbyteArray a = (*env)->NewByteArray(env, m.c);
            if (a) {
                (*env)->SetByteArrayRegion(env, a, 0, m.c, (const jbyte *)more);
                (*env)->CallVoidMethod(env, me, keep, host, (jint)m.a, (jboolean)(m.b == 1), a);
                (*env)->DeleteLocalRef(env, a);
            }
            memset(more, 0, m.c);
        }
        if (fd >= 0) close(fd);
        if (m.kind >= 4 && m.kind <= 6) (*env)->CallVoidMethod(env, me, told, (jint)m.kind, (jint)m.a);
        if (m.kind == 2 && first) {
            first = 0;
            (*env)->CallVoidMethod(env, me, shown);
        }
    }
    free(more);
    kill(h->pid, SIGKILL);
    while (waitpid(h->pid, &status, 0) < 0 && errno == EINTR) {}
    pthread_mutex_lock(&h->lock);
    Sound *sound = h->sound;
    h->sound = NULL;
    pthread_mutex_unlock(&h->lock);
    soundClose(sound);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 256 + WTERMSIG(status);
}

JNIEXPORT void JNICALL Java_app_vindu_runtime_Show_surface(JNIEnv *env, jclass c, jlong host, jobject surface) {
    Host *h = (Host *)(intptr_t)host;
    pthread_mutex_lock(&h->lock);
    if (h->window) ANativeWindow_release(h->window);
    h->window = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    draw(h);
    pthread_mutex_unlock(&h->lock);
}
JNIEXPORT void JNICALL Java_app_vindu_runtime_Show_input(JNIEnv *env, jclass c, jlong host, jint kind, jint id, jint x, jint y, jint time) {
    say((Host *)(intptr_t)host, kind, id, x, y, time);
}
/* Whether its sound is to rest, and with it the program's idea of how far a tune is. */
JNIEXPORT void JNICALL Java_app_vindu_runtime_Show_quiet(JNIEnv *env, jclass c, jlong host, jboolean on) {
    Host *h = (Host *)(intptr_t)host;
    pthread_mutex_lock(&h->lock);
    h->quiet = on;
    soundQuiet(h->sound, on);
    pthread_mutex_unlock(&h->lock);
}
/* What a developer asks for over USB (adb shell setprop debug.vindu.log "--snaps"): more options for the program, and its log where adb can read it. */
JNIEXPORT jstring JNICALL Java_app_vindu_runtime_Show_asked(JNIEnv *env, jclass c) {
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.vindu.log", v);
    return (*env)->NewStringUTF(env, v);
}
/* {102, its number, 1 done or 0 not, how many bytes} and these */
JNIEXPORT void JNICALL Java_app_vindu_runtime_Show_kept(JNIEnv *env, jclass c, jlong host, jint number, jbyteArray data) {
    jsize n = data ? (*env)->GetArrayLength(env, data) : 0;
    uint8_t *b = calloc(1, sizeof(Input) + n);
    if (!b) return;
    Input head = {102, number, data != NULL, n, 0, 0};
    memcpy(b, &head, sizeof head);
    if (n) (*env)->GetByteArrayRegion(env, data, 0, n, (jbyte *)b + sizeof head);
    while (send(((Host *)(intptr_t)host)->line, b, sizeof head + n, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
    memset(b, 0, sizeof head + n);
    free(b);
}
/* The program goes when the line does; run() then comes back. */
JNIEXPORT void JNICALL Java_app_vindu_runtime_Show_stop(JNIEnv *env, jclass c, jlong host) {
    shutdown(((Host *)(intptr_t)host)->line, SHUT_RDWR);
}
