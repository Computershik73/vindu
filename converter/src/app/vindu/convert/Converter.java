package app.vindu.convert;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Makes an Android app of a Windows one: its own package, name, icon, permissions and links, the Windows files as they
 * are, and a stub that asks Vindu to run them. The same code works on the phone and on a PC.
 */
public final class Converter {
    /** What makes pictures: android.graphics on a phone, AWT on a PC. */
    public interface Painter {
        /** The logo in the middle of a square of that colour; whole: over all of it, for a logo with a plate of its own. */
        byte[] icon(byte[] png, int argb, int size) throws IOException;
    }
    public interface Progress { void at(long done, long total); }

    public static final class Options {
        /** The kind of process that Android makes for the app: the phone's own first one. The Windows program in it is another process. */
        public String abi = "armeabi-v7a";
        /** Leaves the app's files packed: the APK is smaller, and the first start of the app longer. */
        public boolean packed;
        public String language = "en";
        public byte[] stubDex, stubLibrary;
        public Painter painter;
        public Progress progress;
        public int targetSdk = 33;
    }

    public static final class Result {
        public String packageName, label, version, windowsName;
        public int versionCode;
        public boolean labelIsGuess;
        public final Set<String> unknownCapabilities = new LinkedHashSet<>();
    }

    private static final int THEME = 0x01010000, LABEL = 0x01010001, ICON = 0x01010002, NAME = 0x01010003, EXPORTED = 0x01010010,
            LAUNCH_MODE = 0x0101001d, CONFIG_CHANGES = 0x0101001f, SCHEME = 0x01010027, MIN_SDK = 0x0101020c, VERSION_CODE = 0x0101021b,
            VERSION_NAME = 0x0101021c, SOFT_INPUT = 0x0101022b, TARGET_SDK = 0x01010270, MAX_SDK = 0x01010271, ALLOW_BACKUP = 0x01010280,
            REQUIRED = 0x0101028e, RESIZEABLE = 0x010104f6, DRAWABLE = 0x01010199;

    private static final Map<String, String> PERMISSIONS = new LinkedHashMap<>();
    static {
        String net = "INTERNET ACCESS_NETWORK_STATE ACCESS_WIFI_STATE", media = "READ_MEDIA_IMAGES READ_EXTERNAL_STORAGE:32 WRITE_EXTERNAL_STORAGE:29";
        PERMISSIONS.put("internetclient", net);
        PERMISSIONS.put("internetclientserver", net);
        PERMISSIONS.put("privatenetworkclientserver", net + " CHANGE_WIFI_MULTICAST_STATE");
        PERMISSIONS.put("pictureslibrary", media);
        PERMISSIONS.put("videoslibrary", media.replace("IMAGES", "VIDEO"));
        PERMISSIONS.put("musiclibrary", media.replace("IMAGES", "AUDIO"));
        PERMISSIONS.put("documentslibrary", "READ_EXTERNAL_STORAGE:32 WRITE_EXTERNAL_STORAGE:29");
        PERMISSIONS.put("removablestorage", "READ_EXTERNAL_STORAGE:32 WRITE_EXTERNAL_STORAGE:29");
        PERMISSIONS.put("webcam", "CAMERA");
        PERMISSIONS.put("microphone", "RECORD_AUDIO MODIFY_AUDIO_SETTINGS");
        PERMISSIONS.put("location", "ACCESS_COARSE_LOCATION ACCESS_FINE_LOCATION");
        PERMISSIONS.put("contacts", "READ_CONTACTS WRITE_CONTACTS");
        PERMISSIONS.put("appointments", "READ_CALENDAR WRITE_CALENDAR");
        PERMISSIONS.put("proximity", "NFC");
        PERMISSIONS.put("bluetooth", "BLUETOOTH:30 BLUETOOTH_ADMIN:30 BLUETOOTH_CONNECT BLUETOOTH_SCAN");
        PERMISSIONS.put("phonecall", "CALL_PHONE");
        PERMISSIONS.put("backgroundmediaplayback", "FOREGROUND_SERVICE");
        PERMISSIONS.put("voipcall", "FOREGROUND_SERVICE");
    }

