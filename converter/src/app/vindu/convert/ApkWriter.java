package app.vindu.convert;

import java.io.BufferedOutputStream;
import java.io.ByteArrayInputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.zip.CRC32;
import java.util.zip.Deflater;

/** An APK as it is written, once, front to back: entries aligned for mmap, then the signatures. */
final class ApkWriter implements Closeable {
    private final File file;
    private final BufferedOutputStream out;
    private final Res.Out directory = new Res.Out();
    private final Map<String, byte[]> digests = new LinkedHashMap<>();
    private final byte[] buf = new byte[1 << 16];
    private long at;
    private int count;

    ApkWriter(File file) throws IOException {
        this.file = file;
        out = new BufferedOutputStream(new FileOutputStream(file), 1 << 18);
    }

    private void write(byte[] b, int n) throws IOException {
        out.write(b, 0, n);
        at += n;
    }

    void add(String name, byte[] data, boolean compress) throws IOException {
        CRC32 c = new CRC32();
        c.update(data);
        if (compress) {
            Deflater d = new Deflater(9, true);
            d.setInput(data);
            d.finish();
            byte[] packed = new byte[data.length + data.length / 1000 + 64];
            int n = d.deflate(packed);
            boolean whole = d.finished();
            d.end();
            if (whole && n < data.length) {
                entry(name, new ByteArrayInputStream(packed, 0, n), n, data.length, c.getValue(), 8, 1, data);
                return;
            }
        }
        entry(name, new ByteArrayInputStream(data), data.length, data.length, c.getValue(), 0, 4, data);
    }

    /** Stored as it is. What is a page long or more starts at a page, so that the runtime can map it out of the APK. */
    void store(String name, InputStream in, long size, long crc) throws IOException {
        entry(name, in, size, size, crc, 0, size >= 4096 ? 4096 : 4, null);
    }

    /** Packed as the package has it already: for phones without much room. The runtime unpacks it when it is first needed. */
    void pack(String name, InputStream raw, long packed, long size, long crc) throws IOException {
        entry(name, raw, packed, size, crc, 8, 1, null);
    }

    private void entry(String name, InputStream in, long packed, long size, long crc, int method, int align, byte[] whole) throws IOException {
        if (digests.containsKey(name)) return;
        if (at + size + directory.size() > 0xFFFFFFFFL - (1 << 24)) throw new IOException("the app is larger than an APK can be (4 GB)");
        byte[] n = name.getBytes(StandardCharsets.UTF_8);
        int extra = 0;
        if (align > 1) {
            extra = (int) ((align - (at + 30 + n.length) % align) % align);
            if (extra > 0 && extra < 4) extra += align;  // an extra field has a head of four bytes
        }
        long offset = at;
        Res.Out h = new Res.Out();
        h.u32(0x04034B50).u16(20).u16(0x800).u16(method).u16(0).u16(0x5421).u32((int) crc).u32((int) packed).u32((int) size)
                .u16(n.length).u16(extra).bytes(n);
        if (extra > 0) h.u16(0xD935).u16(extra - 4).bytes(new byte[extra - 4]);
        write(h.toByteArray(), h.size());
        MessageDigest d = sha256();
        if (whole != null) d.update(whole);
        CRC32 check = new CRC32();
        java.util.zip.Inflater unpack = whole == null && method == 8 ? new java.util.zip.Inflater(true) : null;
        byte[] plain = unpack == null ? null : new byte[1 << 16];
        long left = packed;
        while (left > 0) {
            int got = in.read(buf, 0, (int) Math.min(buf.length, left));
            if (got < 0) throw new IOException(name + " is shorter than the package says");
            write(buf, got);
            if (whole == null && unpack == null) {
                d.update(buf, 0, got);
                check.update(buf, 0, got);
            } else if (whole == null) {
                unpack.setInput(buf, 0, got);
                try {
                    for (int n1; (n1 = unpack.inflate(plain)) > 0; ) {
                        d.update(plain, 0, n1);
                        check.update(plain, 0, n1);
                    }
                } catch (java.util.zip.DataFormatException x) {
                    throw new IOException(name + " is damaged in the package");
                }
            }
            left -= got;
        }
        if (unpack != null) unpack.end();
        if (whole == null && check.getValue() != (crc & 0xFFFFFFFFL)) throw new IOException(name + " is damaged in the package");
        digests.put(name, d.digest());
        directory.u32(0x02014B50).u16(20).u16(20).u16(0x800).u16(method).u16(0).u16(0x5421).u32((int) crc).u32((int) packed)
                .u32((int) size).u16(n.length).u16(0).u16(0).u16(0).u16(0).u32(0).u32((int) offset).bytes(n);
        count++;
    }

