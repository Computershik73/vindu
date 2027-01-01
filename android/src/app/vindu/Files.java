package app.vindu;

import android.content.Context;
import android.net.Uri;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Where Vindu keeps things: the Windows system files in one image (tools/image.py), the key that signs the apps. */
final class Files {
    private Files() {}

    static File system(Context c) { return new File(c.getFilesDir(), "system.img"); }
    static File signingKey(Context c) { return new File(c.getFilesDir(), "signing.key"); }
    static boolean systemReady(Context c) { return system(c).exists() || packed(c); }
    /** Whether the system files are used as they are in Vindu's own APK, packed: where there is no room for them unpacked too. */
    static boolean packed(Context c) { return !system(c).exists() && c.getSharedPreferences("system", 0).contains("packed"); }
    /** An image, its making, and what Android wants to be left over before it installs anything (500 MB). */
    private static final long ROOM = 1400L << 20;

    /** Where the system files are, to be read only. */
    static android.content.res.AssetFileDescriptor lend(Context c) throws IOException {
        if (packed(c)) return c.getAssets().openFd(BUNDLED);
        return new android.content.res.AssetFileDescriptor(android.os.ParcelFileDescriptor.open(system(c), android.os.ParcelFileDescriptor.MODE_READ_ONLY), 0, system(c).length());
    }
    static long systemSize(Context c) {
        try (android.content.res.AssetFileDescriptor d = lend(c)) { return d.getLength(); } catch (IOException e) { return 0; }
    }

    static void delete(File f) {
        File[] l = f.listFiles();
        if (l != null) for (File x : l) delete(x);
        f.delete();
    }
    static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] b = new byte[1 << 16];
        for (int n; (n = in.read(b)) > 0;) out.write(b, 0, n);
    }
    static void copy(Context c, Uri from, File to) throws IOException {
        try (InputStream in = c.getContentResolver().openInputStream(from); FileOutputStream out = new FileOutputStream(to)) {
            if (in == null) throw new FileNotFoundException(String.valueOf(from));
            copy(in, out);
        }
    }

    private static final String BUNDLED = "system.zip";

    /**
     * Unpacks the system files that an owner's own build of Vindu carries (tools/build-android.sh, SYSTEM=...). They are
     * unpacked again when another build brings others; files the user has chosen by hand are left alone.
     */
    static synchronized boolean unpackBundled(Context c) throws IOException {
        String mark;
        try (InputStream in = c.getAssets().open("system.id")) {
            byte[] b = new byte[80];
            int n = Math.max(in.read(b), 0);
            mark = new String(b, 0, n, "US-ASCII").trim();
        } catch (FileNotFoundException e) {
            return systemReady(c);  // a build without them
        }
        android.content.SharedPreferences p = c.getSharedPreferences("system", 0);
        String had = p.getString("bundled", "");
        if (system(c).exists() && (had.equals(mark) || had.isEmpty())) return true;
        if (c.getFilesDir().getUsableSpace() + system(c).length() < ROOM) {
            system(c).delete();
            p.edit().putString("packed", mark).remove("bundled").commit();
            return true;
        }
        if (!unpack(c, c.getAssets().open(BUNDLED))) return false;
        p.edit().putString("bundled", mark).remove("packed").commit();
        return true;
    }

    static boolean importSystem(Context c, Uri from) throws IOException {
        if (!unpack(c, c.getContentResolver().openInputStream(from))) return false;
        c.getSharedPreferences("system", 0).edit().remove("bundled").commit();
        return true;
    }

    /** The image out of a vindu-system.zip, which has nothing else in it. The one that is there stays until the new one is whole. */
    private static boolean unpack(Context c, InputStream raw) throws IOException {
        if (raw == null) throw new FileNotFoundException();
        File fresh = new File(c.getFilesDir(), "system.new");
        try (ZipInputStream z = new ZipInputStream(new java.io.BufferedInputStream(raw, 1 << 16))) {
            ZipEntry e = z.getNextEntry();
            if (e == null || !(e.getName().equals("system.img") || e.getName().startsWith("Windows/"))) return false;
            try (FileOutputStream file = new FileOutputStream(fresh); java.io.BufferedOutputStream out = new java.io.BufferedOutputStream(file, 1 << 18)) {
                if (e.getName().equals("system.img")) copy(z, out);  // as Vindu 0.0.10 and earlier had it
                else Image.write(z, e, out);
                out.flush();
                file.getFD().sync();
            }
            if (z.getNextEntry() != null) throw new IOException("more than an image");  // (that also checks the image's sum)
        } catch (IOException x) {
            fresh.delete();
            throw x;
        }
        if (!fresh.renameTo(system(c))) throw new IOException("the files cannot be put in place");
        delete(new File(c.getFilesDir(), "system"));  // where Vindu 0.0.3 and earlier had them
        return true;
    }
}
