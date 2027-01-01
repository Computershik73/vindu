// The kernel's side of DirectComposition, and the compositor itself. In Windows an app's dcomp.dll writes its tree of visuals as commands
// into a buffer, win32kbase checks them and dwm.exe draws. Here the commands are read right away, into a tree of Vindu's own.
//
// The commands are win32kbase's (15063): CApplicationChannel::ProcessCommandBufferIterator.
#include <math.h>
#include <string.h>
#include <sys/mman.h>

#include <algorithm>
#include <map>
#include <set>
#include <unistd.h>

#include "compose.h"
#include "host.h"
#include "nt.h"

namespace {
enum Cmd : u32 { NESTED, CREATE, OPEN_SHARED, RELEASE, ANIMATION_TIME, CAPTURE_POINTER, SHARE, CALLBACK_ID, INTEGER, FLOAT, HANDLE_, BUFFER, REFERENCE,
                 REFERENCES, ANIMATION, DELETED_TAG, ADD_CHILD, REDIRECT_MOUSE, INPUT_SINK, REMOVE_CHILD, COMMANDS };
const char* const names[] = {"nested", "create", "open shared", "release", "animation time", "capture pointer", "share", "callback id", "integer", "float", "handle",
                             "buffer", "reference", "references", "animation", "deleted tag", "add child", "redirect mouse", "input sink", "remove child"};
const u32 sizes[] = {0x18, 0x10, 0x18, 8, 0x18, 0x20, 0x10, 0xC, 0x18, 0x10, 0x18, 0x10, 0x10, 0x10, 0x10, 0x10, 0x14, 0x48, 0x10, 0xC};

// The types of resources and their properties, as they were seen in use: win32kbase has numbers only.
enum Type : u32 { MATRIX3X2 = 0x1C, TRANSFORM = 0x1D, CONTAINER = 0x1F, SPRITE = 0x20, INSET_CLIP = 0x48, COLOR_BRUSH = 0x52, SURFACE_BRUSH = 0x54, MASK_BRUSH = 0x56, GRADIENT_BRUSH = 0x57, NINE_GRID_BRUSH = 0x58,
                  CURVE = 0x5D, SURFACE = 0x61, SHARED_SECTION = 0x64, MOVEMENT = 0x45, EXPRESSION = 0x6F, KEYFRAMES = 0x70, PROPERTIES = 0x77, TARGET = 0x84 };

// A value that expressions and animations reckon with; its type is a number that dcomp.dll has for it.
enum ValueType : u32 { BOOLEAN = 0x11, SCALAR = 0x12, VECTOR2 = 0x23, VECTOR3 = 0x34, VECTOR4 = 0x45, COLOR = 0x46, QUATERNION = 0x47, MATRIX32 = 0x68, MATRIX44 = 0x109 };
u32 lengthOf(u32 type) {
    switch (type) {
    case BOOLEAN: case SCALAR: return 1;
    case VECTOR2: return 2;
    case VECTOR3: return 3;
    case VECTOR4: case COLOR: case QUATERNION: return 4;
    case MATRIX32: return 6;
    case MATRIX44: return 16;
    }
    return 0;
}
struct Num {
    u32 type = 0;  // 0: none
    float v[16] = {};
};

struct Value {
    enum Kind { Int, Float, Handle, Buffer, Ref, Refs, Anim } kind = Int;
    u64 i = 0;
    float f = 0;
    std::vector<u8> bytes;
    std::vector<u32> refs;
};
struct Resource {
    u32 type = 0;
    std::map<u32, Value> props;
    std::vector<u32> children;  // from the back to the front
    u32 parent = 0;
    Shared* shared = nullptr;  // what it was opened from, or given to the other channel as
    std::map<u32, Num> values;  // a PROPERTIES'
    std::map<u32, Num> live;    // the properties that an expression or an animation has now
    i64 born = 0, started = 0;  // when it was made, and told to run
    u8* memory = nullptr;      // a shared section's
    u32 memorySize = 0;
};
struct Channel : ::Obj {
    gva buffer = 0;
    u32 size = 0, batch = 1, seen = 0, done = 0;  // the number of the next commit; of the last one that the frame at work has; of the last one on the screen
    std::map<u32, Resource> resources;  // as they were committed: what is drawn
    std::map<u32, Resource> made;       // as they will be with the next commit. A channel may take its time for it, and the others do not wait
    std::set<u32> changed;              // in made since the last commit
    Event* completed = nullptr;
    Thread* waiter = nullptr;               // in NtDCompositionWaitForChannel
    bool open = false, committed = false;  // open: something came since the last commit; committed: not drawn yet
    Channel() : Obj(OT::Channel) {}
    ~Channel() override { if (completed) unref(completed); }
    Resource& change(u32 id) { changed.insert(id); return made[id]; }
};
Channel* channel(u32 h) { return as<Channel>(h, OT::Channel); }

void tell(const u32* c, u32 bytes) {
    if (!g_snaps && !g_trace) return;
    std::string s;
    char b[32];
    for (u32 i = 1; i < sizes[c[0]] / 4; i++) snprintf(b, sizeof b, " %x", c[i]), s += b;
    if (bytes > sizes[c[0]]) {
        s += " |";
        for (u32 i = sizes[c[0]] / 4; i < bytes / 4 && i < 60; i++) {
            float f;
            memcpy(&f, c + i, 4);
            f == 0 || (f > -1e5f && f < 1e5f && (f > 1e-5f || f < -1e-5f)) ? snprintf(b, sizeof b, " %g", f) : snprintf(b, sizeof b, " %x", c[i]);
            s += b;
        }
    }
    logf("dcomp: %s%s", names[c[0]], s.c_str());
}

// A PROPERTIES' buffers: 0 makes one property (number, 0, place, type), 1 sets one (number, 1, place, type, value), 2 sets many (type, 1, number, value).
void setValues(Resource* r, u32 id, const u32* w, u32 n) {
    if (id < 2 && n >= 4) {
        Num& v = r->values[w[0]];
        if (v.type != w[3]) v = Num(), v.type = w[3];
        if (id == 1) memcpy(v.v, w + 4, std::min(n - 4, lengthOf(w[3])) * 4);
        return;
    }
    while (id == 2 && n >= 3) {
        u32 k = lengthOf(w[0]);
        if (!k || n < 3 + k) return;
        Num& v = r->values[w[2]];
        v.type = w[0];
        memcpy(v.v, w + 3, k * 4);
        w += 3 + k, n -= 3 + k;
    }
}
void moveShared(Resource* r) {  // what the finger did to it, for the channel that has the pictures
    if (r->type != MOVEMENT || !r->shared) return;
    for (int i = 0; i < 2; i++) {
        auto it = r->props.find(i * 2);  // 0: the offset, 2: the scale
        if (it != r->props.end() && it->second.bytes.size() >= 12) memcpy(r->shared->move + i * 3, it->second.bytes.data(), 12);
    }
}

u32 process(Channel* ch, const u8* p, u32 left, bool nested, u32* count) {
    while (left >= 4) {
        const u32* c = reinterpret_cast<const u32*>(p);
        if (c[0] >= COMMANDS || left < sizes[c[0]]) return ST_INVALID_PARAMETER;
        u32 n = sizes[c[0]];
        if (c[0] == BUFFER) n += (c[3] + 3) & ~3u;
        if (c[0] == REFERENCES) n += c[3] * 4;
        if (left < n) return ST_INVALID_PARAMETER;
        ++*count;
        if (c[0] == NESTED) {
            if (nested || !c[4]) return ST_INVALID_PARAMETER;
            u32 st = process(ch, G<u8>(c[2]), c[4], true, count);
            if (st) return st;
            p += n, left -= n;
            continue;
        }
        tell(c, n);
        switch (c[0]) {
        case CREATE: {
            Resource& r = ch->change(c[1]);
            r = Resource();
            r.type = c[2];
            r.born = now100ns();
            break;
        }
        case SHARE: {  // resource, *handle, access
            Resource& r = ch->change(c[1]);
            if (!r.shared) r.shared = new Shared(Shared::Movement);
            moveShared(&r);
            ref(r.shared);
            const_cast<u32*>(c)[2] = addHandle(r.shared);
            break;
        }
        case OPEN_SHARED: {
            Resource& r = ch->change(c[1]);
            r.type = c[4];
            if (Shared* s = as<Shared>(c[2], OT::Surface)) r.shared = s, ref(s);
            else logf("vindu: composition: no shared object %x for resource %u of type %x", c[2], c[1], c[4]);
            break;
        }
        case RELEASE: ch->change(c[1]), ch->made.erase(c[1]); break;
        case ANIMATION_TIME: const_cast<u32*>(c)[4] = c[2], const_cast<u32*>(c)[5] = c[3]; break;
        case INTEGER: case HANDLE_: {
            Value& v = ch->change(c[1]).props[c[2]];
            v = Value();
            v.kind = c[0] == INTEGER ? Value::Int : Value::Handle;
            memcpy(&v.i, c + 4, 8);
            if (c[2] == 1 && v.i == 1) ch->change(c[1]).started = now100ns();
            break;
        }
        case FLOAT: {
            Value& v = ch->change(c[1]).props[c[2]];
            v = Value();
            v.kind = Value::Float;
            memcpy(&v.f, c + 3, 4);
            break;
        }
        case BUFFER: {
            Value& v = ch->change(c[1]).props[c[2]];
            v = Value();
            v.kind = Value::Buffer;
            v.bytes.assign(p + 0x10, p + 0x10 + c[3]);
            Resource& r = ch->change(c[1]);
            if (r.type == PROPERTIES) setValues(&r, c[2], c + 4, c[3] / 4);
            break;
        }
        case REFERENCE: case ANIMATION: {
            Value& v = ch->change(c[1]).props[c[2]];
            v = Value();
            v.kind = c[0] == REFERENCE ? Value::Ref : Value::Anim;
            v.i = c[3];
            break;
        }
        case REFERENCES: {
            Value& v = ch->change(c[1]).props[c[2]];
            v = Value();
            v.kind = Value::Refs;
            v.refs.assign(c + 4, c + 4 + c[3]);
            break;
        }
        case ADD_CHILD: {  // parent, child, whether above, next to whom
            auto& k = ch->change(c[1]).children;
            auto at = std::find(k.begin(), k.end(), c[4]);
            if (at == k.end()) at = c[3] ? k.begin() : k.end();  // above nobody is under them all, and the other way round
            else if (c[3]) ++at;
            k.insert(at, c[2]);
            ch->change(c[2]).parent = c[1];
            break;
        }
        case REMOVE_CHILD: {
            auto& k = ch->change(c[1]).children;
            if (c[2]) k.erase(std::remove(k.begin(), k.end(), c[2]), k.end());
            else k.clear();
            break;
        }
        }
        p += n, left -= n;
    }
    return left ? ST_INVALID_PARAMETER : ST_OK;
}
void commit(Channel* ch) {  // from now on it is to be seen
    for (u32 id : ch->changed) {
        auto it = ch->made.find(id);
        if (it == ch->made.end()) ch->resources.erase(id);
        else moveShared(&(ch->resources[id] = it->second));
    }
    ch->changed.clear();
}

// ---- a frame of what was committed ----

std::vector<Channel*> g_channels;
pthread_cond_t g_news = PTHREAD_COND_INITIALIZER;
bool g_dirty, g_beat, g_running;  // something is to be drawn; a commit without anything new is to be answered at the next frame
u64 g_mark;  // the graphics' work that the last commit's contents are made by

const Value* prop(const Resource& r, u32 id) {
    auto it = r.props.find(id);
    return it == r.props.end() ? nullptr : &it->second;
}
float number(const Resource& r, u32 id, float otherwise = 0) {
    auto it = r.live.find(id);
    if (it != r.live.end()) return it->second.v[0];
    const Value* v = prop(r, id);
    return !v ? otherwise : v->kind == Value::Float ? v->f : v->kind == Value::Int ? static_cast<float>(v->i) : otherwise;
}
const Resource* target(const Channel& c, const Resource& r, u32 id) {
    const Value* v = prop(r, id);
    if (!v || v->kind != Value::Ref) return nullptr;
    auto it = c.resources.find(static_cast<u32>(v->i));
    return it == c.resources.end() ? nullptr : &it->second;
}
const float* floats(const Resource& r, u32 id, u32 n) {
    auto it = r.live.find(id);
    if (it != r.live.end() && lengthOf(it->second.type) >= n) return it->second.v;
    const Value* v = prop(r, id);
    return v && v->kind == Value::Buffer && v->bytes.size() >= n * 4 ? reinterpret_cast<const float*>(v->bytes.data()) : nullptr;
}
Mat matrix(const Resource* r) {  // a transform: 3x2 or 4x4
    if (r && r->type == MATRIX3X2)
        if (const float* m = floats(*r, 6, 6)) return {m[0], m[1], m[2], m[3], m[4], m[5]};
    return {};
}
struct Mat4 {
    float m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    Mat4 then(const Mat4& n) const {
        Mat4 o;
        for (int i = 0; i < 4; i++)
            for (int k = 0; k < 4; k++) o.m[i][k] = m[i][0] * n.m[0][k] + m[i][1] * n.m[1][k] + m[i][2] * n.m[2][k] + m[i][3] * n.m[3][k];
        return o;
    }
};
Mat4 moved(float x, float y, float z) {
    Mat4 o;
    o.m[3][0] = x, o.m[3][1] = y, o.m[3][2] = z;
    return o;
}
Mat4 turned(float x, float y, float z, float w) {  // a quaternion
    Mat4 o;
    float n = x * x + y * y + z * z + w * w, s = n > 0 ? 2 / n : 0;
    float r[3][3] = {{1 - s * (y * y + z * z), s * (x * y + w * z), s * (x * z - w * y)}, {s * (x * y - w * z), 1 - s * (x * x + z * z), s * (y * z + w * x)},
                     {s * (x * z + w * y), s * (y * z - w * x), 1 - s * (x * x + y * y)}};
    for (int i = 0; i < 3; i++) memcpy(o.m[i], r[i], 12);
    return o;
}
// ---- what moves by itself: expressions, keyframes, curves ----

struct Reckoner {
    Channel& c;
    i64 now;
    bool moving = false;  // something will be different in the next frame
    std::map<std::pair<u32, u32>, u32> bound;  // (resource, property): the animation that it has its value from
    int depth = 0;