    private Converter() {}

    public static Result convert(File appx, File apk, File keyStore, File tmp, Options o) throws IOException, GeneralSecurityException {
        try (AppxPackage p = AppxPackage.open(appx, tmp, o.language)) {
            return convert(p, apk, keyStore, o);
        }
    }

    static Result convert(AppxPackage p, File apk, File keyStore, Options o) throws IOException, GeneralSecurityException {
        if (p.appId.isEmpty()) throw new AppxPackage.Unusable("library", "This package is a library for other apps, not an app.");
        if (!p.arch.equals("arm") && !p.arch.equals("neutral"))
            throw new AppxPackage.Unusable("processor", "This package is for " + p.arch + ". The one for Windows 10 Mobile (ARM) is needed.");
        Result r = new Result();
        r.windowsName = p.fullName();
        r.packageName = packageName(p);
        r.version = p.version;
        r.versionCode = versionCode(p.version);

        Res.Table table = new Res.Table(r.packageName);
        labels(p, table, r);
        int label = table.id("string", "app_name");
        int color = color(p.background);
        byte[] logo = logo(p);
        byte[] icon = logo == null ? null : o.painter == null ? logo : o.painter.icon(logo, color, 192);
        int iconId = 0;
        byte[] adaptive = null, front = null;
        if (icon != null) {
            iconId = table.put("mipmap", "icon", "480dpi", Res.STRING, "res/icon.png");
            if (o.painter != null) {  // Android 8 and later cut the icon to their own shape: the colour under the logo
                front = o.painter.icon(logo, 0, 432);
                int c = table.put("color", "icon_background", "", Res.COLOR, color);
                int f = table.put("drawable", "icon_front", "480dpi", Res.STRING, "res/front.png");
                table.put("mipmap", "icon", "anydpi-v26", Res.STRING, "res/icon.xml");
                Res.Element x = new Res.Element("adaptive-icon");
                x.child("background").ref(DRAWABLE, "drawable", c);
                x.child("foreground").ref(DRAWABLE, "drawable", f);
                adaptive = Res.xml(x);
            }
        }

        long total = 0, done = 0;
        for (Zip.Entry e : p.files.values()) total += e.size;
        for (AppxPackage q : p.resources.values()) for (Zip.Entry e : q.files.values()) total += e.size;
        File part = new File(apk.getPath() + ".part");
        boolean whole = false;
        try (ApkWriter w = new ApkWriter(part)) {
            w.add("AndroidManifest.xml", manifest(p, r, o, label, iconId), true);
            w.add("resources.arsc", table.build(), false);  // Android 11 and later map it: neither packed nor unaligned
            if (icon != null) w.add("res/icon.png", icon, false);
            if (adaptive != null) {
                w.add("res/front.png", front, false);
                w.add("res/icon.xml", adaptive, true);
            }
            if (o.stubDex != null) w.add("classes.dex", o.stubDex, true);
            if (o.stubLibrary != null) w.add("lib/" + o.abi + "/libvindustub.so", o.stubLibrary, true);
            w.add("assets/vindu.properties", properties(p, o), true);
            done = copy(w, "assets/app/", p, done, total, o);
            for (Map.Entry<String, AppxPackage> q : p.resources.entrySet())
                done = copy(w, "assets/res/" + q.getKey() + "/", q.getValue(), done, total, o);
            w.finish(ApkSigner.open(keyStore));
            whole = true;
        } finally {
            if (!whole) part.delete();
        }
        if (apk.exists() && !apk.delete() || !part.renameTo(apk)) throw new IOException("The app cannot be written to " + apk);
        return r;
    }

    private static long copy(ApkWriter w, String prefix, AppxPackage p, long done, long total, Options o) throws IOException {
        for (Map.Entry<String, Zip.Entry> f : p.files.entrySet()) {
            Zip.Entry e = f.getValue();
            boolean packed = o.packed && e.method == 8 && e.packed < e.size;
            try (InputStream in = packed ? p.raw(e) : p.stream(e)) {
                if (packed) w.pack(prefix + f.getKey(), in, e.packed, e.size, e.crc);
                else w.store(prefix + f.getKey(), in, e.size, e.crc);
            }
            done += e.size;
            if (o.progress != null) o.progress.at(done, total);
        }
        return done;
    }

