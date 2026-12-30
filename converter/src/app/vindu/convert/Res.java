package app.vindu.convert;

import java.io.ByteArrayOutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** Android's compiled resources, written without aapt: binary XML and resources.arsc. */
final class Res {
    private Res() {}

    static final int REF = 0x01, STRING = 0x03, FRACTION = 0x06, INT = 0x10, HEX = 0x11, BOOL = 0x12, COLOR = 0x1c;

    /** Little-endian bytes. */
    static final class Out extends ByteArrayOutputStream {
        Out u8(int v) { write(v); return this; }
        Out u16(int v) { write(v); write(v >> 8); return this; }
        Out u32(int v) { u16(v); u16(v >>> 16); return this; }
        Out u64(long v) { u32((int) v); u32((int) (v >>> 32)); return this; }
        Out bytes(byte[] b) { write(b, 0, b.length); return this; }
        Out align() { while (size() % 4 != 0) write(0); return this; }
    }

    private static final class Pool {
        final Map<String, Integer> index = new LinkedHashMap<>();
        int of(String s) {
            Integer i = index.get(s);
            if (i == null) index.put(s, i = index.size());
            return i;
        }
        byte[] build() {
            Out data = new Out(), offsets = new Out();
            for (String s : index.keySet()) {
                offsets.u32(data.size());
                int n = s.length();
                if (n > 0x7FFF) data.u16(0x8000 | n >> 16);
                data.u16(n);
                for (int i = 0; i < n; i++) data.u16(s.charAt(i));
                data.u16(0);
            }
            data.align();
            int start = 28 + offsets.size();
            return new Out().u16(1).u16(28).u32(start + data.size()).u32(index.size()).u32(0).u32(0).u32(start).u32(0)
                    .bytes(offsets.toByteArray()).bytes(data.toByteArray()).toByteArray();
        }
    }

    // ---- binary XML ----

    private static final String ANDROID = "http://schemas.android.com/apk/res/android";

    static final class Element {
        final String name;
        final List<Object[]> attrs = new ArrayList<>();  // {resource id, name, type, value}
        final List<Element> children = new ArrayList<>();
        Element(String name) { this.name = name; }
        Element add(Element e) { children.add(e); return e; }
        Element child(String name) { return add(new Element(name)); }
        /** An attribute without a namespace, as package= is. */
        Element plain(String name, String value) { attrs.add(new Object[] {0, name, STRING, value}); return this; }
        Element set(int id, String name, int type, Object value) {
            attrs.add(new Object[] {id, name, type, value});
            return this;
        }
        Element text(int id, String name, String v) { return set(id, name, STRING, v); }
        Element ref(int id, String name, int v) { return set(id, name, REF, v); }
        Element num(int id, String name, int v) { return set(id, name, INT, v); }
        Element hex(int id, String name, int v) { return set(id, name, HEX, v); }
        Element bool(int id, String name, boolean v) { return set(id, name, BOOL, v ? -1 : 0); }
    }

    static byte[] xml(Element root) {
        Pool pool = new Pool();
        TreeMap<Integer, String> ids = new TreeMap<>();
        collect(root, ids);
        Out map = new Out();
        // The names of attributes that have ids come first, in the order of the resource map.
        Map<Integer, Integer> nameOf = new LinkedHashMap<>();
        for (Map.Entry<Integer, String> e : ids.entrySet()) {
            // two ids never share a name here, so the pool's index is the map's
            nameOf.put(e.getKey(), pool.of(e.getValue()));
            map.u32(e.getKey());
        }
        int prefix = pool.of("android"), uri = pool.of(ANDROID);
        Out body = new Out();
        body.u16(0x100).u16(16).u32(24).u32(1).u32(-1).u32(prefix).u32(uri);
        element(body, root, pool, nameOf, uri);
        body.u16(0x101).u16(16).u32(24).u32(1).u32(-1).u32(prefix).u32(uri);
        byte[] strings = pool.build(), res = map.toByteArray(), nodes = body.toByteArray();
        return new Out().u16(3).u16(8).u32(8 + strings.length + 8 + res.length + nodes.length).bytes(strings)
                .u16(0x180).u16(8).u32(8 + res.length).bytes(res).bytes(nodes).toByteArray();
    }

    private static void collect(Element e, TreeMap<Integer, String> ids) {
        for (Object[] a : e.attrs) if ((Integer) a[0] != 0) ids.put((Integer) a[0], (String) a[1]);
        for (Element c : e.children) collect(c, ids);
    }

    private static void element(Out o, Element e, Pool pool, Map<Integer, Integer> names, int uri) {
        List<Object[]> attrs = new ArrayList<>(e.attrs);
        Collections.sort(attrs, new Comparator<Object[]>() {
            @Override public int compare(Object[] x, Object[] y) { return Integer.compare((Integer) x[0], (Integer) y[0]); }
        });
        // Android looks for an element's attributes in the order of their ids; those without one stand last.
        while (!attrs.isEmpty() && (Integer) attrs.get(0)[0] == 0 && hasId(attrs)) attrs.add(attrs.remove(0));
        int name = pool.of(e.name);
        o.u16(0x102).u16(16).u32(36 + 20 * attrs.size()).u32(1).u32(-1).u32(-1).u32(name);
        o.u16(20).u16(20).u16(attrs.size()).u16(0).u16(0).u16(0);
        for (Object[] a : attrs) {
            int id = (Integer) a[0], type = (Integer) a[2];
            int data = type == STRING ? pool.of((String) a[3]) : (Integer) a[3];
            o.u32(id == 0 ? -1 : uri).u32(id == 0 ? pool.of((String) a[1]) : names.get(id));
            o.u32(type == STRING ? data : -1).u16(8).u8(0).u8(type).u32(data);
        }
        for (Element c : e.children) element(o, c, pool, names, uri);
        o.u16(0x103).u16(16).u32(24).u32(1).u32(-1).u32(-1).u32(name);
    }