    Reckoner(Channel& ch, i64 t) : c(ch), now(t) {
        for (auto& it : c.resources) {
            Resource& r = it.second;
            r.live.clear();
            if (r.type != EXPRESSION && r.type != KEYFRAMES) continue;
            const Value *to = prop(r, 2), *id = prop(r, 3), *runs = prop(r, 1);
            if (!to || !to->i || !id || !runs || runs->i != 1) continue;
            u32& b = bound[{static_cast<u32>(to->i), static_cast<u32>(id->i)}];
            if (!b || c.resources[b].started <= r.started) b = it.first;
        }
        for (auto& b : bound) value(b.first.first, b.first.second);
    }
    const u8* section(const Resource& r, u32 ref, u32 at, u32 bytes, u32* size) {
        const Resource* m = target(c, r, ref);
        const Value *o = prop(r, at), *n = prop(r, bytes);
        if (!m || !m->memory || !o || !n || o->i > m->memorySize || n->i > m->memorySize - o->i) return nullptr;
        *size = static_cast<u32>(n->i);
        return m->memory + o->i;
    }
    Num still(const Resource& r, u32 id) {  // without what is bound to it
        Num v;
        if (r.type == PROPERTIES) {
            auto it = r.values.find(id);
            return it == r.values.end() ? v : it->second;
        }
        if (r.type == MOVEMENT) {
            if (!r.shared) return v;
            const float* m = r.shared->move;
            v.type = MATRIX44;
            v.v[0] = m[3], v.v[5] = m[4], v.v[10] = m[5], v.v[12] = m[0], v.v[13] = m[1], v.v[14] = m[2], v.v[15] = 1;
            return v;
        }
        if (id == 0x19 && (r.type == CONTAINER || r.type == SPRITE)) {
            v.type = VECTOR3;
            for (u32 i = 0; i < 3; i++) v.v[i] = number(r, i);
            return v;
        }
        const Value* p = prop(r, id);
        if (!p) return v;
        if (p->kind != Value::Buffer) { v.type = SCALAR, v.v[0] = number(r, id); return v; }
        for (u32 t : {MATRIX44, MATRIX32, VECTOR4, VECTOR3, VECTOR2})
            if (p->bytes.size() == lengthOf(t) * 4) v.type = t, memcpy(v.v, p->bytes.data(), p->bytes.size());
        return v;
    }
    Num value(u32 id, u32 property) {
        auto it = c.resources.find(id);
        if (it == c.resources.end()) return {};
        Resource& r = it->second;
        auto have = r.live.find(property);
        if (have != r.live.end()) return have->second;
        auto b = bound.find({id, property});
        if (b == bound.end() || depth > 40) return still(r, property);
        depth++;
        const Resource& by = c.resources[b->second];
        Num v = by.type == EXPRESSION ? expression(by) : keyframes(by, still(r, property));
        depth--;
        if (!v.type) return still(r, property);
        return r.live[property] = v;
    }

