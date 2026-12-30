// Winsock's kernel side, \Device\Afd, over the sockets of the system below. mswsock.dll is Windows' own; what it asks is the requests' numbers
// 0x12003 (bind) and on, with the structures of 15063's 32-bit afd.sys. A request that has to wait is finished by one thread that polls for all.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>

#include "host.h"
#include "nt.h"

namespace {
enum : u32 {
    CTL_BIND = 0x12003, CTL_CONNECT = 0x12007, CTL_LISTEN = 0x1200B, CTL_WAIT_LISTEN = 0x1200C, CTL_ACCEPT = 0x12010, CTL_RECV = 0x12017, CTL_RECV_FROM = 0x1201B,
    CTL_SEND = 0x1201F, CTL_SEND_TO = 0x12023, CTL_POLL = 0x12024, CTL_DISCONNECT = 0x1202B, CTL_NAME = 0x1202F, CTL_HANDLES = 0x12037, CTL_SET_INFO = 0x1203B, CTL_PEER = 0x1203F,
    CTL_GET_CONTEXT = 0x12043, CTL_SET_CONTEXT = 0x12047, CTL_GET_INFO = 0x1207B, CTL_SUPER_ACCEPT = 0x12083, CTL_EVENT_SELECT = 0x12087, CTL_ENUM_EVENTS = 0x1208B,
    CTL_LIST = 0x120B3, CTL_LIST_CHANGE = 0x120B4, CTL_TRANSPORT = 0x120BF, CTL_SUPER_CONNECT = 0x120C7, CTL_SUPER_DISCONNECT = 0x120CB,
};
enum : u32 { ON_READ = 1, ON_URGENT = 2, ON_WRITE = 4, ON_CLOSE = 8, ON_RESET = 0x10, ON_LOCAL_CLOSE = 0x20, ON_CONNECT = 0x40, ON_ACCEPT = 0x80, ON_CONNECT_FAIL = 0x100, EVENTS = 13 };
enum : u32 { ST_WOULD_BLOCK = 0xC00000A3, ST_IN_USE = 0xC000020A, ST_REFUSED = 0xC0000236, ST_RESET = 0xC000020D, ST_ABORTED = 0xC0000241, ST_NET_UNREACHABLE = 0xC000023C,
             ST_HOST_UNREACHABLE = 0xC000023D, ST_IO_TIMEOUT = 0xC00000B5, ST_NOT_CONNECTED = 0xC0000140, ST_BAD_ADDRESS = 0xC0000141, ST_IS_CONNECTED = 0xC0000238,
             ST_DISCONNECTED = 0xC000020C, ST_TRUNCATED = 0x80000005, ST_NO_PROTOCOL = 0xC0000239 };

struct Buffer { u32 size; gva data; };  // WSABUF
struct Endpoint;
struct Request {
    u32 kind = 0;                       // the request's number
    Endpoint* on = nullptr;             // by whose handle it was asked; whoever closes it ends the request first
    Endpoint* via = nullptr;            // the socket that it is about, most often the same
    Event* event = nullptr;
    gva apc = 0, context = 0, status = 0;
    Thread* thread = nullptr;
    std::vector<iovec> data;
    size_t done = 0;                    // of a stream's bytes that go out
    int flags = 0;
    gva address = 0, addressLength = 0, out = 0;
    u32 room = 0;
    // a question about several sockets
    struct Asked { Endpoint* e; u32 handle, events; };
    std::vector<Asked> asked;
    u64 until = 0;                      // of the monotonic clock; 0: for ever
};
struct Endpoint : File {
    int family = 0, kind = 0, protocol = 0;
    bool blocking = true, listening = false, connecting = false, connected = false, bound = false, noPort = false, helper = false;
    std::vector<u8> own;                // what mswsock keeps with it
    std::vector<Request*> requests;     // that wait
    Event* event = nullptr;             // WSAEventSelect's: these events set it, those have, and those may not again until the program does what the event was for
    u32 wants = 0, has = 0, told = 0, results[EVENTS] = {};
    struct Waiting { int fd; i32 number; };
    std::vector<Waiting> accepted;
    i32 number = 0;
    bool signaled = false;
    bool ready(Thread*) override { return signaled; }
    ~Endpoint() override;
};
std::vector<Endpoint*> g_ends;
std::vector<Request*> g_polls;          // CTL_POLL's
int g_wake[2] = {-1, -1};

u32 failure(int e) {
    switch (e) {
    case 0: return ST_OK;
    case EAGAIN: return ST_WOULD_BLOCK;
    case EACCES: case EPERM: return ST_ACCESS_DENIED;
    case EADDRINUSE: return ST_IN_USE;
    case EADDRNOTAVAIL: case EAFNOSUPPORT: return ST_BAD_ADDRESS;
    case ECONNREFUSED: return ST_REFUSED;
    case ECONNRESET: case EPIPE: return ST_RESET;
    case ECONNABORTED: return ST_ABORTED;
    case ENETUNREACH: case ENETDOWN: return ST_NET_UNREACHABLE;
    case EHOSTUNREACH: case EHOSTDOWN: return ST_HOST_UNREACHABLE;
    case ETIMEDOUT: return ST_IO_TIMEOUT;
    case ENOTCONN: case EDESTADDRREQ: return ST_NOT_CONNECTED;
    case EISCONN: return ST_IS_CONNECTED;
    case EMSGSIZE: return ST_TRUNCATED;
    case EFAULT: return ST_ACCESS_VIOLATION;
    case ENOPROTOOPT: return ST_NO_PROTOCOL;
    case ENOBUFS: case ENOMEM: return ST_INSUFFICIENT_RESOURCES;
    }
    return ST_INVALID_PARAMETER;
}
void wake() { char c = 0; if (g_wake[1] >= 0) while (write(g_wake[1], &c, 1) < 0 && errno == EINTR) {} }

// Addresses are alike in both systems, but for the number of the sixth protocol's family.
socklen_t fromGuest(const void* p, u32 n, sockaddr_storage* s) {
    memset(s, 0, sizeof *s);
    memcpy(s, p, std::min<u32>(n, sizeof *s));
    if (s->ss_family == 23) s->ss_family = AF_INET6;
    return s->ss_family == AF_INET6 ? sizeof(sockaddr_in6) : s->ss_family == AF_INET ? sizeof(sockaddr_in) : 0;
}
u32 toGuest(sockaddr_storage* s, socklen_t n, gva to, u32 room) {
    if (s->ss_family == AF_INET6) s->ss_family = 23;
    u32 k = std::min<u32>(n, room);
    memcpy(G<void>(to), s, k);
    return k;
}

void finish(Request* q, u32 status, u32 info) {  // its answer, wherever it is wanted; the request is no more
    if (vmIsGuest(q->status)) *G<IoStatus>(q->status) = IoStatus{status, info};
    if (q->event) {
        q->event->set = true;
        signalObj(q->event);
        unref(q->event);
    }
    if (q->apc) queueApc(q->thread, Apc{q->apc, q->context, q->status, 0});
    else if (q->on && q->on->port && q->context) post(q->on->port, Completion{q->on->portKey, q->context, status, info});
    if (q->on) q->on->signaled = true, signalObj(q->on);
    unref(q->thread);
    delete q;
}
void drop(Request* q) {  // from where it waits
    auto& l = q->kind == CTL_POLL ? g_polls : q->via->requests;
    l.erase(std::remove(l.begin(), l.end(), q), l.end());
}

// ---- what is so now ----

u32 look(Endpoint* e) {  // the events there are, as CTL_POLL names them
    if (e->fd < 0) return 0;
    pollfd p = {e->fd, POLLIN | POLLOUT | POLLPRI | POLLRDHUP, 0};
    if (poll(&p, 1, 0) < 0) return 0;
    u32 r = 0;
    if (e->listening) return (p.revents & POLLIN) || !e->accepted.empty() ? ON_ACCEPT : 0;
    if (e->connecting) {
        if (!(p.revents & (POLLOUT | POLLERR | POLLHUP))) return 0;
        int error = 0;
        socklen_t n = sizeof error;
        getsockopt(e->fd, SOL_SOCKET, SO_ERROR, &error, &n);
        e->connecting = false;
        if (error) {
            e->results[8] = e->results[6] = failure(error);
            return ON_CONNECT_FAIL;
        }
        e->connected = true;
        r |= ON_CONNECT;
    }
    bool stream = e->kind == SOCK_STREAM;
    if (stream && !e->connected) return r;
    if (p.revents & POLLIN) {
        char c;
        ssize_t n = stream ? recv(e->fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) : 1;
        r |= n > 0 ? ON_READ : n == 0 ? ON_CLOSE : errno == EAGAIN ? 0 : ON_RESET;
    }
    if (p.revents & POLLPRI) r |= ON_URGENT;
    if ((p.revents & POLLOUT) && !(p.revents & (POLLERR | POLLHUP))) r |= ON_WRITE | (stream ? ON_CONNECT : 0);
    if (stream && (p.revents & POLLERR)) r |= ON_RESET;
    return r;
}

// Tries to do it without waiting. False: not yet.
bool attempt(Request* q, u32* status, u32* info) {
    Endpoint* e = q->via;
    *info = 0;
    switch (q->kind) {
    case CTL_RECV: case CTL_RECV_FROM: {
        sockaddr_storage from;
        msghdr m{};
        m.msg_iov = q->data.data(), m.msg_iovlen = std::min<size_t>(q->data.size(), 1024);
        if (q->address) m.msg_name = &from, m.msg_namelen = sizeof from;
        ssize_t n = recvmsg(e->fd, &m, MSG_DONTWAIT | q->flags);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return false;
        if (n < 0) { *status = failure(errno); return true; }
        *info = n;
        *status = m.msg_flags & MSG_TRUNC ? ST_TRUNCATED : ST_OK;
        if (q->address && m.msg_namelen) {
            u32* length = G<u32>(q->addressLength);
            *length = toGuest(&from, m.msg_namelen, q->address, *length);
        }
        return true;
    }
    case CTL_SEND: case CTL_SEND_TO: {
        sockaddr_storage to;
        std::vector<iovec> rest;
        size_t skip = q->done, all = 0;
        for (iovec v : q->data) {
            all += v.iov_len;
            size_t k = std::min(skip, v.iov_len);
            skip -= k;
            if (v.iov_len > k) rest.push_back({static_cast<char*>(v.iov_base) + k, v.iov_len - k});
        }
        msghdr m{};
        m.msg_iov = rest.data(), m.msg_iovlen = std::min<size_t>(rest.size(), 1024);
        if (q->address) m.msg_name = &to, m.msg_namelen = fromGuest(G<void>(q->address), q->addressLength, &to);
        ssize_t n = sendmsg(e->fd, &m, MSG_DONTWAIT | MSG_NOSIGNAL | q->flags);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return false;
        if (n < 0) { *status = failure(errno); return true; }
        q->done += n;
        if (e->kind == SOCK_STREAM && q->done < all) return false;
        *info = q->done, *status = ST_OK;
        return true;
    }
    case CTL_CONNECT: case CTL_SUPER_CONNECT: {
        u32 now = look(e);
        if (now & ON_CONNECT_FAIL) { *status = e->results[8]; return true; }
        if (!e->connected) return false;
        *status = ST_OK;
        if (q->kind == CTL_SUPER_CONNECT && !q->data.empty()) {  // it takes its first bytes along
            q->kind = CTL_SEND;
            return attempt(q, status, info);
        }
        return true;
    }
    case CTL_LIST_CHANGE: return false;  // (it is not noticed when the phone has other addresses)
    case CTL_WAIT_LISTEN: {  // {number, the caller's address}
        if (e->accepted.empty()) {
            int fd = accept4(e->fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
            if (fd < 0 && (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED)) return false;
            if (fd < 0) { *status = failure(errno); return true; }
            e->accepted.push_back({fd, ++e->number});
        }
        Endpoint::Waiting w = e->accepted.back();
        sockaddr_storage s;
        socklen_t n = sizeof s;
        getpeername(w.fd, reinterpret_cast<sockaddr*>(&s), &n);
        *G<i32>(q->out) = w.number;
        *info = 4 + toGuest(&s, n, q->out + 4, q->room - 4);
        *status = ST_OK;
        return true;
    }
    case CTL_POLL: {  // {until (64 bits), how many, alone, {handle, events, status}...}: those that have something, first
        u32* o = G<u32>(q->out);
        u32 n = 0;
        for (auto& x : q->asked) {
            u32 ev = x.e ? look(x.e) & x.events : ON_LOCAL_CLOSE;
            if (!ev) continue;
            u32* to = o + 4 + n++ * 3;
            to[0] = x.handle, to[1] = ev, to[2] = ev & ON_CONNECT_FAIL ? x.e->results[8] : ST_OK;
        }
        if (!n && !(q->until && now100ns() >= q->until)) return false;
        o[2] = n;
        *info = 16 + n * 12;
        *status = n ? ST_OK : ST_TIMEOUT;
        return true;
    }
    }
    *status = ST_INVALID_DEVICE_REQUEST;
    return true;
}

void notice(Endpoint* e) {  // WSAEventSelect's events
    if (!e->event || !e->wants) return;
    u32 now = look(e), fresh = now & e->wants & ~e->told & ~e->has;
    if ((now & ON_CONNECT_FAIL) && (e->wants & ON_CONNECT_FAIL) && !(e->told & ON_CONNECT_FAIL)) fresh |= ON_CONNECT_FAIL;
    if (!fresh) return;
    e->has |= fresh, e->told |= fresh;
    e->event->set = true;
    signalObj(e->event);
}

void* poller(void*) {
    for (;;) {
        std::vector<pollfd> p;
        i64 wait = -1;
        {
            Lock l;
            p.push_back({g_wake[0], POLLIN, 0});
            for (Endpoint* e : g_ends) {
                short ev = 0;
                for (Request* q : e->requests)
                    ev |= q->kind == CTL_RECV || q->kind == CTL_RECV_FROM || q->kind == CTL_WAIT_LISTEN ? (q->flags & MSG_OOB ? POLLPRI : POLLIN) : POLLOUT;
                u32 open = e->event ? e->wants & ~e->told : 0;
                if ((open & (ON_READ | ON_CLOSE | ON_RESET | ON_ACCEPT)) && !(e->told & ON_READ)) ev |= POLLIN;  // (the end is seen after what is before it)
                if ((open & ON_WRITE) || (e->connecting && (open & (ON_CONNECT | ON_CONNECT_FAIL)))) ev |= POLLOUT;
                for (Request* q : g_polls)
                    for (auto& x : q->asked)
                        if (x.e == e) ev |= (x.events & (ON_READ | ON_CLOSE | ON_RESET | ON_ACCEPT) ? POLLIN : 0) | (x.events & (ON_WRITE | ON_CONNECT | ON_CONNECT_FAIL) ? POLLOUT : 0) | (x.events & ON_URGENT ? POLLPRI : 0);
                if (ev && e->fd >= 0 && (e->kind != SOCK_STREAM || e->listening || e->connecting || e->connected)) p.push_back({e->fd, ev, 0});
            }
            for (Request* q : g_polls)
                if (q->until) {
                    i64 left = std::max<i64>(0, static_cast<i64>(q->until - now100ns()) / 10000 + 1);
                    wait = wait < 0 ? left : std::min(wait, left);
                }
        }
        poll(p.data(), p.size(), wait < 0 ? -1 : static_cast<int>(std::min<i64>(wait, 1 << 30)));
        char c[64];
        while (read(g_wake[0], c, sizeof c) > 0) {}
        Lock l;
        for (Endpoint* e : std::vector<Endpoint*>(g_ends)) {
            for (Request* q : std::vector<Request*>(e->requests)) {
                // Of those that read (or write) the first goes first.
                bool in = q->kind == CTL_RECV || q->kind == CTL_RECV_FROM || q->kind == CTL_WAIT_LISTEN, behind = false;
                for (Request* o : e->requests) {
                    if (o == q) break;
                    behind |= in == (o->kind == CTL_RECV || o->kind == CTL_RECV_FROM || o->kind == CTL_WAIT_LISTEN);
                }
                u32 status, info;
                if (!behind && attempt(q, &status, &info)) drop(q), finish(q, status, info);
            }
            notice(e);
        }
        for (Request* q : std::vector<Request*>(g_polls)) {
            u32 status, info;
            if (attempt(q, &status, &info)) drop(q), finish(q, status, info);
        }
    }
    return nullptr;
}
bool start() {
    if (g_wake[0] >= 0) return true;
    if (pipe2(g_wake, O_CLOEXEC | O_NONBLOCK)) return false;
    pthread_t t;
    if (pthread_create(&t, nullptr, poller, nullptr)) return false;
    pthread_detach(t);
    return true;
}

Endpoint::~Endpoint() {
    g_ends.erase(std::remove(g_ends.begin(), g_ends.end(), this), g_ends.end());
    for (Request* q : std::vector<Request*>(requests)) drop(q), finish(q, ST_CANCELLED, 0);
    for (Endpoint* e : g_ends)
        for (Request* q : std::vector<Request*>(e->requests)) if (q->on == this) drop(q), finish(q, ST_CANCELLED, 0);
    for (Request* q : std::vector<Request*>(g_polls)) {
        if (q->on == this) {
            drop(q), finish(q, ST_CANCELLED, 0);
            continue;
        }
        for (auto& x : q->asked) if (x.e == this) x.e = nullptr;
    }
    for (auto& w : accepted) close(w.fd);
    if (event) unref(event);
    if (port) unref(port);
    wake();
}

// ---- the requests ----

Endpoint* dynamicEndpoint(u32 h) {
    File* f = as<File>(h, OT::File);
    return f && f->socket ? static_cast<Endpoint*>(f) : nullptr;
}

struct Asking {  // how NtDeviceIoControlFile was called
    Args& a;
    Endpoint* e;
    const u8* in() const { return G<u8>(a[6]); }
    u32 word(u32 at) const { return at + 4 <= a[7] ? *G<u32>(a[6] + at) : 0; }
};
Request* request(const Asking& c, u32 kind) {
    Request* q = new Request;
    q->kind = kind, q->on = q->via = c.e;
    q->event = c.a[1] ? as<Event>(c.a[1], OT::Event) : nullptr;
    if (q->event) ref(q->event), q->event->set = false;
    q->apc = c.a[2], q->context = c.a[3], q->status = c.a[4];
    q->thread = c.a.t;
    ref(q->thread);
    q->out = c.a[8], q->room = c.a[9];
    c.e->signaled = false;
    return q;
}
u32 done(const Asking& c, u32 status, u32 info) {  // answered at once
    Request* q = request(c, 0);
    bool told = c.e->port && q->context && !q->apc;
    if (status >= 0xC0000000 || (told && c.e->noPort)) q->context = 0, q->apc = 0;  // a refusal is only the call's result
    finish(q, status, info);
    return told && status < 0xC0000000 && !c.e->noPort ? static_cast<u32>(ST_PENDING) : status;
}
u32 perform(Request* q, bool mayWait) {
    Endpoint *e = q->via, *by = q->on;
    u32 status, info;
    bool in = q->kind == CTL_RECV || q->kind == CTL_RECV_FROM || q->kind == CTL_WAIT_LISTEN, behind = false;
    for (Request* o : e->requests) behind |= in == (o->kind == CTL_RECV || o->kind == CTL_RECV_FROM || o->kind == CTL_WAIT_LISTEN);
    // (ConnectEx is never done at once in Windows, and wininet.dll waits to be told even when it was.)
    if (!behind && q->kind != CTL_SUPER_CONNECT && attempt(q, &status, &info)) {
        bool told = by->port && q->context && !q->apc;
        if (status >= 0xC0000000 || (told && by->noPort)) q->context = 0, q->apc = 0;
        finish(q, status, info);
        return told && status < 0xC0000000 && !by->noPort ? static_cast<u32>(ST_PENDING) : status;
    }
    if (!mayWait) {
        info = q->done;
        q->context = 0, q->apc = 0;
        status = info ? ST_OK : ST_WOULD_BLOCK;
        finish(q, status, info);
        return status;
    }
    *G<IoStatus>(q->status) = IoStatus{ST_PENDING, 0};
    (q->kind == CTL_POLL ? g_polls : e->requests).push_back(q);
    wake();
    return ST_PENDING;
}
void again(Endpoint* e, u32 events) {  // the program has read, or written: the event may come once more
    e->told &= ~events;
    if (e->event) wake();
}
u32 beginConnect(Endpoint* e, const sockaddr_storage& to, socklen_t n) {
    if (!n) return ST_BAD_ADDRESS;
    if (!connect(e->fd, reinterpret_cast<const sockaddr*>(&to), n)) {
        e->connected = true;
        return ST_OK;
    }
    if (errno == EINPROGRESS || errno == EAGAIN) {
        e->connecting = true;
        return ST_PENDING;
    }
    if (g_trace || g_snaps) logf("vindu: a connection is refused by the system below: %s", strerror(errno));
    return failure(errno);
}
void vectors(Request* q, gva at, u32 count) {
    for (u32 i = 0; i < std::min(count, 1024u); i++) {
        Buffer b = G<Buffer>(at)[i];
        q->data.push_back({G<void>(b.data), b.size});
    }
}

// Options have other numbers here: {level, name} there and here.
struct Option { int level, name, l, n; };
const Option options[] = {
    {0xFFFF, 4, SOL_SOCKET, SO_REUSEADDR}, {0xFFFF, 8, SOL_SOCKET, SO_KEEPALIVE}, {0xFFFF, 0x20, SOL_SOCKET, SO_BROADCAST}, {0xFFFF, 0x100, SOL_SOCKET, SO_OOBINLINE},
    {0xFFFF, 0x1001, SOL_SOCKET, SO_SNDBUF}, {0xFFFF, 0x1002, SOL_SOCKET, SO_RCVBUF}, {0xFFFF, 0x1007, SOL_SOCKET, SO_ERROR},
    {6, 1, IPPROTO_TCP, TCP_NODELAY}, {6, 3, IPPROTO_TCP, TCP_KEEPIDLE}, {6, 4, IPPROTO_TCP, TCP_MAXSEG}, {6, 16, IPPROTO_TCP, TCP_KEEPCNT}, {6, 17, IPPROTO_TCP, TCP_KEEPINTVL},
    {0, 3, IPPROTO_IP, IP_TOS}, {0, 4, IPPROTO_IP, IP_TTL}, {0, 9, IPPROTO_IP, IP_MULTICAST_IF}, {0, 10, IPPROTO_IP, IP_MULTICAST_TTL}, {0, 11, IPPROTO_IP, IP_MULTICAST_LOOP},
    {0, 12, IPPROTO_IP, IP_ADD_MEMBERSHIP}, {0, 13, IPPROTO_IP, IP_DROP_MEMBERSHIP},
    {41, 4, IPPROTO_IPV6, IPV6_UNICAST_HOPS}, {41, 9, IPPROTO_IPV6, IPV6_MULTICAST_IF}, {41, 10, IPPROTO_IPV6, IPV6_MULTICAST_HOPS}, {41, 11, IPPROTO_IPV6, IPV6_MULTICAST_LOOP},
    {41, 12, IPPROTO_IPV6, IPV6_JOIN_GROUP}, {41, 13, IPPROTO_IPV6, IPV6_LEAVE_GROUP}, {41, 27, IPPROTO_IPV6, IPV6_V6ONLY},
};

void tell(const Asking& c) {  // -t: what is asked, in words of 32 bits
    std::string x;
    char b[12];
    for (u32 i = 0; i < std::min(c.a[7] / 4, 24u); i++) snprintf(b, sizeof b, " %x", c.word(i * 4)), x += b;
    logf("  socket %x: request %05x, %u bytes in, %u out:%s", c.a[0], c.a[5], c.a[7], c.a[9], x.c_str());
}

u32 control(const Asking& c) {
    Args& a = c.a;
    Endpoint* e = c.e;
    u32 code = a[5], inLen = a[7], outLen = a[9];
    sockaddr_storage s;
    socklen_t n = sizeof s;
    switch (code) {
    case CTL_BIND: {  // {how it is shared: 1 again, 2 any, 3 alone; the address}; gives the address
        n = inLen > 4 ? fromGuest(c.in() + 4, inLen - 4, &s) : 0;
        if (!n) return done(c, ST_BAD_ADDRESS, 0);
        int one = 1;
        if (c.word(0) == 1) setsockopt(e->fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(e->fd, reinterpret_cast<sockaddr*>(&s), n)) return done(c, failure(errno), 0);
        e->bound = true;
        n = sizeof s;
        getsockname(e->fd, reinterpret_cast<sockaddr*>(&s), &n);
        return done(c, ST_OK, toGuest(&s, n, a[8], outLen));
    }
    case CTL_CONNECT: {  // {?, ?, the socket when this handle is only a helper's, the address}
        if (e->helper) e = dynamicEndpoint(c.word(8));
        if (!e) return done(c, ST_INVALID_HANDLE, 0);
        n = inLen > 12 ? fromGuest(c.in() + 12, inLen - 12, &s) : 0;
        u32 st = beginConnect(e, s, n);
        e->told &= ~(ON_CONNECT | ON_CONNECT_FAIL | ON_WRITE);
        if (e->event) wake();
        if (st != ST_PENDING) return done(c, st, 0);
        Request* q = request(c, CTL_CONNECT);
        q->via = e;
        return perform(q, true);
    }
    case CTL_SUPER_CONNECT: {  // the same for ConnectEx, with the first bytes to send in "out"
        n = inLen >= 26 ? fromGuest(c.in() + 10, inLen - 10, &s) : 0;  // {?, one address, {its length, the address from its family on}}
        u32 st = beginConnect(e, s, n);
        if (st != ST_PENDING && st != ST_OK) return done(c, st, 0);
        Request* q = request(c, CTL_SUPER_CONNECT);
        if (outLen) q->data.push_back({G<void>(a[8]), outLen});
        return perform(q, true);
    }
    case CTL_LISTEN:  // {?, how many may wait, ?}
        if (listen(e->fd, std::max<int>(1, std::min<u32>(c.word(4), 1024)))) return done(c, failure(errno), 0);
        e->listening = true;
        return done(c, ST_OK, 0);
    case CTL_WAIT_LISTEN: return perform(request(c, CTL_WAIT_LISTEN), e->blocking);
    case CTL_ACCEPT: {  // {?, the number that CTL_WAIT_LISTEN gave, the handle that it is to be under}
        Endpoint* to = dynamicEndpoint(c.word(8));
        for (size_t i = 0; to && i < e->accepted.size(); i++) {
            if (e->accepted[i].number != static_cast<i32>(c.word(4))) continue;
            if (to->fd >= 0) close(to->fd);
            to->fd = e->accepted[i].fd;
            to->connected = true;
            e->accepted.erase(e->accepted.begin() + i);
            again(e, ON_ACCEPT);
            return done(c, ST_OK, 0);
        }
        return done(c, ST_INVALID_PARAMETER, 0);
    }
    case CTL_RECV: case CTL_RECV_FROM: {  // {buffers, their count, 2: may wait, what of it (0x40 the urgent, 0x80 to look only)}, {address, *length}
        Request* q = request(c, code);
        vectors(q, c.word(0), c.word(4));
        u32 f = c.word(12);
        q->flags = (f & 0x80 ? MSG_PEEK : 0) | (f & 0x40 && !(f & 0x20) ? MSG_OOB : 0) | (f & 0x4000 ? MSG_WAITALL : 0);
        if (code == CTL_RECV_FROM) q->address = c.word(16), q->addressLength = c.word(20);
        again(e, ON_READ);
        return perform(q, e->blocking || (c.word(8) & 2));
    }
    case CTL_SEND: case CTL_SEND_TO: {
        Request* q = request(c, code);
        vectors(q, c.word(0), c.word(4));
        if (code == CTL_SEND) q->flags = c.word(12) & 0x20 ? MSG_OOB : 0;
        else q->addressLength = c.word(0x30), q->address = c.word(0x34);
        u32 st = perform(q, e->blocking || (c.word(8) & 2));
        if (st == ST_WOULD_BLOCK) again(e, ON_WRITE);
        return st;
    }
    case CTL_POLL: {
        Request* q = request(c, CTL_POLL);
        i64 t;
        memcpy(&t, c.in(), 8);
        for (u32 i = 0, k = std::min(c.word(8), (inLen - 16) / 12); i < k; i++) {
            u32 h = c.word(16 + i * 12);
            q->asked.push_back({dynamicEndpoint(h), h, c.word(20 + i * 12)});
        }
        q->until = t == INT64_MAX ? 0 : t <= 0 ? now100ns() - t : now100ns() + std::max<i64>(0, t - static_cast<i64>(systemTime()));
        if (!q->until && t != INT64_MAX) q->until = 1;
        return perform(q, true);
    }
    case CTL_DISCONNECT: {  // {1 no more sending, 2 no more reading, 4 at once; a time}
        u32 how = c.word(0);
        if (how & 4) {
            linger x = {1, 0};
            setsockopt(e->fd, SOL_SOCKET, SO_LINGER, &x, sizeof x);
        }
        int r = how & 1 || how & 4 ? shutdown(e->fd, how & 2 || how & 4 ? SHUT_RDWR : SHUT_WR) : how & 2 ? shutdown(e->fd, SHUT_RD) : 0;
        return done(c, r && errno != ENOTCONN ? failure(errno) : ST_OK, 0);
    }
    case CTL_SUPER_DISCONNECT: shutdown(e->fd, SHUT_RDWR); return done(c, ST_OK, 0);
    case CTL_NAME: case CTL_PEER:
        if ((code == CTL_NAME ? getsockname : getpeername)(e->fd, reinterpret_cast<sockaddr*>(&s), &n)) return done(c, failure(errno), 0);
        return done(c, ST_OK, toGuest(&s, n, a[8], outLen));
    case CTL_HANDLES:  // {the transport's address, its connection}: handles for Windows' helpers of old, which are not asked for anything
        if (outLen < 8) return done(c, ST_BUFFER_TOO_SMALL, 0);
        memset(G<void>(a[8]), 0, 8);
        return done(c, ST_OK, 8);
    case CTL_SET_CONTEXT: e->own.assign(c.in(), c.in() + inLen); return done(c, ST_OK, 0);
    case CTL_GET_CONTEXT: {
        u32 k = std::min<u32>(e->own.size(), outLen);
        if (k) memcpy(G<void>(a[8]), e->own.data(), k);
        return done(c, e->own.size() > outLen ? ST_BUFFER_OVERFLOW : ST_OK, k);
    }
    case CTL_SET_INFO: {  // {what, ?, a value}
        u32 what = c.word(0), v = c.word(8);
        if (what == 2) e->blocking = !(v & 0xFF);
        else if (what == 6 || what == 7) setsockopt(e->fd, SOL_SOCKET, what == 6 ? SO_RCVBUF : SO_SNDBUF, &v, sizeof v);
        else if (what == 1) { int on = v & 0xFF; setsockopt(e->fd, SOL_SOCKET, SO_OOBINLINE, &on, sizeof on); }
        return done(c, ST_OK, 0);
    }
    case CTL_GET_INFO: {
        u32 what = c.word(0), v = 0;
        socklen_t k = sizeof v;
        if (what == 3) v = 65507;  // the longest message
        else if (what == 6 || what == 7) getsockopt(e->fd, SOL_SOCKET, what == 6 ? SO_RCVBUF : SO_SNDBUF, &v, &k), v /= 2;
        else if (what == 8) v = e->connected ? 0 : ~0u;
        else if (g_snaps) logf("vindu: a socket is asked about %u", what);
        if (outLen < 12) return done(c, ST_BUFFER_TOO_SMALL, 0);
        u32* o = G<u32>(a[8]);
        o[0] = what, o[1] = 0, o[2] = v;
        if (outLen >= 16) o[3] = 0;
        return done(c, ST_OK, std::min(outLen, 16u));
    }
    case CTL_LIST_CHANGE:  // {?, the family, its length, 120b4, 2 for one that may wait, the event to give}
        if (!(c.word(16) & 2) && !e->blocking) return done(c, ST_WOULD_BLOCK, 0);
        return perform(request(c, CTL_LIST_CHANGE), true);
    case CTL_LIST: {  // the phone's addresses of the family asked for: {how many, {length, family, what follows the family}...}
        u32 family = inLen >= 2 ? *reinterpret_cast<const u16*>(c.in()) : e->family == AF_INET6 ? 23 : 2;
        u8 b[64] = {};
        NetAddresses n = netAddresses();
        u32 size = 4;
        if (family == 2 && (n.flags & 1)) {
            b[0] = 1, b[4] = 14, b[6] = 2, size = 22;
            memcpy(b + 10, n.four, 4);
        } else if (family == 23 && (n.flags & 2)) {
            b[0] = 1, b[4] = 26, b[6] = 23, size = 34;
            memcpy(b + 14, n.six, 16);
        }
        u32 k = std::min(size, outLen);
        if (k) memcpy(G<void>(a[8]), b, k);
        return done(c, size > outLen ? ST_BUFFER_OVERFLOW : ST_OK, k);
    }
    case CTL_EVENT_SELECT: {  // {the event, which}
        Event* ev = c.word(0) ? as<Event>(c.word(0), OT::Event) : nullptr;
        if (ev) ref(ev);
        if (e->event) unref(e->event);
        e->event = ev, e->wants = c.word(4), e->has = 0, e->told = 0;
        u32 st = done(c, ST_OK, 0);
        notice(e);
        wake();
        return st;
    }
    case CTL_ENUM_EVENTS: {  // "in" is an event to reset; gives {which, a status for each}
        if (Event* ev = a[6] ? as<Event>(a[6], OT::Event) : nullptr) ev->set = false;
        if (outLen < 4 + EVENTS * 4) return done(c, ST_BUFFER_TOO_SMALL, 0);
        u32* o = G<u32>(a[8]);
        o[0] = e->has;
        for (u32 i = 0; i < EVENTS; i++) o[1 + i] = e->has >> i & 1 && i >= 6 ? e->results[i] : i == 4 && (e->has & ON_RESET) ? static_cast<u32>(ST_RESET) : 0;
        e->has = 0;
        return done(c, ST_OK, 4 + EVENTS * 4);
    }
    case CTL_TRANSPORT: {  // {1 set an option, 2 get one, others: an ioctl; level; name; ?; value; its length}
        u32 type = c.word(0), level = c.word(4), name = c.word(8), at = c.word(16), size = c.word(20);
        if (g_trace || g_snaps) logf("vindu: socket: transport request %u, level %x, name %x, %u bytes in, %u out", type, level, name, size, outLen);
        if (type != 1 && type != 2) return done(c, ST_OK, 0);
        for (const Option& o : options) {
            if (o.level != static_cast<int>(level) || o.name != static_cast<int>(name)) continue;
            if (type == 1) {
                u8 v[32] = {};
                memcpy(v, G<void>(at), std::min(size, 32u));
                u32 k = o.n == IPV6_JOIN_GROUP || o.n == IPV6_LEAVE_GROUP || size > 4 ? size : 4;
                return done(c, setsockopt(e->fd, o.l, o.n, v, k) ? failure(errno) : ST_OK, 0);
            }
            n = outLen;
            return getsockopt(e->fd, o.l, o.n, G<void>(a[8]), &n) ? done(c, failure(errno), 0) : done(c, ST_OK, n);
        }
        if (type == 2) {
            if (outLen) memset(G<void>(a[8]), 0, outLen);
            return done(c, ST_OK, outLen);
        }
        return done(c, ST_OK, 0);  // (what is not known is taken and left)
    }
    }
    logf("vindu: a socket's request %05x is not known:", code);
    tell(c);
    return done(c, ST_INVALID_DEVICE_REQUEST, 0);
}
}  // namespace

// NtCreateFile of \Device\Afd: the extended attribute "AfdOpenPacketXX" says what kind of socket it is to be. Without one it is only somebody to ask.
File* socketOpen(const wstr& name, gva attributes, u32 length, u32* status) {
    Endpoint* e = new Endpoint;
    e->device = true, e->socket = true, e->nt = name;
    *status = ST_OK;
    const u8* p = G<u8>(attributes);
    if (!attributes || length < 24 + 20 || memcmp(p + 8, "AfdOpenPacketXX", 15)) e->helper = true;
    else {
        const u32* w = reinterpret_cast<const u32*>(p + 24);  // {flags, group, family, kind, protocol, ...}
        e->family = w[2] == 23 ? AF_INET6 : w[2] == 2 ? AF_INET : -1;
        e->kind = w[3], e->protocol = w[4];
        if (e->family < 0) *status = 0xC0000204;  // a protocol that is not here
        else {
            e->fd = ::socket(e->family, e->kind | SOCK_CLOEXEC | SOCK_NONBLOCK, e->protocol);
            if (e->fd < 0) *status = failure(errno);
            else if (e->family == AF_INET6) {
                int one = 1;  // Windows' way: the sixth protocol alone, unless the program says otherwise
                setsockopt(e->fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
            }
        }
        if (g_snaps || g_trace) logf("vindu: a socket of family %u, kind %u, protocol %u: %08x", w[2], w[3], w[4], *status);
    }
    if (*status || !start()) {
        delete e;
        return nullptr;
    }
    g_ends.push_back(e);
    return e;
}
u32 socketControl(Args a, File* f) {
    Asking c = {a, static_cast<Endpoint*>(f)};
    if (g_trace) tell(c);
    return control(c);
}
u32 socketRead(Args a, File* f, bool out) {  // ReadFile and WriteFile know no difference
    Asking c = {a, static_cast<Endpoint*>(f)};
    Request* q = request(c, out ? CTL_SEND : CTL_RECV);
    q->data.push_back({G<void>(a[5]), a[6]});
    return perform(q, true);
}
u32 socketCancel(File* f, gva status) {  // of all its requests, or of the one with this status block
    Endpoint* e = static_cast<Endpoint*>(f);
    u32 n = 0;
    std::vector<Request*> all;
    for (Endpoint* x : g_ends)
        for (Request* q : x->requests) if (q->on == e) all.push_back(q);
    for (Request* q : g_polls) if (q->on == e) all.push_back(q);
    for (Request* q : all)
        if (!status || q->status == status) drop(q), finish(q, ST_CANCELLED, 0), n++;
    return n ? ST_OK : ST_NOT_FOUND;
}
void socketModes(File* f, u32 modes) { static_cast<Endpoint*>(f)->noPort = modes & 1; }