    private static boolean hasId(List<Object[]> attrs) {
        for (Object[] a : attrs) if ((Integer) a[0] != 0) return true;
        return false;
    }

    // ---- resources.arsc ----

    /** A table of one package, 0x7f: every resource has a type, a name and a value for each configuration it differs in. */
    static final class Table {
        private final String pkg;
        private final Map<String, Map<String, Map<String, Object[]>>> types = new LinkedHashMap<>();
        Table(String pkg) { this.pkg = pkg; }

        /** config: "" or a language ("ru", "pt-BR"), or "480dpi", "anydpi-v26". */
        int put(String type, String name, String config, int valueType, Object value) {
            Map<String, Map<String, Object[]>> names = types.get(type);
            if (names == null) types.put(type, names = new LinkedHashMap<>());
            Map<String, Object[]> values = names.get(name);
            if (values == null) names.put(name, values = new LinkedHashMap<>());
            values.put(config, new Object[] {valueType, value});
            return id(type, name);
        }

        int id(String type, String name) {
            int t = 1;
            for (Map.Entry<String, Map<String, Map<String, Object[]>>> e : types.entrySet()) {
                if (e.getKey().equals(type)) {
                    int n = 0;
                    for (String k : e.getValue().keySet()) {
                        if (k.equals(name)) return 0x7f000000 | t << 16 | n;
                        n++;
                    }
                }
                t++;
            }
            throw new IllegalArgumentException(type + "/" + name);
        }

        byte[] build() {
            Pool values = new Pool(), typeNames = new Pool(), keys = new Pool();
            for (String t : types.keySet()) typeNames.of(t);
            for (Map<String, Map<String, Object[]>> t : types.values()) for (String k : t.keySet()) keys.of(k);
            Out chunks = new Out();
            int t = 0;
            for (Map<String, Map<String, Object[]>> names : types.values()) {
                t++;
                chunks.u16(0x202).u16(16).u32(16 + 4 * names.size()).u8(t).u8(0).u16(0).u32(names.size());
                for (Map<String, Object[]> v : names.values()) {
                    int flags = 0;
                    for (String c : v.keySet()) flags |= c.isEmpty() ? 0 : c.contains("dpi") ? 0x500 : 0x4;
                    chunks.u32(flags);
                }
                Map<String, Boolean> configs = new LinkedHashMap<>();
                for (Map<String, Object[]> v : names.values()) for (String c : v.keySet()) configs.put(c, true);
                for (String c : configs.keySet()) {
                    Out offsets = new Out(), entries = new Out();
                    for (Map.Entry<String, Map<String, Object[]>> n : names.entrySet()) {
                        Object[] v = n.getValue().get(c);
                        if (v == null) {
                            offsets.u32(-1);
                            continue;
                        }
                        offsets.u32(entries.size());
                        int type = (Integer) v[0];
                        entries.u16(8).u16(0).u32(keys.of(n.getKey())).u16(8).u8(0).u8(type);
                        entries.u32(type == STRING ? values.of((String) v[1]) : (Integer) v[1]);
                    }
                    byte[] cfg = config(c);
                    int start = 20 + cfg.length + offsets.size();
                    chunks.u16(0x201).u16(20 + cfg.length).u32(start + entries.size()).u8(t).u8(0).u16(0).u32(names.size()).u32(start)
                            .bytes(cfg).bytes(offsets.toByteArray()).bytes(entries.toByteArray());
                }
            }
            byte[] tn = typeNames.build(), kn = keys.build(), body = chunks.toByteArray();
            Out p = new Out();
            p.u16(0x200).u16(288).u32(288 + tn.length + kn.length + body.length).u32(0x7f);
            for (int i = 0; i < 128; i++) p.u16(i < pkg.length() && i < 127 ? pkg.charAt(i) : 0);
            p.u32(288).u32(types.size()).u32(288 + tn.length).u32(keys.index.size()).u32(0).bytes(tn).bytes(kn).bytes(body);
            byte[] vals = values.build();
            return new Out().u16(2).u16(12).u32(12 + vals.length + p.size()).u32(1).bytes(vals).bytes(p.toByteArray()).toByteArray();
        }

        private static byte[] config(String c) {
            Out o = new Out();
            int density = 0, sdk = 0;
            String lang = "", region = "";
            if (c.equals("anydpi-v26")) {
                density = 0xFFFE;
                sdk = 26;
            } else if (c.endsWith("dpi")) {
                density = Integer.parseInt(c.substring(0, c.length() - 3));
            } else if (!c.isEmpty()) {
                String[] p = c.split("-");
                lang = p[0].toLowerCase(java.util.Locale.ROOT);
                for (int i = 1; i < p.length; i++) if (p[i].length() == 2) region = p[i].toUpperCase(java.util.Locale.ROOT);
            }
            o.u32(64).u32(0);
            for (String s : new String[] {lang, region}) {
                if (s.length() == 2) o.u8(s.charAt(0)).u8(s.charAt(1));
                else o.u16(0);
            }
            o.u8(0).u8(0).u16(density).u32(0).u32(0).u16(sdk).u16(0);
            while (o.size() < 64) o.u8(0);
            return o.toByteArray();
        }
    }
}