    static Num matrix44(const Num& a) {
        Num o;
        o.type = MATRIX44;
        o.v[0] = a.v[0], o.v[1] = a.v[1], o.v[4] = a.v[2], o.v[5] = a.v[3], o.v[10] = 1, o.v[12] = a.v[4], o.v[13] = a.v[5], o.v[15] = 1;
        return o;
    }
    static Num both(u32 op, const Num& a, const Num& b) {  // + - * /
        Num o;
        if (op == 0xF && a.type == MATRIX32 && b.type == MATRIX32) {
            const float *x = a.v, *y = b.v;
            Mat m = Mat{x[0], x[1], x[2], x[3], x[4], x[5]}.then({y[0], y[1], y[2], y[3], y[4], y[5]});
            o.type = MATRIX32;
            o.v[0] = m.a, o.v[1] = m.b, o.v[2] = m.c, o.v[3] = m.d, o.v[4] = m.x, o.v[5] = m.y;
            return o;
        }
        if (op == 0xF && a.type == MATRIX44 && b.type == MATRIX44) {
            Mat4 x, y;
            memcpy(x.m, a.v, 64), memcpy(y.m, b.v, 64);
            x = x.then(y);
            o.type = MATRIX44;
            memcpy(o.v, x.m, 64);
            return o;
        }
        bool one = lengthOf(a.type) == 1, other = lengthOf(b.type) == 1;
        o.type = one ? b.type : a.type;
        for (u32 i = 0; i < lengthOf(o.type); i++) {
            float x = a.v[one ? 0 : i], y = b.v[other ? 0 : i];
            o.v[i] = op == 0xD ? x + y : op == 0xE ? x - y : op == 0xF ? x * y : y ? x / y : 0;
        }
        return o;
    }
    // An expression is a small program for a stack: 9 and 0x13 of the resource are its code and where the values that it asks for are
    // (property, type, ?, place, ?, which of the resources in 0x12).
    Num expression(const Resource& r) {
        u32 bytes = 0;
        const u32* w = reinterpret_cast<const u32*>(section(r, 9, 0xA, 0xB, &bytes));
        const Value *from = prop(r, 0x12), *asks = prop(r, 0x13);
        if (!w) return {};
        std::vector<Num> stack;
        auto pop = [&] { Num v; if (!stack.empty()) v = stack.back(), stack.pop_back(); return v; };
        for (u32 i = 0, n = bytes / 4; i < n;) {
            u32 op = w[i++];
            Num o;
            static const u32 constants[] = {BOOLEAN, SCALAR, VECTOR2, VECTOR3, VECTOR4, COLOR, QUATERNION, MATRIX32, MATRIX44};
            if (op < 9) {
                u32 k = lengthOf(o.type = constants[op]);
                if (i + k > n) return {};
                memcpy(o.v, w + i, k * 4);
                i += k;
            } else if (op == 9) {
                if (i >= n || !asks || asks->bytes.size() < (w[i] + 1) * 24 || !from) return {};
                const u32* a = reinterpret_cast<const u32*>(asks->bytes.data()) + w[i++] * 6;
                if (a[5] >= from->refs.size()) return {};
                o = value(from->refs[a[5]], a[0]);
                if (!o.type) return {};
            } else if (op == 0xC) {
                o = pop();
                for (float& x : o.v) x = -x;
            } else if (op >= 0xD && op <= 0x10) {
                Num b = pop(), a = pop();
                if (!a.type || !b.type) return {};
                o = both(op, a, b);
            } else if (op == 0x23 || op == 0x25) {
                o = pop();
                o.v[0] = op == 0x23 ? sinf(o.v[0]) : cosf(o.v[0]);
            } else if (op == 0x44) {  // a 3x2 of six numbers
                o.type = MATRIX32;
                for (u32 k = 6; k--;) o.v[k] = pop().v[0];
            } else if (op == 0x3E || op == 0x3F) {  // a vector of numbers
                u32 k = op - 0x3E + 2;
                o.type = k == 2 ? VECTOR2 : VECTOR3;
                while (k--) o.v[k] = pop().v[0];
            } else if (op == 0x45) {
                o = matrix44(pop());
            } else if (op == 0x47 || op == 0x49) {  // a matrix that scales, one that moves
                Num a = pop();
                o.type = MATRIX32;
                o.v[0] = op == 0x47 ? a.v[0] : 1, o.v[3] = op == 0x47 ? a.v[1] : 1;
                if (op == 0x49) o.v[4] = a.v[0], o.v[5] = a.v[1];
            } else if (op == 0x4C) {  // a turn: about an axis, by so much
                float a = pop().v[0];
                Num b = pop();
                float n = sqrtf(b.v[0] * b.v[0] + b.v[1] * b.v[1] + b.v[2] * b.v[2]), k = n > 0 ? sinf(a / 2) / n : 0;
                Mat4 m = turned(b.v[0] * k, b.v[1] * k, b.v[2] * k, cosf(a / 2));
                o.type = MATRIX44;
                memcpy(o.v, m.m, 64);
            } else if (op == 0x4B) {
                Num a = pop();
                o.type = MATRIX44;
                o.v[0] = o.v[5] = o.v[10] = o.v[15] = 1, o.v[12] = a.v[0], o.v[13] = a.v[1], o.v[14] = a.v[2];
            } else if (op == 0x4E && i + 2 <= n && (w[i + 1] & 0xFF) >= 1 && (w[i + 1] & 0xFF) <= 4 && i + 2 + (w[i + 1] & 0xFF) <= n) {
                Num a = pop();                // some parts of a value: how many and which, each in the first byte of its word, with anything in the others
                u32 k = w[i + 1] & 0xFF;
                static const u32 types[] = {SCALAR, VECTOR2, VECTOR3, VECTOR4};
                o.type = types[k - 1];
                for (u32 j = 0; j < k; j++) o.v[j] = a.v[w[i + 2 + j] & 15];
                i += 2 + k;
            } else {
                static std::map<u32, bool> told;
                if (!told[op]) {
                    std::string s;
                    char b[12];
                    for (u32 j = 0; j < n; j++) snprintf(b, sizeof b, " %x", w[j]), s += b;
                    logf("vindu: composition: an expression has %x, which is not known:%s", op, s.c_str());
                }
                told[op] = true;
                return {};
            }
            stack.push_back(o);
        }
        return pop();
    }
    // A curve: records of 0x20 bytes. 1: a polynomial from a time on (in seconds since then; the third power's part first), 3: from a time
    // on the last so long again, others: what it was at that time, from then on.
    float curve(const Resource& r) {
        u32 bytes = 0;
        const u8* p = section(r, 0, 1, 2, &bytes);
        i64 t = now - r.born;
        float last = 0;
        struct Record { u32 kind, junk; i64 at; union { float k[4]; i64 length; }; };
        const Record* w = reinterpret_cast<const Record*>(p);
        u32 n = p ? bytes / sizeof(Record) : 0;
        for (u32 i = 0; i < n; i++)
            if (w[i].kind == 3 && t >= w[i].at && w[i].length > 0) t = w[i].at - w[i].length + (t - w[i].at) % w[i].length, moving = true;
        const Record* in = nullptr;
        for (u32 i = 0; i < n; i++) {
            if (w[i].kind == 3) break;
            if (w[i].at > t) { moving = true; break; }
            if (w[i].kind == 1) in = &w[i];
            else if (in) {
                float s = (w[i].at - in->at) / 1e7f;
                last = ((in->k[0] * s + in->k[1]) * s + in->k[2]) * s + in->k[3], in = nullptr;
            }
        }
        if (in) {
            float s = (t - in->at) / 1e7f;
            last = ((in->k[0] * s + in->k[1]) * s + in->k[2]) * s + in->k[3];
        }
        if (n && w[n - 1].kind == 3) moving = true;
        return last;
    }
    static float eased(const u32* k, float x) {
        float f[4];
        memcpy(f, k + 1, 16);
        u32 kind = k[0] & 0xFFFF, mode = k[0] >> 16;  // mode: 0 in, 1 out, 2 both
        if (kind == 0) return x;
        if (kind == 2) return x < 1 ? 0 : 1;
        if (kind == 1) {  // a cubic Bezier's (f0, f1) and (f2, f3)
            float a = 0, b = 1, t = x;
            for (int i = 0; i < 20; i++) {
                t = (a + b) / 2;
                float q = 3 * (1 - t) * (1 - t) * t * f[0] + 3 * (1 - t) * t * t * f[2] + t * t * t;
                (q < x ? a : b) = t;
            }
            return 3 * (1 - t) * (1 - t) * t * f[1] + 3 * (1 - t) * t * t * f[3] + t * t * t;
        }
        float power = kind == 5 && f[1] > 0 ? f[1] : 2;  // (the others are not known apart yet: a square)
        auto in = [&](float y) { return powf(y, power); };
        return mode == 0 ? in(x) : mode == 1 ? 1 - in(1 - x) : x < 0.5f ? in(2 * x) / 2 : 1 - in(2 - 2 * x) / 2;
    }
    // Keyframes: 0x30 bytes each: the time in seconds, how it is come to (5 words), the value's type, 0, the value.
    Num keyframes(const Resource& r, const Num& before) {
        u32 bytes = 0;
        const u32* w = reinterpret_cast<const u32*>(section(r, 0xA, 0xB, 0xC, &bytes));
        u32 n = bytes / 0x30;
        if (!w || !n) return {};
        auto time = [&](u32 i) { float f; memcpy(&f, w + i * 12, 4); return f; };
        float all = time(n - 1), t;
        const Resource* by = target(c, r, 0x17);
        if (by && by->type == CURVE) t = curve(*by) * all;
        else {
            t = (now - r.started) / 1e7f - number(r, 0xE);
            if (t < 0) { moving = true; return before; }
            float times = number(r, 0x10) == 1 ? 1e9f : std::max(number(r, 0x12, 1), 1.f);
            if (t < all * times) moving = true;
            if (t >= all * times || all <= 0) t = all;
            else t = fmodf(t, all);
        }
        Num o = before;
        o.type = static_cast<u32>(number(r, 0, SCALAR));
        u32 k = lengthOf(o.type), i = 0;
        if (!k) return {};
        auto at = [&](u32 j) {
            Num v = before;
            if (w[j * 12 + 6] != 8) memcpy(v.v, w + j * 12 + 8, std::min(k, 4u) * 4);  // (8: an expression, most often "what it was")
            return v;
        };
        while (i + 1 < n && time(i + 1) <= t) i++;
        Num a = at(i);
        if (i + 1 < n && time(i + 1) > time(i)) {
            Num b = at(i + 1);
            float x = eased(w + (i + 1) * 12 + 1, std::max(0.f, (t - time(i)) / (time(i + 1) - time(i))));
            for (u32 j = 0; j < k; j++) a.v[j] += (b.v[j] - a.v[j]) * x;
        }
        memcpy(o.v, a.v, sizeof o.v);
        return o;
    }
};

// All that a visual's Offset does not say (Windows.UI.Composition.Visual): 0..2 CenterPoint, 3 and 4 AnchorPoint, 5..8 Orientation, 9..b
// RotationAxis, c RotationAngle, e..10 Scale, 11 TransformMatrix. What leaves the plane is seen from straight above.
Mat transform(const Resource* r, float w, float h) {
    if (!r || r->type != TRANSFORM) return matrix(r);
    float cx = number(*r, 0), cy = number(*r, 1), cz = number(*r, 2);
    Mat4 t = moved(-number(*r, 3) * w - cx, -number(*r, 4) * h - cy, -cz), k;
    k.m[0][0] = number(*r, 0xE, 1), k.m[1][1] = number(*r, 0xF, 1), k.m[2][2] = number(*r, 0x10, 1);
    t = t.then(k);
    if (float a = number(*r, 0xC)) {
        float x = number(*r, 9), y = number(*r, 0xA), z = number(*r, 0xB, 1), n = sqrtf(x * x + y * y + z * z), s = n > 0 ? sinf(a / 2) / n : 0;
        t = t.then(turned(x * s, y * s, z * s, cosf(a / 2)));
    }
    if (prop(*r, 5) || prop(*r, 6) || prop(*r, 7)) t = t.then(turned(number(*r, 5), number(*r, 6), number(*r, 7), number(*r, 8, 1)));
    t = t.then(moved(cx, cy, cz));
    if (const float* m = floats(*r, 0x11, 16)) {
        memcpy(k.m, m, 64);
        t = t.then(k);
    }
    float d = t.m[3][3] ? t.m[3][3] : 1;
    return {t.m[0][0] / d, t.m[0][1] / d, t.m[1][0] / d, t.m[1][1] / d, t.m[3][0] / d, t.m[3][1] / d};
}
// What of a surface a brush shows, on a sprite of this size.
bool surfacePaint(const Channel& c, const Resource& brush, float w, float h, const Mat& toLocal, Paint* p) {
    const Resource* s = target(c, brush, 0);
    const Value* v = s ? prop(*s, 0) : nullptr;
    Shared* shared = v ? as<Shared>(static_cast<u32>(v->i), OT::Surface) : nullptr;
    if (s && s->shared) shared = s->shared;
    if (!shared || !shared->id || !textureBits(shared->id, &p->bits)) return false;
    p->area = {0, 0, static_cast<float>(p->bits.width), static_cast<float>(p->bits.height)};
    v = prop(brush, 1);
    if (v && v->bytes.size() >= 16) {
        const i32* r = reinterpret_cast<const i32*>(v->bytes.data());
        if (r[2] > r[0] && r[3] > r[1]) p->area = {static_cast<float>(r[0]), static_cast<float>(r[1]), static_cast<float>(r[2]), static_cast<float>(r[3])};
    }
    float sw = p->area.right - p->area.left, sh = p->area.bottom - p->area.top, kx = 1, ky = 1;
    if (!(sw > 0 && sh > 0)) return false;
    switch (static_cast<int>(number(brush, 4))) {  // CompositionStretch
    case 1: kx = w / sw, ky = h / sh; break;
    case 2: kx = ky = std::min(w / sw, h / sh); break;
    case 3: kx = ky = std::max(w / sw, h / sh); break;
    }
    Mat put = {kx, 0, 0, ky, (w - sw * kx) * number(brush, 2) - p->area.left * kx, (h - sh * ky) * number(brush, 3) - p->area.top * ky};
    Mat back;
    if (!put.then(matrix(target(c, brush, 6))).inverse(&back)) return false;
    p->from = toLocal.then(back);
    return true;
}
// The colors of a gradient are a row of a texture. 8 and 9: where it begins and ends; 7: the row's place, how it goes on (Paint's spread) and
// whether the ends are parts of the sprite's size.
bool gradientPaint(const Channel& c, const Resource& brush, float w, float h, const Mat& toLocal, Paint* p) {
    const Resource* s = target(c, brush, 0);
    const Value *v = s ? prop(*s, 0) : nullptr, *row = prop(brush, 7);
    Shared* shared = s && s->shared ? s->shared : v ? as<Shared>(static_cast<u32>(v->i), OT::Surface) : nullptr;
    if (!row || row->bytes.size() < 24 || !shared || !shared->id || !textureBits(shared->id, &p->bits)) return false;
    const i32* r = reinterpret_cast<const i32*>(row->bytes.data());
    static const float zero[2] = {0, 0}, right[2] = {1, 0};
    const float *from = floats(brush, 8, 2), *to = floats(brush, 9, 2);
    if (!from) from = zero;
    if (!to) to = right;
    float dx = to[0] - from[0], dy = to[1] - from[1], n = dx * dx + dy * dy, wide = static_cast<float>(r[2] - r[0]);
    if (wide <= 0 || r[3] <= r[1]) return false;
    p->area = {static_cast<float>(r[0]), static_cast<float>(r[1]), static_cast<float>(r[2]), static_cast<float>(r[3])};
    p->smooth = false;
    p->spread = r[4];
    Mat ends = r[5] ? Mat{1 / w, 0, 0, 1 / h, 0, 0} : Mat{}, along = {0, 0, 0, 0, r[2] - 0.5f, r[1] + 0.5f}, back;
    if (n > 0) along.a = wide * dx / n, along.c = wide * dy / n, along.x = r[0] - wide * (from[0] * dx + from[1] * dy) / n;
    if (!matrix(target(c, brush, 6)).inverse(&back)) return false;
    p->from = toLocal.then(back).then(ends).then(along);
    return true;
}
bool brushPaint(const Channel& c, const Resource& brush, float w, float h, const Mat& toLocal, Item* i, Paint* p) {
    switch (brush.type) {
    case COLOR_BRUSH:
        if (const float* f = floats(brush, 0, 4)) {
            memcpy(i->color, f, 16);
            i->colored = true;
            return true;
        }
        return false;
    case SURFACE_BRUSH: return surfacePaint(c, brush, w, h, toLocal, p);
    case GRADIENT_BRUSH: return gradientPaint(c, brush, w, h, toLocal, p);
    case MASK_BRUSH: {
        const Resource *source = target(c, brush, 0), *mask = target(c, brush, 1);
        return source && mask && source->type != MASK_BRUSH && brushPaint(c, *source, w, h, toLocal, i, &i->picture) && surfacePaint(c, *mask, w, h, toLocal, &i->mask);
    }
    }
    return false;
}
// A frame: another brush cut into nine by its insets, of which the corners keep their size. Its properties are in the order of their names:
// 0 BottomInset, 1 BottomInsetScale, 2 IsCenterHollow, 3 and 4 Left, 5 and 6 Right, 7 Source, 8 and 9 Top.
void nineGrid(const Channel& c, const Resource& brush, float w, float h, const Mat& toLocal, float opacity, const std::vector<Clip>& clips, std::vector<Item>* out) {
    const Resource* source = target(c, brush, 7);
    if (!source || source->type == NINE_GRID_BRUSH) return;
    float bottom = number(brush, 0), left = number(brush, 3), right = number(brush, 5), top = number(brush, 8);
    float x[4] = {0, left * number(brush, 4, 1), w - right * number(brush, 6, 1), w}, y[4] = {0, top * number(brush, 9, 1), h - bottom * number(brush, 1, 1), h};
    if (x[2] < x[1]) x[1] = x[2] = (x[1] + x[2]) / 2;
    if (y[2] < y[1]) y[1] = y[2] = (y[1] + y[2]) / 2;
    Item whole;
    whole.opacity = opacity;
    if (!brushPaint(c, *source, w, h, toLocal, &whole, &whole.picture) || whole.mask.bits.data) return;
    Area a = whole.picture.area;
    float u[4] = {a.left, a.left + left, a.right - right, a.right}, v[4] = {a.top, a.top + top, a.bottom - bottom, a.bottom};
    for (int i = 0; i < 9; i++) {
        int p = i % 3, q = i / 3;
        if ((i == 4 && number(brush, 2)) || x[p + 1] <= x[p] || y[q + 1] <= y[q]) continue;
        Item one = whole;
        if (one.picture.bits.data) {
            if (u[p + 1] <= u[p] || v[q + 1] <= v[q]) continue;
            float kx = (u[p + 1] - u[p]) / (x[p + 1] - x[p]), ky = (v[q + 1] - v[q]) / (y[q + 1] - y[q]);
            one.picture.from = toLocal.then({kx, 0, 0, ky, u[p] - x[p] * kx, v[q] - y[q] * ky});
            one.picture.area = {u[p], v[q], u[p + 1], v[q + 1]};
        }
        one.clips = clips;
        one.clips.push_back({toLocal, {x[p], y[q], x[p + 1], y[q + 1]}});
        out->push_back(std::move(one));
    }
}
void visit(const Channel& c, u32 id, const Mat& above, float opacity, const std::vector<Clip>& clips, std::vector<Item>* out, int depth) {
    auto it = c.resources.find(id);
    if (it == c.resources.end() || depth > 200) return;
    const Resource& r = it->second;
    opacity *= number(r, 0x17, 1);
    if (opacity < 1 / 512.f) return;
    float w = number(r, 0x15), h = number(r, 0x16);
    Mat own = transform(target(c, r, 3), w, h);
    Mat scale = {number(r, 0x20, 1), 0, 0, number(r, 0x21, 1), 0, 0};
    own = scale.then(own);
    if (const float* at = r.live.count(0x19) ? floats(r, 0x19, 3) : nullptr) own.x += at[0], own.y += at[1];
    else own.x += number(r, 0), own.y += number(r, 1);
    Mat to = own.then(above), from;
    if (!to.inverse(&from)) return;
    std::vector<Clip> mine = clips;
    if (const Resource* k = target(c, r, 6)) {
        if (k->type == INSET_CLIP) mine.push_back({from, {number(*k, 1), number(*k, 2), w - number(*k, 3), h - number(*k, 4)}});
    }
    const Resource* brush = r.type == SPRITE ? target(c, r, 0x29) : nullptr;
    if (brush && brush->type == NINE_GRID_BRUSH && w > 0 && h > 0) {
        nineGrid(c, *brush, w, h, from, opacity, mine, out);
    } else if (brush && w > 0 && h > 0) {
        Item i;
        i.opacity = opacity;
        if (brushPaint(c, *brush, w, h, from, &i, &i.picture)) {
            i.clips = mine;
            i.clips.push_back({from, {0, 0, w, h}});
            out->push_back(std::move(i));
        } else if (g_snaps) {
            static std::map<u32, bool> told;
            const Resource *a = target(c, *brush, 0), *b = target(c, *brush, 1);
            u32 k = brush->type | (a ? a->type : 0) << 8 | (b ? b->type : 0) << 16;
            if (!told[k]) logf("vindu: composition: a brush of type %x (%x, %x) is not drawn: resource %u, %g x %g", brush->type, a ? a->type : 0, b ? b->type : 0, id, w, h);
            told[k] = true;
        }
    }
    for (u32 k : r.children) visit(c, k, to, opacity, mine, out, depth + 1);
}

void seen() { for (Channel* c : g_channels) c->seen = c->batch - 1; }
void drawn() {  // what was committed until seen() is on the screen (or nobody looks)
    for (Channel* c : g_channels) {
        c->done = c->seen;
        if (!c->committed || c->seen != c->batch - 1) continue;
        c->committed = false;
        if (c->waiter) pthread_cond_signal(&c->waiter->cv);
        if (c->completed) {
            c->completed->set = true;
            signalObj(c->completed);
        }
    }
}

void* composer(void*) {
    std::vector<u32> pixels;
    i64 last = 0;
    bool moving = false;
    for (;;) {
        std::vector<Item> items;
        u32 width, height;
        u64 mark;
        {
            Lock l;
            while (g_host.away || !(g_dirty || g_beat || moving)) {
                if (g_host.away) seen(), drawn();
                pthread_cond_wait(&g_news, &g_lock);
            }
            mark = g_mark;
        }
        i64 wait = last + 160000 - now100ns();  // no more than 60 frames in a second
        if (wait > 0) usleep(wait / 10);
        {
            Lock l;
            g_beat = false;
            if (!g_dirty && !moving) {  // Nothing is another; but who committed that nothing wants to be told when the next frame would have come.
                last = now100ns();
                seen();
                drawn();
                continue;
            }
        }
        for (int i = 0; i < 400; i++) {  // the contents are still being drawn
            { Lock l; if (graphicsReached(mark)) break; }
            usleep(500);
        }
        last = now100ns();
        {
            Lock l;
            g_dirty = moving = false;
            seen();
            for (Channel* c : g_channels) {
                Reckoner reckoned(*c, last);
                moving |= reckoned.moving;
                for (auto& r : c->resources)
                    if (r.second.type == TARGET)
                        if (const Value* v = prop(r.second, 0xD)) visit(*c, static_cast<u32>(v->i), {}, 1, {}, &items, 0);
            }
            texturesPinned(true);
            width = g_host.width, height = g_host.height;
        }
        pixels.resize(width * height);
        Canvas canvas = {pixels.data(), width, height};
        drawAll(canvas, items);
        if (g_host.present) g_host.present(reinterpret_cast<const u8*>(pixels.data()), width * 4, width, height);
        Lock l;
        texturesPinned(false);
        drawn();
        if (g_snaps) logf("dcomp: a frame of %u items in %d ms", static_cast<u32>(items.size()), static_cast<int>((now100ns() - last) / 10000));
    }
    return nullptr;
}

}  // namespace
void composeAgain() {
    Lock l;
    g_dirty = g_running;
    pthread_cond_signal(&g_news);
}
namespace {
struct FrameStatistics { i64 last; u32 rate[2]; i64 now, frequency, next; };
}  // namespace

