package app.vindu;

import java.io.*;
import java.util.*;
import java.util.zip.*;

/** Image.java: java app.vindu.ImageTest <vindu-system.zip> <tools/image.py's image of the same files>: the same names, sums and whole pages. */
public final class ImageTest {
    public static void main(String[] a) throws Exception {
        File made = File.createTempFile("vindu", ".img");
        try {
            try (ZipInputStream z = new ZipInputStream(new BufferedInputStream(new FileInputStream(a[0]), 1 << 18)); OutputStream o = new BufferedOutputStream(new FileOutputStream(made), 1 << 18)) {
                Image.write(z, z.getNextEntry(), o);
            }
            Map<String, String> is = list(made), right = list(new File(a[1]));
            if (!is.equals(right)) {
                int k = 0;
                for (String n : right.keySet()) if (!right.get(n).equals(is.get(n)) && k++ < 5) System.out.println(n + ": " + is.get(n) + ", not " + right.get(n));
                throw new AssertionError("not the same: " + is.size() + " files of " + right.size());
            }
            System.out.println("Image: right, " + is.size() + " files, " + made.length() + " bytes of " + new File(a[1]).length());
        } finally {
            made.delete();
        }
    }
    private static Map<String, String> list(File f) throws IOException {
        Map<String, String> m = new TreeMap<>();
        try (ZipFile z = new ZipFile(f); RandomAccessFile r = new RandomAccessFile(f, "r")) {
            long at = 0;
            for (ZipEntry e : Collections.list(z.entries())) {
                byte[] b = new byte[30];
                r.seek(at);
                r.readFully(b);
                at += 30 + (b[26] & 255 | (b[27] & 255) << 8) + (b[28] & 255 | (b[29] & 255) << 8);
                m.put(e.getName(), e.getCrc() + " " + e.getSize() + (e.getMethod() == 0 && at % 4096 == 0 ? "" : " not at a page"));
                at += e.getSize();
            }
        }
        return m;
    }
}