    /** One Android package per Windows family, so that two publishers' apps of one name stay two apps. */
    static String packageName(AppxPackage p) {
        StringBuilder s = new StringBuilder("app.vindu.a");
        for (String part : p.name.toLowerCase(Locale.ROOT).split("\\.")) {
            String q = part.replaceAll("[^a-z0-9_]", "_");
            if (q.isEmpty()) continue;
            s.append('.');
            if (!Character.isLetter(q.charAt(0))) s.append('n');
            s.append(q);
        }
        return s.append(".p").append(p.publisherId()).toString();
    }

    /** a.b.c.d as one growing number: seven bits, eight and sixteen; the revision is left out, as the Store keeps it 0. */
    static int versionCode(String v) {
        String[] s = v.split("\\.");
        int[] limit = {127, 255, 65535};
        int code = 0;
        for (int i = 0; i < 3; i++) {
            int n = 0;
            try {
                n = i < s.length ? Integer.parseInt(s[i].trim()) : 0;
            } catch (NumberFormatException e) {
                // a version that is none counts as 0
            }
            code = code << (i == 0 ? 0 : i == 1 ? 8 : 16) | Math.min(Math.max(n, 0), limit[i]);
        }
        return Math.max(code, 1);
    }

    private static void labels(AppxPackage p, Res.Table t, Result r) throws IOException {
        String d = p.displayName;
        if (d.toLowerCase(Locale.ROOT).startsWith("ms-resource:")) {
            Map<String, String> texts = new LinkedHashMap<>();
            Pri[] main = new Pri[1];
            Pri.texts(p.bytes("resources.pri"), d, texts, main);
            for (AppxPackage q : p.resources.values()) Pri.texts(q.bytes("resources.pri"), d, texts, main);
            d = null;
            for (String l : new String[] {"", "en-us", "en"}) if (d == null) d = texts.get(l);
            for (Map.Entry<String, String> e : texts.entrySet()) {
                if (d == null) d = e.getValue();
                if (e.getKey().matches("[a-z]{2}(-[a-z]{2})?")) t.put("string", "app_name", e.getKey(), Res.STRING, e.getValue());
            }
            if (d == null) {  // the last word of the package's name, if it is a word
                String n = p.name.substring(p.name.lastIndexOf('.') + 1);
                d = n.isEmpty() ? p.name : n;
                r.labelIsGuess = true;
            }
        }
        if (d.isEmpty()) {
            d = p.name;
            r.labelIsGuess = true;
        }
        t.put("string", "app_name", "", Res.STRING, d);
        r.label = d;
    }

    private static byte[] logo(AppxPackage p) throws IOException {
        for (String l : p.logos) {
            byte[] best = null;
            String at = p.picture(l);
            if (at != null) best = p.bytes(at);
            for (AppxPackage q : p.resources.values()) {
                String s = q.picture(l);
                byte[] b = s == null ? null : q.bytes(s);
                if (b != null && (best == null || width(b) > width(best))) best = b;
            }
            if (best != null && width(best) > 0) return best;
        }
        return null;
    }
    static int width(byte[] png) {
        return png.length > 24 && (png[0] & 255) == 0x89 && png[1] == 'P' ? (png[18] & 255) << 8 | png[19] & 255 : 0;
    }

    static int color(String c) {
        if (c.matches("#[0-9a-fA-F]{6}")) return 0xFF000000 | Integer.parseInt(c.substring(1), 16);
        switch (c.toLowerCase(Locale.ROOT)) {
        case "black": return 0xFF000000;
        case "white": return 0xFFFFFFFF;
        case "red": return 0xFFFF0000;
        case "green": return 0xFF008000;
        case "blue": return 0xFF0000FF;
        case "orange": return 0xFFFFA500;
        case "gray": return 0xFF808080;
        case "purple": return 0xFF800080;
        }
        return 0xFF0078D7;  // "transparent" is the user's accent colour on a phone; this is its first one
    }