SYS(NtDCompositionCreateChannel) {  // *channel, *size of the buffer, *buffer
    u32 size = a[1] ? (*G<u32>(a[1]) + 0xFFF) & ~0xFFFu : 0;
    Channel* c = new Channel;
    if (size) {
        c->buffer = vmReserve(0, size, PG_RW, MEM_MAPPED_, true, false);
        if (!c->buffer) { delete c; return ST_NO_MEMORY; }
        c->size = size;
        *G<u32>(a[1]) = size;
        *G<u32>(a[2]) = c->buffer;
    }
    Lock l;
    *G<u32>(a[0]) = addHandle(c);
    ref(c);
    g_channels.push_back(c);
    return ST_OK;
}
SYS(NtDCompositionDestroyChannel) {
    Lock l;
    Channel* c = channel(a[0]);
    auto it = std::find(g_channels.begin(), g_channels.end(), c);
    if (it != g_channels.end()) g_channels.erase(it), unref(c);
    return ST_OK;
}
SYS(NtDCompositionProcessChannelBatchBuffer) {  // channel, bytes, *commands done, *whether there is something to commit
    Lock l;
    Channel* c = channel(a[0]);
    if (!c) return ST_INVALID_HANDLE;
    if (a[1] > c->size) return ST_INVALID_PARAMETER;
    u32 done = 0;
    c->open = true;
    u32 st = process(c, G<u8>(c->buffer), a[1], false, &done);
    if (st) logf("vindu: a batch of composition is refused at command %u: %08x", done, st);
    if (a[2]) *G<u32>(a[2]) = done;
    if (a[3]) *G<u8>(a[3]) = 0;
    return st;
}
SYS(NtDCompositionCommitChannel) {  // channel, *batch, *whether anything changed, flags, an object to wait for
    Lock l;
    Channel* c = channel(a[0]);
    if (!c) return ST_INVALID_HANDLE;
    if (g_snaps) logf("dcomp: commit %u", c->batch);
    if (a[1]) *G<u32>(a[1]) = c->batch;
    if (a[2]) *G<u8>(a[2]) = 1;
    c->batch++;
    c->committed = true;
    if (c->open || graphicsMark() != g_mark) g_dirty = true; else g_beat = true;
    c->open = false;
    commit(c);
    g_mark = graphicsMark();
    if (!g_running) {
        g_running = true;
        pthread_t t;
        pthread_create(&t, nullptr, composer, nullptr);
        pthread_detach(t);
    }
    pthread_cond_signal(&g_news);
    return ST_OK;
}
SYS(NtDCompositionSetChannelCommitCompletionEvent) {
    Lock l;
    Channel* c = channel(a[0]);
    if (!c) return ST_INVALID_HANDLE;
    Event* e = a[1] ? as<Event>(a[1], OT::Event) : nullptr;
    if (e) ref(e);
    if (c->completed) unref(c->completed);
    c->completed = e;
    return ST_OK;
}
SYS(NtDCompositionCurrentBatchId) {  // channel, 0 the one that is being made or 1 the last that is seen, *batch. dcomp.dll frees by it the pictures that nobody shows any more
    Lock l;
    Channel* c = channel(a[0]);
    if (!c) return ST_INVALID_HANDLE;
    if (a[2]) *G<u32>(a[2]) = a[1] ? c->done : c->batch;
    return ST_OK;
}
SYS(NtUserCreateDCompositionHwndTarget) {  // window, whether above its children, *handle. (minuser's CreateDCompositionHwndTarget)
    Lock l;
    *G<u32>(a[2]) = addHandle(new Shared(Shared::Target, a[0]));
    return 1;
}
SYS(NtUserDestroyDCompositionHwndTarget) { return 1; }
SYS(NtDCompositionCreateAndBindSharedSection) {  // channel, resource (0x64), size, *section: values that both sides read, a scroller's for one
    Lock l;
    Channel* c = channel(a[0]);
    if (!c || !c->made.count(a[1])) return ST_INVALID_PARAMETER;
    Section* s = new Section;
    s->prot = PG_RW;
    if (!plainSection(s, a[2])) { unref(s); return ST_NO_MEMORY; }
    Resource& r = c->change(a[1]);
    if (r.memory) munmap(r.memory, r.memorySize);
    r.memorySize = s->size;
    r.memory = static_cast<u8*>(mmap(nullptr, s->size, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, 0));
    if (r.memory == MAP_FAILED) r.memory = nullptr;
    auto old = c->resources.find(a[1]);
    if (old != c->resources.end()) old->second.memory = r.memory, old->second.memorySize = r.memorySize;
    *G<u32>(a[3]) = addHandle(s);
    return ST_OK;
}
SYS(NtDCompositionWaitForChannel) {  // until what was committed is seen. By this XAML goes in step with the screen: it would draw without end otherwise.
    Lock l;
    Channel* c = channel(a[0]);
    if (!c) return ST_INVALID_HANDLE;
    ref(c);
    c->waiter = a.t;
    bool away = g_host.away;  // nobody looks: a few times in a second will do
    u64 until = now100ns() + (away ? 2500000 : 10000000);
    while ((away || c->committed) && condWait(a.t, until) && now100ns() < until) {}
    if (c->waiter == a.t) c->waiter = nullptr;
    unref(c);
    return ST_OK;
}
SYS(NtDCompositionSynchronize) { return ST_OK; }
SYS(NtDCompositionSetChannelCallbackId) { return ST_OK; }
SYS(NtDCompositionReleaseAllResources) {
    Lock l;
    if (Channel* c = channel(a[0])) c->resources.clear(), c->made.clear(), c->changed.clear();
    return ST_OK;
}
SYS(NtDCompositionGetDeletedResources) {  // channel, tags, room, *how many
    if (a[3]) *G<u32>(a[3]) = 0;
    return ST_OK;
}
SYS(NtDCompositionGetFrameStatistics) {  // DCOMPOSITION_FRAME_STATISTICS, *
    FrameStatistics* s = G<FrameStatistics>(a[0]);
    i64 now = now100ns(), f = 10000000, frame = f / 60;
    s->last = now - now % frame;
    s->rate[0] = 60, s->rate[1] = 1;
    s->now = now;
    s->frequency = f;
    s->next = s->last + frame;
    if (a[1]) memset(G<u8>(a[1]), 0, 16);
    return ST_OK;
}
SYS(NtDCompositionEnableMMCSS) { return ST_OK; }
SYS(NtDCompositionEnableDDASupport) { return ST_OK; }
SYS(NtDCompositionSetDebugCounter) { return ST_OK; }
SYS(NtDCompositionTelemetrySetApplicationId) { return ST_OK; }
SYS(NtDCompositionTelemetryAnimationScenarioBegin) { return ST_OK; }
SYS(NtDCompositionTelemetryAnimationScenarioReference) { return ST_OK; }
SYS(NtDCompositionTelemetryAnimationScenarioUnreference) { return ST_OK; }
SYS(NtDCompositionTelemetryTouchInteractionBegin) { return ST_OK; }
SYS(NtDCompositionTelemetryTouchInteractionUpdate) { return ST_OK; }
SYS(NtDCompositionTelemetryTouchInteractionEnd) { return ST_OK; }

