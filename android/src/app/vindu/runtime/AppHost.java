package app.vindu.runtime;

import android.app.Activity;
import android.app.Application;
import android.content.Context;
import android.content.Intent;
import android.content.res.AssetFileDescriptor;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkInfo;
import android.net.NetworkRequest;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import app.vindu.R;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.List;
import java.util.Properties;

/**
 * Where a converted app's activity hands itself over to Vindu. It runs in the app's process, with the app's identity.
 *
 * The Windows program itself is a process of its own (libvindurun.so, 32-bit whatever the phone is): Windows' addresses are
 * all below 2 GB, where Android's runtime has things of its own. It reads Windows' files out of the one image that Vindu
 * keeps, the app's own out of this APK, and writes to this app's private folder.
 */
public final class AppHost implements SurfaceHolder.Callback, Application.ActivityLifecycleCallbacks {
    /** The shorter side of the picture that the program draws; Android stretches it to the screen. The processor draws it all. */
    private static final int SIDE = 720;
    private static AppHost running;  // an activity may be made anew while its program goes on

    private final Context vindu;
    private Activity activity;
    private FrameLayout top;
    private Screen screen;
    private int wide, high;  // the place for the picture, without a keyboard over it
    private View splash;
    private Show show;
    private long host;
    private float scale = 1;
    private boolean started;
    private boolean playsOn;  // a player of music, which is to be heard when it is not seen

    private AppHost(Context vindu) { this.vindu = vindu; }

    public static void attach(Activity a, Context vindu) {
        AppHost h = running;
        if (h == null) {
            running = h = new AppHost(vindu);
            a.getApplication().registerActivityLifecycleCallbacks(h);
        }
        h.show(a);
    }

