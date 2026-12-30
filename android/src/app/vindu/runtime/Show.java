package app.vindu.runtime;

import android.content.Context;
import android.view.Surface;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipFile;

/** android/jni/show.c: a program on Vindu's NT layer, its pictures and its touches. */
abstract class Show {
    /**
     * The library, of the kind that this process is. Android unpacks Vindu's of the phone's own kind alone, and an app made by Vindu 0.0.7 or before it
     * is a 32-bit one on a 64-bit phone: that one takes its library out of Vindu's APK.
     */
    static void load(Context vindu, Context app) throws IOException {
        File own = new File(vindu.getApplicationInfo().nativeLibraryDir, "libvindushow.so");
        try {
            System.load(own.getPath());
            return;
        } catch (UnsatisfiedLinkError e) {
            // of the other kind
        }
        UnsatisfiedLinkError why = null;
        for (String abi : new String[] {"armeabi-v7a", "arm64-v8a"}) {
            File to = new File(app.getDir("lib", Context.MODE_PRIVATE), abi + "-vindushow.so");
            try (ZipFile z = new ZipFile(vindu.getApplicationInfo().sourceDir); InputStream in = z.getInputStream(z.getEntry("lib/" + abi + "/libvindushow.so"))) {
                to.delete();
                try (OutputStream out = new FileOutputStream(to)) {
                    byte[] b = new byte[65536];
                    for (int n; (n = in.read(b)) > 0; ) out.write(b, 0, n);
                }
            }
            to.setReadOnly();  // (new Androids load nothing that could still be written to)
            try {
                System.load(to.getPath());
                return;
            } catch (UnsatisfiedLinkError e) {
                why = e;
            }
        }
        throw new IOException(String.valueOf(why));
    }

    static final int DOWN = 1, MOVE = 2, UP = 3, KEY_DOWN = 4, KEY_UP = 5, CHAR = 6, SIZE = 7, BACK = 8, PAUSE = 9, RESUME = 10, KEYBOARD = 11, NETWORK = 12;

    static native long start(String[] command, String folder, String log, int[] fds);
    native int run(long host);
    static native void surface(long host, Surface s);
    static native void input(long host, int kind, int id, int x, int y, int time);
    static native void quiet(long host, boolean on);
    static native void stop(long host);
    static native String asked();
    /** The answer to keep(): what was asked for, or null when it cannot be done. */
    static native void kept(long host, int number, byte[] data);

    /** The first picture is there. On the thread of run(). */
    abstract void shown();
    /** 4: Back was pressed and the app wants nothing of it. 5: it wants the keyboard (a = 1) or no more (0). 6: the screen is to stay on, or may go off. */
    abstract void told(int what, int a);
    /** An app's passwords are to be sealed, or opened again; the answer goes to kept(). On the thread of run(), which is not to wait. */
    abstract void keep(long host, int number, boolean seal, byte[] data);
}