static void words(const char* what, gva at, u32 bytes) {
    if (!g_snaps && !g_trace) return;
    std::string s;
    char b[32];
    u32 last = 0;
    for (u32 i = 0; i < bytes / 4; i++)
        if (G<u32>(at)[i]) last = i + 1;
    for (u32 i = 0; i < last; i++) snprintf(b, sizeof b, " %x", G<u32>(at)[i]), s += b;
    logf("dcomp: %s%s", what, s.c_str());
}
SYS(NtCreateCompositionSurfaceHandle) {  // access, attributes, *handle
    Lock l;
    *G<u32>(a[2]) = addHandle(new Shared(Shared::Surface));
    return ST_OK;
}
SYS(NtBindCompositionSurface) {  // surface, whether to replace, ?, what to bind, *its number (64 bits)
    Lock l;
    Shared* s = as<Shared>(a[0], OT::Surface);
    logf("dcomp: bind %x (%x, %x)", a[0], a[1], a[2]);
    words("  binding", a[3], 0x308);
    if (!s || s->kind != Shared::Surface) return ST_INVALID_HANDLE;
    for (int i = 0x22; i < 0x28 && !s->id; i++)  // the first buffer of a flip surface: a shared resource's handle
        if (Shared* r = as<Shared>(G<u32>(a[3])[i], OT::Surface))
            if (r->kind == Shared::Resource) s->id = r->id;
    if (!s->id) logf("vindu: composition: nothing known in a binding");
    static u64 bound;
    *G<u64>(a[4]) = ++bound;
    return ST_OK;
}
SYS(NtUnBindCompositionSurface) {
    logf("dcomp: unbind %x (%x, %x, %x)", a[0], a[1], a[2], a[3]);
    return ST_OK;
}
SYS(NtTokenManagerCreateCompositionTokenHandle) {  // updates of surfaces (0x18 bytes each), their count, ?, *present's number, *handle: goes with a commit
    Lock l;
    words("token", a[0], std::min<u32>(a[1], 32) * 0x18);
    *G<u32>(a[4]) = addHandle(new Shared(Shared::Token));
    return ST_OK;
}
