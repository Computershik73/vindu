package app.vindu.convert;

import java.io.File;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/**
 * Finds Windows app packages in folders. Android has no type for .appx, .appxbundle and .xap, and the lists its file
 * picker opens with ("Recent", lists by type) may leave out what has none, so Vindu looks for them itself.
 */
public final class PackageSearch {
    /** The newest first. */
    public final List<File> found = new ArrayList<>();
    /** False: the time was up before every folder had been looked into. */
    public final boolean complete;

    /** What is never a folder, so that a phone's thousands of pictures cost no question each. */
    private static final Set<String> FILES = new HashSet<>(Arrays.asList(("jpg jpeg png webp gif heic heif bmp dng svg mp4 mkv avi mov webm 3gp ts "
            + "mp3 m4a ogg opus flac wav aac amr mid pdf txt doc docx xls xlsx ppt pptx fb2 epub apk apks xapk obb zip rar 7z gz tar iso img bin dat db log "
            + "json xml html htm js css csv tmp nomedia exe dll so cab ttf vcf ics srt torrent").split(" ")));

    public static boolean isPackage(String name) {
        String n = name.toLowerCase(Locale.ROOT);
        return n.endsWith(".appx") || n.endsWith(".appxbundle") || n.endsWith(".eappx") || n.endsWith(".eappxbundle") || n.endsWith(".xap");
    }

    /**
     * Looks below these folders for at most so long. The upper folders come first: what was downloaded or saved lies there,
     * and one folder with a hundred thousand files does not keep the others from being looked into.
     */
    public PackageSearch(List<File> roots, long milliseconds) {
        ArrayDeque<File> next = new ArrayDeque<>(roots);
        long end = System.nanoTime() + milliseconds * 1000000;
        boolean all = true;
        for (File dir; (dir = next.poll()) != null;) {
            if (System.nanoTime() > end) {
                all = false;
                break;
            }
            String[] names = dir.list();
            if (names == null) continue;  // closed to us
            for (String n : names) {
                File f = new File(dir, n);
                if (isPackage(n)) {
                    if (f.isFile()) found.add(f);
                } else if (!plainFile(n) && f.isDirectory() && !closed(roots, dir, n)) {
                    next.add(f);
                }
            }
        }
        complete = all;
        final java.util.Map<File, Long> times = new java.util.HashMap<>();
        for (File f : found) times.put(f, f.lastModified());
        Collections.sort(found, new Comparator<File>() {
            @Override public int compare(File a, File b) {
                int c = Long.compare(times.get(b), times.get(a));
                return c != 0 ? c : a.getName().compareToIgnoreCase(b.getName());
            }
        });
    }

    private static boolean plainFile(String name) {  // "photo.jpg"; a folder may well be called "APK"
        int dot = name.lastIndexOf('.');
        return dot > 0 && FILES.contains(name.substring(dot + 1).toLowerCase(Locale.ROOT));
    }

    /** Android/data and Android/obb are other apps' own, closed to everyone since Android 11. */
    private static boolean closed(List<File> roots, File dir, String name) {
        return dir.getName().equals("Android") && roots.contains(dir.getParentFile()) && (name.equals("data") || name.equals("obb"));
    }
}
