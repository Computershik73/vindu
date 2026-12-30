package app.vindu.convert;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/** resources.pri, Windows' compiled resources: here only what a text of the app manifest (ms-resource:...) stands for. */
final class Pri {
    private final ByteBuffer b;
    private final List<int[]> sections = new ArrayList<>();  // {where the content begins, its length}
    private final List<String> kinds = new ArrayList<>();
    /** The items' numbers by path, "resources\appname". A language's package has values for the main package's numbers. */
    private final Map<String, Integer> items = new HashMap<>();

    private Pri(byte[] data) {
        b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
        if (!ascii(0, 7).equals("mrm_pri")) throw new IllegalArgumentException("not a PRI file");
        int toc = b.getInt(16), start = b.getInt(20), n = u16(24);
        for (int i = 0; i < n; i++) {
            int e = toc + 32 * i, at = start + b.getInt(e + 24), len = b.getInt(e + 28);
            kinds.add(ascii(e, 16));
            sections.add(new int[] {at + 32, len - 40});
        }
        for (int i = 0; i < n; i++) if (kinds.get(i).startsWith("[mrm_hschema") && sections.get(i)[1] > 0) schema(i);
    }

    private int u8(int at) { return b.get(at) & 0xFF; }
    private int u16(int at) { return b.getShort(at) & 0xFFFF; }
    private String ascii(int at, int n) {
        byte[] v = new byte[n];
        for (int i = 0; i < n; i++) v[i] = b.get(at + i);
        return new String(v, StandardCharsets.ISO_8859_1);
    }
    private String utf16(int at, int max) {
        StringBuilder s = new StringBuilder();
        for (int c; s.length() < max && (c = u16(at)) != 0; at += 2) s.append((char) c);
        return s.toString();
    }

    private void schema(int section) {
        boolean ex = kinds.get(section).startsWith("[mrm_hschemaex]");
        int p = sections.get(section)[0];
        int unique = u16(p + 2), name = u16(p + 4);
        p += 8 + (ex ? 16 : 0) + 20 + 2 * (unique + name);
        int all = b.getInt(p + 6), scopes = b.getInt(p + 10), count = b.getInt(p + 14), chars = b.getInt(p + 18);
        p += 26 + (ex ? 4 : 0);
        int entries = p, wide = p + 12 * all + 8 * scopes + 2 * count, narrow = wide + 2 * chars;
        for (int i = 0; i < all; i++) {
            int e = entries + 12 * i;
            if ((u8(e + 7) & 0x10) != 0) continue;
            StringBuilder path = new StringBuilder(part(e, wide, narrow));
            for (int up = u16(e), guard = 0; up != 0xFFFF && guard < 64; guard++) {
                int s = entries + 12 * up;
                String n = part(s, wide, narrow);
                if (!n.isEmpty()) path.insert(0, n + "\\");
                int next = u16(s);
                if (next == up) break;
                up = next;
            }
            items.put(path.toString().toLowerCase(Locale.ROOT), u16(e + 10));
        }
    }
    private String part(int e, int wide, int narrow) {
        int len = u8(e + 6), flags = u8(e + 7), off = u16(e + 8) | (flags & 0xF) << 16;
        if (len == 0) return "";
        return (flags & 0x20) != 0 ? ascii(narrow + off, len) : utf16(wide + 2 * off, len);
    }

    /** Every value of an item: its language ("" for none) and its text. */
    private void values(int item, Map<String, String> out) {
        for (int m = 0; m < kinds.size(); m++) {
            boolean two = kinds.get(m).startsWith("[mrm_res_map2_]");
            if (!two && !kinds.get(m).startsWith("[mrm_res_map__]")) continue;
            int p = sections.get(m)[0];
            int env = u16(p), schemaRef = u16(p + 6), decisions = u16(p + 8), types = u16(p + 10), nMap = u16(p + 12), nGroup = u16(p + 14);
            int nInfo = b.getInt(p + 16), nCandidates = b.getInt(p + 20), large = b.getInt(p + 28);
            int typeAt = p + 32 + env + schemaRef, mapAt = typeAt + 8 * types, groupAt = mapAt + 4 * nMap, infoAt = groupAt + 4 * nGroup;
            int candidates = infoAt + 4 * nInfo + large, texts = candidates + 8 * nCandidates;
            int bigMap = 0, bigGroup = 0, bigInfo = 0, big = infoAt + 4 * nInfo;
            if (large > 0) {
                bigMap = b.getInt(big);
                bigGroup = b.getInt(big + 4);
                bigInfo = b.getInt(big + 8);
            }
            for (int i = 0; i < nMap + bigMap; i++) {
                int first, group, size = 1, info;
                if (i < nMap) {
                    first = u16(mapAt + 4 * i);
                    group = u16(mapAt + 4 * i + 2);
                } else {
                    first = b.getInt(big + 12 + 8 * (i - nMap));
                    group = b.getInt(big + 12 + 8 * (i - nMap) + 4);
                }
                if (group < nGroup) {
                    size = u16(groupAt + 4 * group);
                    info = u16(groupAt + 4 * group + 2);
                } else if (group < nGroup + bigGroup) {
                    int g = big + 12 + 8 * bigMap + 8 * (group - nGroup);
                    size = b.getInt(g);
                    info = b.getInt(g + 4);
                } else {
                    info = group - nGroup - bigGroup;
                }
                if (item < first || item >= first + size) continue;
                info += item - first;
                int decision, candidate;
                if (info < nInfo) {
                    decision = u16(infoAt + 4 * info);
                    candidate = u16(infoAt + 4 * info + 2);
                } else {
                    int g = big + 12 + 8 * bigMap + 8 * bigGroup + 8 * (info - nInfo);
                    if (info - nInfo >= bigInfo) continue;
                    decision = b.getInt(g);
                    candidate = b.getInt(g + 4);
                }
                List<String> languages = languages(decisions, decision);
                for (int k = 0; k < languages.size(); k++) {
                    String t = text(candidates, candidate + k, typeAt, texts);
                    if (t != null && !out.containsKey(languages.get(k))) out.put(languages.get(k), t);
                }
            }
        }
    }