    private static byte[] properties(AppxPackage p, Options o) {
        StringBuilder s = new StringBuilder("format=1\n");
        String[][] v = {{"family", p.family()}, {"fullName", p.fullName()}, {"publisher", p.publisher}, {"version", p.version}, {"arch", p.arch},
                {"appId", p.appId}, {"executable", p.executable}, {"entryPoint", p.entryPoint}, {"startPage", p.startPage},
                {"windows", p.windows10 ? "10" : "8.1"}, {"minVersion", p.minVersion}, {"abi", o.abi}};
        for (String[] e : v) s.append(e[0]).append('=').append(e[1].replace('\n', ' ')).append('\n');
        for (String d : p.dependencies) s.append("dependency=").append(d).append('\n');
        for (String q : p.resources.keySet()) s.append("resource=").append(q).append('\n');
        return s.toString().getBytes(StandardCharsets.UTF_8);
    }

    private static byte[] manifest(AppxPackage p, Result r, Options o, int label, int icon) {
        Res.Element m = new Res.Element("manifest");
        m.num(VERSION_CODE, "versionCode", r.versionCode).text(VERSION_NAME, "versionName", p.version.isEmpty() ? "1.0" : p.version)
                .plain("package", r.packageName);
        m.child("uses-sdk").num(MIN_SDK, "minSdkVersion", 21).num(TARGET_SDK, "targetSdkVersion", o.targetSdk);
        m.child("queries").child("package").text(NAME, "name", "app.vindu");
        Map<String, Integer> permissions = new LinkedHashMap<>();
        permissions.put("POST_NOTIFICATIONS", 0);
        permissions.put("VIBRATE", 0);
        permissions.put("WAKE_LOCK", 0);
        for (String c : p.capabilities) {
            String a = PERMISSIONS.get(c.toLowerCase(Locale.ROOT));
            if (a == null) {
                r.unknownCapabilities.add(c);
                continue;
            }
            for (String q : a.split(" ")) {
                String[] s = q.split(":");
                permissions.put(s[0], s.length > 1 ? Integer.parseInt(s[1]) : 0);
            }
        }
        for (Map.Entry<String, Integer> e : permissions.entrySet()) {
            Res.Element q = m.child("uses-permission").text(NAME, "name", "android.permission." + e.getKey());
            if (e.getValue() != 0) q.num(MAX_SDK, "maxSdkVersion", e.getValue());
        }
        for (String f : new String[] {"camera", "microphone", "location", "touchscreen", "nfc", "bluetooth", "telephony", "wifi"})
            m.child("uses-feature").text(NAME, "name", "android.hardware." + f).bool(REQUIRED, "required", false);
        Res.Element a = m.child("application").ref(LABEL, "label", label).bool(ALLOW_BACKUP, "allowBackup", false)
                .bool(RESIZEABLE, "resizeableActivity", true).ref(THEME, "theme", 0x0103022e);
        if (icon != 0) a.ref(ICON, "icon", icon);
        Res.Element v = a.child("activity").text(NAME, "name", "app.vindu.stub.AppActivity").bool(EXPORTED, "exported", true)
                .num(LAUNCH_MODE, "launchMode", 2).hex(CONFIG_CHANGES, "configChanges", 0x40003FFC).hex(SOFT_INPUT, "windowSoftInputMode", 0x10);
        Res.Element f = v.child("intent-filter");
        f.child("action").text(NAME, "name", "android.intent.action.MAIN");
        f.child("category").text(NAME, "name", "android.intent.category.LAUNCHER");
        v.child("intent-filter").child("action").text(NAME, "name", "app.vindu.APP");  // how Vindu finds its own on Android 11 and later
        for (String s : p.protocols) {
            if (!s.matches("[a-z][a-z0-9+.-]*")) continue;
            f = v.child("intent-filter");
            f.child("action").text(NAME, "name", "android.intent.action.VIEW");
            f.child("category").text(NAME, "name", "android.intent.category.DEFAULT");
            f.child("category").text(NAME, "name", "android.intent.category.BROWSABLE");
            f.child("data").text(SCHEME, "scheme", s);
        }
        return Res.xml(m);
    }
}
