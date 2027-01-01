package app.vindu.convert;

import java.io.Closeable;
import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.Inflater;
import java.util.zip.InflaterInputStream;

/**
 * A ZIP by its central directory alone. java.util.zip.ZipFile, the phone's too, takes packages that have a ZIP64 end
 * record beside ordinary numbers for broken, and cannot read a package where it lies inside a bundle.
 */
final class Zip implements Closeable {
    static final class Entry {
        String name;
        int method;
        long crc, packed, size, offset;
    }

    final List<Entry> entries = new ArrayList<>();
    private final RandomAccessFile f;
    private final long base, length;
    private final boolean owner;

    Zip(File file) throws IOException { this(new RandomAccessFile(file, "r"), 0, -1, true); }

    private Zip(RandomAccessFile f, long base, long length, boolean owner) throws IOException {
        this.f = f;
        this.base = base;
        this.length = length < 0 ? f.length() : length;
        this.owner = owner;
        boolean read = false;
        try {
            directory();
            read = true;
        } finally {
            if (!read) close();
        }
    }

    /** The ZIP that an entry is, without a copy; null when it is packed and has to be written out first. */
    Zip inside(Entry e) throws IOException { return e.method == 0 ? new Zip(f, base + data(e), e.size, false) : null; }

    private ByteBuffer at(long pos, int n) throws IOException {
        if (pos < 0 || n < 0 || pos + n > length) throw new IOException("The package is cut short.");
        byte[] b = new byte[n];
        synchronized (f) {
            f.seek(base + pos);
            f.readFully(b);
        }
        return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
    }

    private void directory() throws IOException {
        int tail = (int) Math.min(length, 65557);
        ByteBuffer t = at(length - tail, tail);
        int e = tail - 22;
        while (e >= 0 && t.getInt(e) != 0x06054B50) e--;
        if (e < 0) throw new AppxPackage.Unusable("damaged", "The package is damaged: it has no list of files.");
        long end = length - tail + e, count = t.getShort(e + 10) & 0xFFFF, size = t.getInt(e + 12) & 0xFFFFFFFFL, start = t.getInt(e + 16) & 0xFFFFFFFFL;
        if (e >= 20 && t.getInt(e - 20) == 0x07064B50) {
            long r = t.getLong(e - 12);
            if (r >= 0 && r + 56 <= length) {
                ByteBuffer z = at(r, 56);
                if (z.getInt(0) == 0x06064B50) {
                    count = z.getLong(32);
                    size = z.getLong(40);
                    start = z.getLong(48);
                }
            }
        }
        if (size > 256 << 20) throw new AppxPackage.Unusable("The package has too many files.");
        if (count > 0 && (start + 4 > length || at(start, 4).getInt(0) != 0x02014B50)) start = end - size;
        ByteBuffer d = at(start, (int) size);
        int p = 0;
        for (long i = 0; i < count; i++) {
            if (p + 46 > size || d.getInt(p) != 0x02014B50) throw new IOException("The package's list of files is damaged.");
            Entry x = new Entry();
            x.method = d.getShort(p + 10) & 0xFFFF;
            x.crc = d.getInt(p + 16) & 0xFFFFFFFFL;
            x.packed = d.getInt(p + 20) & 0xFFFFFFFFL;
            x.size = d.getInt(p + 24) & 0xFFFFFFFFL;
            int n = d.getShort(p + 28) & 0xFFFF, extra = d.getShort(p + 30) & 0xFFFF, comment = d.getShort(p + 32) & 0xFFFF;
            x.offset = d.getInt(p + 42) & 0xFFFFFFFFL;
            x.name = new String(d.array(), p + 46, n, StandardCharsets.UTF_8);
            for (int q = p + 46 + n, stop = q + extra; q + 4 <= stop;) {
                int id = d.getShort(q) & 0xFFFF, len = d.getShort(q + 2) & 0xFFFF, v = q + 4;
                if (id == 1) {
                    if (x.size == 0xFFFFFFFFL) { x.size = d.getLong(v); v += 8; }
                    if (x.packed == 0xFFFFFFFFL) { x.packed = d.getLong(v); v += 8; }
                    if (x.offset == 0xFFFFFFFFL) x.offset = d.getLong(v);
                }
                q += 4 + len;
            }
            entries.add(x);
            p += 46 + n + extra + comment;
        }
    }

    private long data(Entry e) throws IOException {
        ByteBuffer h = at(e.offset, 30);
        if (h.getInt(0) != 0x04034B50) throw new IOException(e.name + " is not where the package says.");
        return e.offset + 30 + (h.getShort(26) & 0xFFFF) + (h.getShort(28) & 0xFFFF);
    }

    /** An entry's bytes as they are in the package, packed or not. */
    InputStream raw(final Entry e) throws IOException {
        final long from = data(e);
        if (from + e.packed > length) throw new IOException("The package is cut short.");
        return new InputStream() {
            long pos = from, left = e.packed;
            @Override public int read() throws IOException {
                byte[] b = new byte[1];
                return read(b, 0, 1) < 0 ? -1 : b[0] & 0xFF;
            }
            @Override public int read(byte[] b, int off, int n) throws IOException {
                if (left <= 0) return -1;
                synchronized (f) {
                    f.seek(base + pos);
                    n = f.read(b, off, (int) Math.min(n, left));
                }
                if (n < 0) throw new EOFException();
                pos += n;
                left -= n;
                return n;
            }
        };
    }
    InputStream open(final Entry e) throws IOException {
        InputStream raw = raw(e);
        if (e.method == 0) return raw;
        if (e.method != 8) throw new AppxPackage.Unusable(e.name + " is packed in a way that is not known here (" + e.method + ").");
        final Inflater inflater = new Inflater(true);
        return new InflaterInputStream(raw, inflater, 1 << 15) {
            private boolean padded;
            @Override protected void fill() throws IOException {  // raw deflate may want one byte more than there is
                len = in.read(buf, 0, buf.length);
                if (len < 0) {
                    if (padded) throw new EOFException(e.name + " is cut short.");
                    padded = true;
                    buf[0] = 0;
                    len = 1;
                }
                inf.setInput(buf, 0, len);
            }
            @Override public void close() throws IOException {
                super.close();
                inflater.end();
            }
        };
    }

    @Override public void close() throws IOException { if (owner) f.close(); }
}
