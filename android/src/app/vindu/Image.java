package app.vindu;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** The system files unpacked into one image (tools/image.py): a ZIP whose files are stored, each from a page's beginning, so that they can be mapped. */
final class Image {
    private Image() {}

    private static ByteBuffer head(int size) { return ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN); }

    /** All that is in z, from the entry that it stands at on. */
    static void write(ZipInputStream z, ZipEntry e, OutputStream out) throws IOException {
        ByteArrayOutputStream list = new ByteArrayOutputStream();
        byte[] b = new byte[1 << 16];
        long at = 0;
        int count = 0;
        for (; e != null; e = z.getNextEntry(), count++) {
            byte[] name = e.getName().getBytes("UTF-8");
            long size = e.getSize(), crc = e.getCrc();
            if (size < 0 || crc < 0) throw new IOException(e.getName() + " does not say how long it is");
            int extra = (int) (-(at + 30 + name.length) & 4095);
            if (extra > 0 && extra < 4) extra += 4096;
            ByteBuffer h = head(30 + name.length + extra);
            h.putInt(0x04034B50).putShort((short) 20).putShort((short) 0x800).putShort((short) 0).putShort((short) 0).putShort((short) 0x21)
                    .putInt((int) crc).putInt((int) size).putInt((int) size).putShort((short) name.length).putShort((short) extra).put(name);
            if (extra > 0) h.putShort((short) 0x4E56).putShort((short) (extra - 4));
            out.write(h.array());
            long left = size;
            for (int n; (n = z.read(b)) > 0; left -= n) out.write(b, 0, n);  // (the stream checks the sum itself)
            if (left != 0) throw new IOException(e.getName() + " is not as long as it says");
            ByteBuffer c = head(46 + name.length);
            c.putInt(0x02014B50).putShort((short) 20).putShort((short) 20).putShort((short) 0x800).putShort((short) 0).putShort((short) 0).putShort((short) 0x21)
                    .putInt((int) crc).putInt((int) size).putInt((int) size).putShort((short) name.length).putInt(0).putInt(0).putInt(0).putInt((int) at).put(name);
            list.write(c.array());
            at += h.capacity() + size;
        }
        ByteBuffer end = head(22);
        end.putInt(0x06054B50).putInt(0).putShort((short) count).putShort((short) count).putInt(list.size()).putInt((int) at).putShort((short) 0);
        list.writeTo(out);
        out.write(end.array());
    }
}
