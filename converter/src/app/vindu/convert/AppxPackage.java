package app.vindu.convert;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import javax.xml.parsers.DocumentBuilderFactory;
import org.w3c.dom.Element;
import org.w3c.dom.Node;
import org.w3c.dom.NodeList;

/** An .appx or .appxbundle: what its manifest says and the files it is made of. */
public final class AppxPackage implements Closeable {
    /** Said to the user as it is: a package that cannot be made an app of, and why. */
    public static final class Unusable extends IOException {
        /** For a text in the user's language: "xap", "encrypted", "other", "library", "processor", "damaged", or null. */
        public final String kind;
        public Unusable(String why) { this(null, why); }
        public Unusable(String kind, String why) {
            super(why);
            this.kind = kind;
        }
    }

    public String name = "", publisher = "", version = "", arch = "neutral", displayName = "", publisherName = "", minVersion = "";
    public String appId = "", executable = "", entryPoint = "", startPage = "", background = "";
    public boolean windows10;
    public final List<String> logos = new ArrayList<>();
    public final Set<String> capabilities = new LinkedHashSet<>(), protocols = new LinkedHashSet<>(), dependencies = new LinkedHashSet<>();
    final Map<String, Zip.Entry> files = new LinkedHashMap<>();  // by path with /, as the app names it
    private final Map<String, String> byLower = new LinkedHashMap<>();
    private final Zip zip;
    private final File temporary;
    private Zip bundle;
    /** The bundle's packages with pictures of a scale or with a language's texts, by name. */
    final Map<String, AppxPackage> resources = new LinkedHashMap<>();

    public static AppxPackage open(File f, File tmp, String language) throws IOException {
        byte[] head = new byte[4];
        try (InputStream in = new FileInputStream(f)) {
            if (in.read(head) < 4) throw new Unusable("The file is empty.");
        }
        String magic = new String(head, StandardCharsets.ISO_8859_1);
        if (magic.startsWith("EX")) throw new Unusable("encrypted", "This package is encrypted by the Store (.eappx). Only a decrypted one can be opened.");
        if (!magic.startsWith("PK")) throw new Unusable("other", "This is not a Windows app package.");
        Zip z = new Zip(f);
        boolean keep = false;
        try {
            if (find(z, "AppxMetadata/AppxBundleManifest.xml") == null) {
                if (find(z, "AppxManifest.xml") == null)
                    throw new Unusable(find(z, "WMAppManifest.xml") != null ? "xap" : "other", find(z, "WMAppManifest.xml") != null
                            ? "This is an app for Windows Phone 7 or 8 (.xap). Vindu cannot run these yet." : "There is no app manifest in the package.");
                keep = true;
                return new AppxPackage(z, null);
            }
            AppxPackage p = fromBundle(z, tmp, language);
            p.bundle = z;  // its packages are read where they lie in it
            keep = true;
            return p;
        } finally {
            if (!keep) z.close();
        }
    }

    private static AppxPackage fromBundle(Zip z, File tmp, String language) throws IOException {
        Element root = parse(read(z, find(z, "AppxMetadata/AppxBundleManifest.xml")));
        String app = null, appArch = null;
        List<String> others = new ArrayList<>();
        Map<String, String> languages = new LinkedHashMap<>();
        String scale = null;
        int best = 0;
        for (Element p : all(root, "Package")) {
            String file = p.getAttribute("FileName"), a = p.getAttribute("Architecture").toLowerCase(Locale.ROOT);
            if (p.getAttribute("Type").equalsIgnoreCase("application")) {
                others.add(a.isEmpty() ? "neutral" : a);
                if (a.equals("arm") || (a.equals("neutral") || a.isEmpty()) && !"arm".equals(appArch)) {
                    app = file;
                    appArch = a.isEmpty() ? "neutral" : a;
                }
                continue;
            }
            for (Element r : all(p, "Resource")) {
                String l = r.getAttribute("Language").toLowerCase(Locale.ROOT), s = r.getAttribute("Scale");
                if (!l.isEmpty()) languages.put(l, file);
                // the sharpest pictures up to those a phone's screen shows
                if (!s.isEmpty() && Integer.parseInt(s) > best && Integer.parseInt(s) <= 400) {
                    best = Integer.parseInt(s);
                    scale = file;
                }
            }
        }
        if (app == null) throw new Unusable("processor", "The package is for " + others + " only. Windows 10 Mobile's processor, ARM, is not among them.");
        AppxPackage p = nested(z, app, tmp);
        try {
            Set<String> take = new LinkedHashSet<>();
            if (scale != null) take.add(scale);
            String lang = language == null ? "" : language.toLowerCase(Locale.ROOT);
            for (Map.Entry<String, String> e : languages.entrySet()) {
                String l = e.getKey();
                if (!lang.isEmpty() && l.split("-")[0].equals(lang.split("-")[0]) || l.startsWith("en")) take.add(e.getValue());
            }
            for (String r : take) p.resources.put(r.replaceAll("(?i)\\.appx$", ""), nested(z, r, tmp));
        } catch (IOException | RuntimeException e) {
            p.close();
            throw e;
        }
        return p;
    }

