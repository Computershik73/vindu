// What the process csrss.exe is to a Windows program, without a process: the shared page with the system's folders and
// version that KernelBase starts from, and answers to the few messages that are sent there.
#include "nt.h"

static gva g_shared;
static const u32 SHARED_SIZE = 0x10000;

static void makeShared() {
    if (g_shared) return;
    g_shared = vmReserve(0, SHARED_SIZE, PG_RW, MEM_MAPPED_, true, false);
    gva data = g_shared + 0x200, text = g_shared + 0x2000;
    G<u32>(g_shared + 0x100)[1] = data;  // the static data of server 1, BASESRV
    auto str = [&](u32 off, const char16_t* s) {  // the texts are named by how far they are from the data's beginning
        u32 n = wstr(s).size() * 2;
        *G<UStr>(data + off) = UStr{static_cast<u16>(n), static_cast<u16>(n + 2), text - data};
        memcpy(G<void>(text), s, n + 2);
        text = (text + n + 9) & ~7u;
    };
    str(0x00, u"C:\\Windows");
    str(0x08, u"C:\\Windows\\System32");
    str(0x10, u"\\BaseNamedObjects");
    u16* v = G<u16>(data + 0x18);
    v[0] = 10;
    v[2] = 15063;
    u32* b = G<u32>(data + 0x124);  // SYSTEM_BASIC_INFORMATION
    b[1] = 156250;
    b[2] = 4096;
    b[3] = 0x80000;
    b[4] = 1;
    b[5] = 0x80000;
    b[6] = b[7] = 0x10000;
    b[8] = 0x7FFEFFFF;
    b[9] = 0xF;
    G<u8>(data + 0x124)[40] = 4;
    *G<u32>(data + 0xB30) = ~0u;  // TermsrvClientTimeZoneId: nobody works here from afar, whose time zone would be the one that counts
    vmProtect(g_shared, SHARED_SIZE, PG_R, nullptr);
    Section* s = new Section;
    s->fixed = g_shared;
    s->size = SHARED_SIZE;
    ref(s);  // for as long as the process lives
    setNamed(u"\\windows\\sharedsection", s);
}
void csrInit() { makeShared(); }

SYS(NtConnectPort) {  // *port, name, qos, client's view, server's view, *max, information, *its length
    struct View { u32 length, section; u32 offset, size; gva base, remote; };
    struct Info { gva sharedBase, staticData; u32 server, spare, index, status; };
    Lock l;
    if (g_trace) logf("  port %s", narrow(G<UStr>(a[1])).c_str());
    if (lower(text(G<UStr>(a[1]))) != u"\\windows\\apiport") return ST_NAME_NOT_FOUND;
    if (a[3]) {  // the heap for what goes with a message: both sides are this process
        View* v = G<View>(a[3]);
        v->base = v->remote = vmReserve(0, v->size, PG_RW, MEM_MAPPED_, true, false);
        if (!v->base) return ST_NO_MEMORY;
    }
    if (a[5]) *G<u32>(a[5]) = 0x100;
    if (a[6]) {
        Info* i = G<Info>(a[6]);
        i->sharedBase = g_shared;
        i->staticData = g_shared + 0x100;
        i->server = 8;
        i->status = ST_OK;
    }
    *G<u32>(a[0]) = addHandle(new Simple(OT::Port));
    return ST_OK;
}

SYS(NtRequestWaitReplyPort) {  // port, message, reply
    struct Message { u16 data, total, type, zero; ClientId client; u32 id, view; gva capture; u32 api, status, spare; };
    memmove(G<void>(a[2]), G<void>(a[1]), G<Message>(a[1])->total);
    Message* m = G<Message>(a[2]);
    m->type = 2;  // LPC_REPLY
    if (g_trace) logf("  CSR message %x", m->api);
    m->status = ST_OK;
    return ST_OK;
}