    private void show(Activity a) {
        activity = a;
        a.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE | WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
        a.setVolumeControlStream(android.media.AudioManager.STREAM_MUSIC);
        top = new FrameLayout(a);
        top.setBackgroundColor(0xFF000000);
        final Screen s = screen = new Screen(a);
        s.getHolder().addCallback(this);
        top.addView(s, new FrameLayout.LayoutParams(wide == 0 ? -1 : wide, high == 0 ? -1 : high));
        if (host == 0 || splash != null) top.addView(splash = splash(a), new FrameLayout.LayoutParams(-1, -1));
        a.setContentView(top);
        s.requestFocus();
        // The window grows smaller for the keyboard; the picture does not, the app is told how much of it is covered.
        top.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                if (started) placed(r - l, b - t);
            }
        });
    }

    private void placed(int width, int height) {
        if (width <= 0 || height <= 0) return;
        if (width == wide && height <= high) {
            int covered = high - height;
            if (host != 0) Show.input(host, Show.KEYBOARD, 0, 0, covered > high / 8 ? Math.round(covered * scale) : 0, 0);
            return;
        }
        // The phone was turned, or the window made another.
        wide = width;
        high = height;
        final Screen s = screen;
        s.post(new Runnable() {
            @Override public void run() { s.setLayoutParams(new FrameLayout.LayoutParams(wide, high)); }
        });
        scale = Math.min(1, (float) SIDE / Math.min(width, height));
        if (host != 0) Show.input(host, Show.SIZE, dpi(width, height), side(width), side(height), 0);
    }
    private int side(int n) { return Math.round(n * scale / 2) * 2; }
    /** Windows' scale comes in steps, and its 100% is 96 points to an inch where Android's is 160 to a dp. */
    private int dpi(int width, int height) {
        float dp = Math.min(width, height) / activity.getResources().getDisplayMetrics().density;
        return Math.max(100, Math.round(Math.min(side(width), side(height)) / Math.min(dp, 480) * 4) * 25) * 96 / 100;
    }

    private View splash(Activity a) {
        LinearLayout l = new LinearLayout(a);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setGravity(Gravity.CENTER);
        l.setBackgroundColor(0xFF000000);
        ImageView i = new ImageView(a);
        i.setImageDrawable(a.getApplicationInfo().loadIcon(a.getPackageManager()));
        int side = (int) (96 * a.getResources().getDisplayMetrics().density);
        l.addView(i, side, side);
        TextView t = text(a, 16);
        t.setText(a.getApplicationInfo().loadLabel(a.getPackageManager()));
        l.addView(t);
        return l;
    }
    private static TextView text(Context c, int size) {
        TextView t = new TextView(c);
        int p = (int) (16 * c.getResources().getDisplayMetrics().density);
        t.setPadding(p, p, p, p);
        t.setTextSize(size);
        t.setTextColor(0xFFFFFFFF);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    // ---- the picture ----

    @Override public void surfaceCreated(SurfaceHolder h) {}
    @Override public void surfaceChanged(SurfaceHolder h, int format, int width, int height) {
        if (!started) {
            started = true;
            View v = (View) top.getChildAt(0);
            start(v.getWidth(), v.getHeight());
        }
        if (host != 0) Show.surface(host, h.getSurface());
    }
    @Override public void surfaceDestroyed(SurfaceHolder h) {
        if (host != 0) Show.surface(host, null);
    }

    private void start(int width, int height) {
        placed(width, height);
        final int w = side(width), h = side(height), dpi = dpi(width, height);
        new Thread("vindu") {
            @Override public void run() {
                int code;
                try {
                    code = program(w, h, dpi);
                } catch (Exception | LinkageError e) {
                    fail(e instanceof Plain ? e.getMessage() : e.toString(), null);
                    return;
                }
                ended(code);
            }
        }.start();
    }

    private static final class Plain extends IOException {  // with words for the owner of the phone
        Plain(String s) { super(s); }
    }

    private int program(int w, int h, int dpi) throws IOException {
        final Activity a = activity;
        if (Build.SUPPORTED_32_BIT_ABIS.length == 0) throw new Plain(vindu.getString(R.string.no32));
        Show.load(vindu, a);
        Properties p = new Properties();
        try (InputStream in = a.getAssets().open("vindu.properties")) {
            p.load(new InputStreamReader(in, "UTF-8"));
        }
        AssetFileDescriptor image;
        try {
            image = a.getContentResolver().openAssetFileDescriptor(Uri.parse("content://app.vindu.system/image"), "r");
        } catch (IOException | RuntimeException e) {
            image = null;
        }
        if (image == null) throw new Plain(vindu.getString(R.string.no_system));
        playsOn = playsInBackground(a);
        String full = p.getProperty("fullName"), home = "Programs/WindowsApps/" + full, apk = a.getApplicationInfo().sourceDir;
        File root = new File(a.getFilesDir(), "c");
        root.mkdirs();
        int fd = image.getParcelFileDescriptor().getFd();
        List<String> c = new ArrayList<>();
        c.add(vindu.getApplicationInfo().nativeLibraryDir + "/libvindurun.so");
        add(c, "--host", "3", "--screen", w + "x" + h + "@" + dpi, "--root", root.getPath(), "--packed", packed(a).getPath(), "--zip", "fd:" + fd + "@" + image.getStartOffset() + "," + image.getLength(), "", "",
                "--zip", apk, "assets/app/", home);
        add(c, "--zone", zone());
        File log = log(a);
        String asked = Show.asked();
        if (!asked.isEmpty()) {
            add(c, asked.split(" "));
            if (a.getExternalFilesDir(null) != null) log = new File(a.getExternalFilesDir(null), "vindu.log");
        }
        String exe = p.getProperty("executable", "").replace('/', '\\');
        add(c, "--package", full + "!" + p.getProperty("appId", "App") + "!" + p.getProperty("entryPoint", ""),
                "C:\\Programs\\WindowsApps\\" + full + "\\" + exe, "-ServerName:App.AppXvindu.mca");
        final long begun = android.os.SystemClock.uptimeMillis();
        show = new Show() {
            @Override void shown() {
                android.util.Log.i("Vindu", "the first picture after " + (android.os.SystemClock.uptimeMillis() - begun) + " ms");
                a.runOnUiThread(new Runnable() {
                    @Override public void run() {
                        if (splash != null) top.removeView(splash);
                        splash = null;
                    }
                });
            }
            @Override void told(final int what, final int n) {
                a.runOnUiThread(new Runnable() {
                    @Override public void run() {
                        if (what == 4) activity.moveTaskToBack(true);  // as on Windows 10 Mobile: the app stays where it is
                        else if (what == 5) screen.keyboard(n != 0);
                        else if (what == 6) screen.setKeepScreenOn(n != 0);
                    }
                });
            }
            @Override void keep(final long to, final int number, final boolean seal, final byte[] data) {
                new Thread("vault") {
                    @Override public void run() {
                        byte[] b = null;
                        try {
                            b = seal ? Keep.seal(a, data) : Keep.open(data);
                        } catch (Exception | LinkageError e) {  // (a key store says that it fails in many ways)
                            android.util.Log.w("Vindu", "passwords cannot be " + (seal ? "sealed" : "opened") + ": " + e);
                        }
                        Show.kept(to, number, b);
                        java.util.Arrays.fill(data, (byte) 0);
                        if (b != null) java.util.Arrays.fill(b, (byte) 0);
                    }
                }.start();
            }
        };
        final long started = Show.start(c.toArray(new String[0]), a.getFilesDir().getPath(), log.getPath(), new int[] {fd});
        image.close();
        if (started == 0) throw new Plain(vindu.getString(R.string.stopped));
        a.runOnUiThread(new Runnable() {
            @Override public void run() {
                host = started;
                watchNetwork();
                SurfaceHolder s = ((SurfaceView) top.getChildAt(0)).getHolder();
                if (s.getSurface().isValid()) Show.surface(host, s.getSurface());
            }
        });
        return show.run(started);
    }
    /** Tells the program, now and at every change, whether there is a network, whether it costs money and whether it is a mobile one. */
    private void watchNetwork() {
        final ConnectivityManager m = (ConnectivityManager) activity.getSystemService(Context.CONNECTIVITY_SERVICE);
        final Runnable look = new Runnable() {
            private int last = -1;
            private String had = "";
            @Override public void run() {
                NetworkInfo i = m.getActiveNetworkInfo();
                boolean there = i != null && i.isConnected();
                int now = there ? 4 | (m.isActiveNetworkMetered() ? 1 : 0) | (i.getType() == ConnectivityManager.TYPE_MOBILE ? 2 : 0) : 0;
                String has = "";
                if (there && Build.VERSION.SDK_INT >= 23) {
                    LinkProperties p = m.getLinkProperties(m.getActiveNetwork());
                    if (p != null) has = p.getLinkAddresses().toString();
                }
                if (now == last && has.equals(had)) return;
                last = now;
                had = has;
                if (host != 0) Show.input(host, Show.NETWORK, now, 0, 0, 0);
            }
        };
        ConnectivityManager.NetworkCallback c = new ConnectivityManager.NetworkCallback() {
            private void later() {  // (a network that is lost is the active one for a moment more)
                screen.removeCallbacks(look);
                screen.postDelayed(look, 150);
            }
            @Override public void onAvailable(Network n) { later(); }
            @Override public void onLost(Network n) { later(); }
            @Override public void onCapabilitiesChanged(Network n, NetworkCapabilities c) { later(); }
            @Override public void onLinkPropertiesChanged(Network n, LinkProperties p) { later(); }
        };
        try {
            look.run();
            if (Build.VERSION.SDK_INT >= 24) m.registerDefaultNetworkCallback(c);
            else m.registerNetworkCallback(new NetworkRequest.Builder().addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build(), c);
        } catch (SecurityException e) {
            // An app whose manifest does not ask for the internet has no word of it either.
        }
    }
    /** Whether the app's manifest says that it goes on playing behind others: by a capability of Windows 10, or by a task of 8.1's kind. */
    private static boolean playsInBackground(Context c) {
        StringBuilder s = new StringBuilder();
        try (InputStreamReader in = new InputStreamReader(c.getAssets().open("app/AppxManifest.xml"), "UTF-8")) {
            char[] b = new char[8192];
            for (int n; (n = in.read(b)) > 0 && s.length() < 1 << 20; ) s.append(b, 0, n);
        } catch (IOException e) {
            return false;
        }
        return s.indexOf("backgroundMediaPlayback") >= 0 || java.util.regex.Pattern.compile("Task\\s+Type=\"audio\"").matcher(s).find();
    }
    /**
     * Where the program keeps what it has unpacked out of Vindu's APK and the app's own; empty again after an update of either. Android may
     * empty it too, when it is short of room.
     */
    private File packed(Context a) throws IOException {
        File dir = new File(a.getCacheDir(), "packed"), of = new File(dir, "of");
        String now = new File(vindu.getApplicationInfo().sourceDir).lastModified() + " " + new File(a.getApplicationInfo().sourceDir).lastModified(), had = "";
        if (of.exists()) try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(of))) { had = String.valueOf(r.readLine()); }
        if (now.equals(had)) return dir;
        File[] old = dir.listFiles();
        if (old != null) for (File f : old) f.delete();
        dir.mkdirs();
        try (java.io.FileWriter w = new java.io.FileWriter(of)) { w.write(now + "\n"); }
        return dir;
    }
    /** The phone's time zone by Windows' name for it, and how many minutes it is east of Greenwich now. */
    private static String zone() {
        java.util.TimeZone z = java.util.TimeZone.getDefault();
        String name = null;
        if (Build.VERSION.SDK_INT >= 24) name = android.icu.util.TimeZone.getWindowsID(z.getID());
        return (name == null ? "" : name) + "," + z.getOffset(System.currentTimeMillis()) / 60000;
    }
    private static void add(List<String> l, String... s) { for (String x : s) l.add(x); }
    private static File log(Context c) { return new File(c.getFilesDir(), "vindu.log"); }

    // ---- the end ----

    private void ended(final int code) {
        if (code == 0) {
            activity.runOnUiThread(new Runnable() {
                @Override public void run() { leave(); }
            });
            return;
        }
        String s = "";
        try (RandomAccessFile f = new RandomAccessFile(log(activity), "r")) {
            byte[] b = new byte[(int) Math.min(f.length(), 60000)];
            f.seek(f.length() - b.length);
            f.readFully(b);
            s = new String(b, "UTF-8");
        } catch (IOException e) {
            s = e.toString();
        }
        fail(vindu.getString(R.string.stopped), "Vindu " + version() + ", " + activity.getPackageName() + ", " + Build.MODEL + ", Android "
                + Build.VERSION.RELEASE + ", code " + Integer.toHexString(code) + "\n\n" + s);
    }
    private String version() {
        try {
            return vindu.getPackageManager().getPackageInfo("app.vindu", 0).versionName;
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            return "?";
        }
    }
    private void leave() {
        running = null;
        activity.getApplication().unregisterActivityLifecycleCallbacks(this);
        if (Build.VERSION.SDK_INT >= 21) activity.finishAndRemoveTask(); else activity.finish();
        android.os.Process.killProcess(android.os.Process.myPid());
    }

    private void fail(final String why, final String report) {
        activity.runOnUiThread(new Runnable() {
            @Override public void run() {
                final Activity a = activity;
                LinearLayout l = new LinearLayout(a);
                l.setOrientation(LinearLayout.VERTICAL);
                l.setGravity(Gravity.CENTER);
                l.setBackgroundColor(0xFF000000);
                TextView t = text(a, 18);
                t.setText(a.getTitle() + "\n\n" + why);
                l.addView(t);
                if (report != null) {
                    Button b = new Button(a);
                    b.setText(vindu.getString(R.string.share));
                    b.setOnClickListener(new View.OnClickListener() {
                        @Override public void onClick(View v) {
                            a.startActivity(Intent.createChooser(new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, report),
                                    vindu.getString(R.string.share)));
                        }
                    });
                    l.addView(b, new LinearLayout.LayoutParams(-2, -2));
                }
                ScrollView s = new ScrollView(a);
                s.setFillViewport(true);
                s.addView(l);
                top.addView(s, new FrameLayout.LayoutParams(-1, -1));
            }
        });
    }

    // ---- touches and keys ----

    private final class Screen extends SurfaceView {
        Screen(Context c) {
            super(c);
            setFocusable(true);
            setFocusableInTouchMode(true);
        }
        @Override public boolean onTouchEvent(MotionEvent e) {
            if (host == 0) return true;
            int i = e.getActionIndex(), time = (int) e.getEventTime();
            switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN: finger(Show.DOWN, e, i, time); break;
            case MotionEvent.ACTION_MOVE: for (i = 0; i < e.getPointerCount(); i++) finger(Show.MOVE, e, i, time); break;
            case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP: finger(Show.UP, e, i, time); break;
            case MotionEvent.ACTION_CANCEL: for (i = 0; i < e.getPointerCount(); i++) finger(Show.UP, e, i, time); break;
            }
            return true;
        }
        private void finger(int kind, MotionEvent e, int i, int time) {
            Show.input(host, kind, e.getPointerId(i), Math.round(e.getX(i) * scale), Math.round(e.getY(i) * scale), time);
        }
        private boolean typing;
        void keyboard(boolean on) {
            InputMethodManager m = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
            typing = on;
            if (on) {
                requestFocus();
                m.restartInput(this);
                m.showSoftInput(this, 0);
            } else {
                m.hideSoftInputFromWindow(getWindowToken(), 0);
            }
        }
        @Override public boolean onCheckIsTextEditor() { return typing; }
        @Override public InputConnection onCreateInputConnection(EditorInfo i) {
            if (!typing) return null;
            i.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            i.imeOptions = EditorInfo.IME_ACTION_NONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
            return new BaseInputConnection(this, false) {
                private String now = "";  // the word that the keyboard is still making; the app has it already
                private void put(CharSequence s, boolean over) {
                    String next = s.toString();
                    int same = 0;
                    while (same < Math.min(now.length(), next.length()) && now.charAt(same) == next.charAt(same)) same++;
                    for (int n = same; n < now.length(); n++) key(8);
                    text(next.substring(same));
                    now = over ? "" : next;
                }
                @Override public boolean commitText(CharSequence s, int cursor) { put(s, true); return true; }
                @Override public boolean setComposingText(CharSequence s, int cursor) { put(s, false); return true; }
                @Override public boolean finishComposingText() { now = ""; return true; }
                @Override public boolean deleteSurroundingText(int before, int after) {
                    for (int n = 0; n < before; n++) key(8);
                    for (int n = 0; n < after; n++) key(46);
                    return true;
                }
            };
        }
        private void text(String s) {
            for (int i = 0; i < s.length(); i++)
                if (s.charAt(i) == '\n') key(13);
                else if (host != 0) Show.input(host, Show.CHAR, s.charAt(i), 0, 0, 0);
        }
        private void key(int vk) {
            if (host == 0) return;
            Show.input(host, Show.KEY_DOWN, vk, 0, 0, 0);
            Show.input(host, Show.KEY_UP, vk, 0, 0, 0);
        }
        private int windows(int code) {  // Windows' number of a key that gives no character
            switch (code) {
            case KeyEvent.KEYCODE_DEL: return 8;
            case KeyEvent.KEYCODE_TAB: return 9;
            case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_NUMPAD_ENTER: return 13;
            case KeyEvent.KEYCODE_ESCAPE: return 27;
            case KeyEvent.KEYCODE_PAGE_UP: return 33;
            case KeyEvent.KEYCODE_PAGE_DOWN: return 34;
            case KeyEvent.KEYCODE_MOVE_END: return 35;
            case KeyEvent.KEYCODE_MOVE_HOME: return 36;
            case KeyEvent.KEYCODE_DPAD_LEFT: return 37;
            case KeyEvent.KEYCODE_DPAD_UP: return 38;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return 39;
            case KeyEvent.KEYCODE_DPAD_DOWN: return 40;
            case KeyEvent.KEYCODE_FORWARD_DEL: return 46;
            }
            return 0;
        }
        @Override public boolean onKeyDown(int code, KeyEvent e) {
            if (code == KeyEvent.KEYCODE_BACK) return true;
            int c = e.getUnicodeChar(), vk = windows(code);
            if (host == 0 || (c == 0 && vk == 0)) return super.onKeyDown(code, e);
            Show.input(host, vk != 0 ? Show.KEY_DOWN : Show.CHAR, vk != 0 ? vk : c, 0, 0, (int) e.getEventTime());
            return true;
        }
        @Override public boolean onKeyUp(int code, KeyEvent e) {
            if (host != 0 && windows(code) != 0) {
                Show.input(host, Show.KEY_UP, windows(code), 0, 0, (int) e.getEventTime());
                return true;
            }
            if (code != KeyEvent.KEYCODE_BACK) return super.onKeyUp(code, e);
            if (host == 0 || splash != null) leave();
            else Show.input(host, Show.BACK, 0, 0, 0, (int) e.getEventTime());
            return true;
        }
    }

    // ---- the activity's life ----

    // (Not at a pause: a question over it, or another app beside it, leaves the program to be seen.)
    @Override public void onActivityStopped(Activity a) {
        if (a != activity || host == 0) return;
        Show.input(host, Show.PAUSE, 0, 0, 0, 0);
        if (!playsOn) Show.quiet(host, true);
    }
    @Override public void onActivityStarted(Activity a) {
        if (a != activity || host == 0) return;
        Show.quiet(host, false);
        Show.input(host, Show.RESUME, 0, 0, 0, 0);
    }
    @Override public void onActivityDestroyed(Activity a) {
        if (a == activity && a.isFinishing()) leave();
    }
    @Override public void onActivityCreated(Activity a, Bundle b) {}
    @Override public void onActivityResumed(Activity a) {}
    @Override public void onActivityPaused(Activity a) {}
    @Override public void onActivitySaveInstanceState(Activity a, Bundle b) {}
}