    private static AppxPackage nested(Zip z, String file, File tmp) throws IOException {
        Zip.Entry e = find(z, file);
        if (e == null) throw new Unusable("The bundle names " + file + ", which is not in it.");
        Zip stored = z.inside(e);
        if (stored != null) return new AppxPackage(stored, null);
        File t = File.createTempFile("appx", ".tmp", tmp);
        try {
            try (InputStream in = z.open(e); FileOutputStream out = new FileOutputStream(t)) {
                byte[] b = new byte[1 << 16];
                for (int n; (n = in.read(b)) > 0;) out.write(b, 0, n);
            }
            return new AppxPackage(new Zip(t), t);
        } catch (IOException | RuntimeException x) {
            t.delete();
            throw x;
        }
    }

    /** An entry by its name, which the ZIP may have escaped ("My%20App.appx"). */
    private static Zip.Entry find(Zip z, String name) {
        for (Zip.Entry e : z.entries) if (e.name.equalsIgnoreCase(name) || unescape(e.name).replace('\\', '/').equalsIgnoreCase(name)) return e;
        return null;
    }

    private AppxPackage(Zip z, File temporary) throws IOException {
        zip = z;
        this.temporary = temporary;
        for (Zip.Entry e : z.entries) {
            if (e.name.endsWith("/")) continue;
            String n = unescape(e.name).replace('\\', '/');
            if (n.equals("[Content_Types].xml")) continue;
            if (n.startsWith("/") || ("/" + n + "/").contains("/../") || n.indexOf('\0') >= 0) throw new Unusable("The package has a file with an impossible name.");
            if (byLower.put(n.toLowerCase(Locale.ROOT), n) == null) files.put(n, e);
        }
        Zip.Entry m = files.get(byLower.get("appxmanifest.xml"));
        if (m == null) throw new Unusable("There is no app manifest in the package.");
        manifest(parse(read(z, m)));
    }

    private void manifest(Element root) throws IOException {
        Element id = first(root, "Identity");
        if (id == null) throw new Unusable("The app manifest has no identity.");
        name = id.getAttribute("Name");
        publisher = id.getAttribute("Publisher");
        version = id.getAttribute("Version");
        if (!id.getAttribute("ProcessorArchitecture").isEmpty()) arch = id.getAttribute("ProcessorArchitecture").toLowerCase(Locale.ROOT);
        Element p = first(root, "Properties");
        if (p != null) {
            displayName = text(first(p, "DisplayName"));
            publisherName = text(first(p, "PublisherDisplayName"));
            logo(text(first(p, "Logo")));
        }
        for (Element f : all(root, "TargetDeviceFamily")) {
            windows10 = true;
            minVersion = f.getAttribute("MinVersion");
        }
        if (minVersion.isEmpty()) minVersion = text(first(root, "OSMinVersion"));
        for (Element d : all(root, "PackageDependency")) dependencies.add(d.getAttribute("Name"));
        Element caps = first(root, "Capabilities");
        if (caps != null)
            for (Node n = caps.getFirstChild(); n != null; n = n.getNextSibling())
                if (n instanceof Element) capabilities.add(((Element) n).getAttribute("Name"));
        Element app = first(root, "Application");
        if (app == null) return;  // a framework or a resource package
        appId = app.getAttribute("Id");
        executable = app.getAttribute("Executable").replace('/', '\\');
        entryPoint = app.getAttribute("EntryPoint");
        startPage = app.getAttribute("StartPage");
        Element v = first(app, "VisualElements");
        if (v != null) {
            if (!v.getAttribute("DisplayName").isEmpty()) displayName = v.getAttribute("DisplayName");
            background = v.getAttribute("BackgroundColor");
            List<String> own = new ArrayList<>(logos);
            logos.clear();
            for (String a : new String[] {"Square44x44Logo", "Square30x30Logo", "SmallLogo"}) logo(v.getAttribute(a));
            for (String a : new String[] {"Square150x150Logo", "Logo"}) logo(v.getAttribute(a));
            logos.addAll(own);
        }
        for (Element x : all(app, "Protocol")) if (!x.getAttribute("Name").isEmpty()) protocols.add(x.getAttribute("Name").toLowerCase(Locale.ROOT));
    }

    private void logo(String path) { if (path != null && !path.isEmpty()) logos.add(path.replace('\\', '/')); }