    static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (GeneralSecurityException e) {
            throw new IllegalStateException(e);
        }
    }

    private static final char[] B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/".toCharArray();
    static String base64(byte[] b) {  // java.util.Base64 is there from Android 8 only
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < b.length; i += 3) {
            int v = (b[i] & 255) << 16 | (i + 1 < b.length ? b[i + 1] & 255 : 0) << 8 | (i + 2 < b.length ? b[i + 2] & 255 : 0);
            s.append(B64[v >> 18]).append(B64[v >> 12 & 63]).append(i + 1 < b.length ? B64[v >> 6 & 63] : '=')
                    .append(i + 2 < b.length ? B64[v & 63] : '=');
        }
        return s.toString();
    }

    private static void line(StringBuilder o, String s) {  // a manifest's line is 72 bytes at most, and goes on after a space
        byte[] b = s.getBytes(StandardCharsets.UTF_8);
        int from = 0, room = 70;
        while (b.length - from > room) {
            int to = from + room;
            while ((b[to] & 0xC0) == 0x80) to--;
            o.append(new String(b, from, to - from, StandardCharsets.UTF_8)).append("\r\n ");
            from = to;
            room = 69;
        }
        o.append(new String(b, from, b.length - from, StandardCharsets.UTF_8)).append("\r\n");
    }

    void finish(ApkSigner signer) throws IOException, GeneralSecurityException {
        StringBuilder mf = new StringBuilder("Manifest-Version: 1.0\r\nCreated-By: Vindu\r\n\r\n"), sf = new StringBuilder();
        for (Map.Entry<String, byte[]> e : digests.entrySet()) {
            StringBuilder s = new StringBuilder();
            line(s, "Name: " + e.getKey());
            line(s, "SHA-256-Digest: " + base64(e.getValue()));
            s.append("\r\n");
            mf.append(s);
            line(sf, "Name: " + e.getKey());
            line(sf, "SHA-256-Digest: " + base64(sha256().digest(s.toString().getBytes(StandardCharsets.UTF_8))));
            sf.append("\r\n");
        }
        byte[] m = mf.toString().getBytes(StandardCharsets.UTF_8);
        StringBuilder head = new StringBuilder("Signature-Version: 1.0\r\nCreated-By: Vindu\r\n");
        line(head, "SHA-256-Digest-Manifest: " + base64(sha256().digest(m)));
        head.append("X-Android-APK-Signed: 2\r\n\r\n");
        byte[] s = head.append(sf).toString().getBytes(StandardCharsets.UTF_8);
        add("META-INF/MANIFEST.MF", m, true);
        add("META-INF/VINDU.SF", s, true);
        add("META-INF/VINDU.RSA", signer.pkcs7(s), true);
        long dir = at;
        write(directory.toByteArray(), directory.size());
        long end = at;
        if (count > 0xFFFE) throw new IOException("the app has more files than an APK can hold");
        byte[] e = new Res.Out().u32(0x06054B50).u16(0).u16(0).u16(count).u16(count).u32(directory.size()).u32((int) dir).u16(0).toByteArray();
        write(e, e.length);
        out.close();
        signer.signV2(file, dir, end);
    }

    @Override public void close() throws IOException { out.close(); }
}