    private String text(int candidates, int n, int typeAt, int texts) {
        int c = candidates + 8 * n, type = b.getInt(typeAt + 8 * u8(c + 1) + 4), at, len;
        if (type != 0 && type != 3 && type != 4) return null;  // a path or data
        if (u8(c) == 1) {
            int s = sections.get(u16(c + 6))[0], strings = u16(s + 4), blobs = u16(s + 6), i = u16(c + 4);
            int data = s + 12 + 4 * strings + 8 * blobs;
            if (i < strings) {
                at = data + u16(s + 12 + 4 * i);
                len = u16(s + 12 + 4 * i + 2);
            } else {
                int e = s + 12 + 4 * strings + 8 * (i - strings);
                at = data + b.getInt(e);
                len = b.getInt(e + 4);
            }
        } else {
            len = u16(c + 2);
            at = texts + b.getInt(c + 4);
        }
        if (type == 0) return utf16(at, len / 2);
        byte[] v = new byte[len];
        for (int i = 0; i < len; i++) v[i] = b.get(at + i);
        String s = new String(v, StandardCharsets.UTF_8);
        int zero = s.indexOf('\0');
        return zero < 0 ? s : s.substring(0, zero);
    }

    private List<String> languages(int section, int decision) {
        int p = sections.get(section)[0];
        int distinct = u16(p), qualifiers = u16(p + 2), sets = u16(p + 4), decisions = u16(p + 6), table = u16(p + 8);
        int setAt = p + 12 + 4 * decisions, qAt = setAt + 4 * sets, dAt = qAt + 8 * qualifiers, tAt = dAt + 12 * distinct, data = tAt + 2 * table;
        List<String> r = new ArrayList<>();
        int first = u16(p + 12 + 4 * decision), n = u16(p + 12 + 4 * decision + 2);
        for (int i = 0; i < n; i++) {
            int set = u16(tAt + 2 * (first + i)), qf = u16(setAt + 4 * set), qn = u16(setAt + 4 * set + 2);
            String l = "";
            for (int k = 0; k < qn; k++) {
                int q = u16(tAt + 2 * (qf + k)), d = dAt + 12 * u16(qAt + 8 * q);
                if (u16(d + 2) == 0) l = utf16(data + 2 * b.getInt(d + 8), 64).toLowerCase(Locale.ROOT);
            }
            r.add(l);
        }
        return r;
    }

    /** The texts for ms-resource:name by language. Nothing is added when the file has none or is not understood. */
    static void texts(byte[] file, String reference, Map<String, String> out, Pri[] main) {
        if (file == null) return;
        try {
            Pri p = new Pri(file);
            if (main[0] == null) main[0] = p;
            String r = reference.substring(reference.indexOf(':') + 1).toLowerCase(Locale.ROOT).replace('/', '\\');
            if (r.startsWith("\\\\\\")) r = r.substring(3);
            else if (r.startsWith("\\\\")) r = r.substring(r.indexOf('\\', 2) + 1);
            else if (r.startsWith("\\")) r = r.substring(1);
            Map<String, Integer> names = p.items.isEmpty() ? main[0].items : p.items;
            Integer i = names.get(r);
            if (i == null) i = names.get("resources\\" + r);
            if (i != null) p.values(i, out);
        } catch (RuntimeException e) {
            // a form of the file that is not known here: the app gets its package's name
        }
    }
}