    /**
     * The best picture there is under a name of the manifest: Assets/Logo.png stands for Assets/Logo.scale-200.png,
     * Assets/scale-200/Logo.png and so on, as the resource system of Windows picks them.
     */
    String picture(String path) {
        int slash = path.lastIndexOf('/'), dot = path.lastIndexOf('.');
        if (dot < slash) return null;
        String dir = path.substring(0, slash + 1).toLowerCase(Locale.ROOT), stem = path.substring(slash + 1, dot).toLowerCase(Locale.ROOT),
                ext = path.substring(dot).toLowerCase(Locale.ROOT), best = null;
        int bestScore = -1;
        for (Map.Entry<String, String> e : byLower.entrySet()) {
            String n = e.getKey();
            if (!n.startsWith(dir) || !n.endsWith(ext)) continue;
            String rest = n.substring(dir.length(), n.length() - ext.length());
            int s = rest.lastIndexOf('/');
            String file = rest.substring(s + 1), q = s < 0 ? "" : rest.substring(0, s);
            if (!file.equals(stem) && !file.startsWith(stem + ".")) continue;
            q = (q + "_" + file.substring(stem.length())).replace('.', '_').replace('/', '_');
            int score = 100;
            boolean fits = true;
            for (String x : q.split("_")) {
                if (x.isEmpty() || x.equals("theme-dark") || x.equals("contrast-standard")) continue;
                if (x.startsWith("scale-")) score = number(x);
                else if (x.startsWith("targetsize-")) score = number(x) * 100 / 44;
                else if (x.equals("altform-unplated")) score -= 1;  // the one with a plate looks right on any background
                else if (x.startsWith("contrast-") || x.startsWith("altform-") || x.startsWith("theme-")) fits = false;
                else if (s < 0) fits = false;
            }
            if (fits && score > bestScore) {
                bestScore = score;
                best = e.getValue();
            }
        }
        return best;
    }
    private static int number(String q) {
        try {
            return Integer.parseInt(q.substring(q.indexOf('-') + 1));
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    byte[] bytes(String path) throws IOException {
        String real = byLower.get(path.replace('\\', '/').toLowerCase(Locale.ROOT));
        return real == null ? null : read(zip, files.get(real));
    }
    InputStream stream(Zip.Entry e) throws IOException { return zip.open(e); }
    InputStream raw(Zip.Entry e) throws IOException { return zip.raw(e); }

    /** The thirteen letters Windows makes of a publisher: base 32 of the first 64 bits of its SHA-256. */
    public String publisherId() {
        byte[] h = ApkWriter.sha256().digest(publisher.getBytes(StandardCharsets.UTF_16LE));
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < 13; i++) {
            int v = 0;
            for (int b = 0; b < 5; b++) {
                int at = i * 5 + b;
                v = v << 1 | (at < 64 ? h[at / 8] >> (7 - at % 8) & 1 : 0);
            }
            s.append("0123456789abcdefghjkmnpqrstvwxyz".charAt(v));
        }
        return s.toString();
    }
    public String family() { return name + "_" + publisherId(); }
    public String fullName() { return name + "_" + version + "_" + arch + "__" + publisherId(); }

    @Override public void close() throws IOException {
        for (AppxPackage r : resources.values()) r.close();
        zip.close();
        if (bundle != null) bundle.close();
        if (temporary != null) temporary.delete();
    }

    // ---- XML and names ----

    static byte[] read(Zip z, Zip.Entry e) throws IOException {
        if (e.size > 64 << 20) throw new Unusable(e.name + " is too large.");
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        try (InputStream in = z.open(e)) {
            byte[] b = new byte[1 << 14];
            for (int n; (n = in.read(b)) > 0;) o.write(b, 0, n);
        }
        return o.toByteArray();
    }

    private static Element parse(byte[] xml) throws IOException {
        // Nothing outside the document is read, and a document type is no part of an app manifest.
        for (int i = 0; i + 9 < xml.length; i++)
            if (xml[i] == '<' && xml[i + 1] == '!' && (xml[i + 2] == 'D' || xml[i + 2] == 0)) throw new Unusable("The app manifest is not a valid one.");
        try {
            DocumentBuilderFactory f = DocumentBuilderFactory.newInstance();
            f.setNamespaceAware(true);
            return f.newDocumentBuilder().parse(new ByteArrayInputStream(xml)).getDocumentElement();
        } catch (Exception e) {
            throw new IOException("The app manifest cannot be read: " + e.getMessage(), e);
        }
    }
    private static List<Element> all(Element e, String local) {
        List<Element> r = new ArrayList<>();
        NodeList l = e.getElementsByTagNameNS("*", local);
        for (int i = 0; i < l.getLength(); i++) r.add((Element) l.item(i));
        return r;
    }
    private static Element first(Element e, String local) {
        List<Element> l = all(e, local);
        return l.isEmpty() ? null : l.get(0);
    }
    private static String text(Element e) { return e == null ? "" : e.getTextContent().trim(); }

    private static String unescape(String s) {  // %20, and UTF-8 in as many of these as it takes
        if (s.indexOf('%') < 0) return s;
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        for (int i = 0; i < s.length();) {
            int hi = i + 2 < s.length() ? Character.digit(s.charAt(i + 1), 16) : -1, lo = i + 2 < s.length() ? Character.digit(s.charAt(i + 2), 16) : -1;
            if (s.charAt(i) == '%' && hi >= 0 && lo >= 0) {
                o.write(hi << 4 | lo);
                i += 3;
            } else {
                int n = Character.charCount(s.codePointAt(i));
                byte[] b = s.substring(i, i + n).getBytes(StandardCharsets.UTF_8);
                o.write(b, 0, b.length);
                i += n;
            }
        }
        return new String(o.toByteArray(), StandardCharsets.UTF_8);
    }
}
