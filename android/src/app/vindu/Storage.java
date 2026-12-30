package app.vindu;

import android.Manifest;
import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import java.io.File;
import java.util.ArrayList;
import java.util.List;

/** The phone's shared storage and its cards: the right to read them, and where they are. */
final class Storage {
    private Storage() {}

    static boolean allowed(Context c) {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return Build.VERSION.SDK_INT < 23 || c.checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    /** Asks for that right: a question of Android's up to 10, a page of its settings from 11 on. */
    static void ask(Activity a, int code) {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                a.startActivityForResult(new Intent("android.settings.MANAGE_APP_ALL_FILES_ACCESS_PERMISSION", Uri.parse("package:" + a.getPackageName())), code);
            } catch (ActivityNotFoundException e) {  // some makers have only the page with all apps
                a.startActivityForResult(new Intent("android.settings.MANAGE_ALL_FILES_ACCESS_PERMISSION"), code);
            }
        } else if (Build.VERSION.SDK_INT >= 23) {
            a.requestPermissions(new String[] {Manifest.permission.READ_EXTERNAL_STORAGE}, code);
        }
    }

    static List<File> roots(Context c) {
        List<File> l = new ArrayList<>();
        l.add(Environment.getExternalStorageDirectory());
        for (File f : c.getExternalFilesDirs(null)) {  // one for each volume: <volume>/Android/data/app.vindu/files
            if (f == null) continue;
            int at = f.getPath().indexOf("/Android/");
            File root = at < 0 ? null : new File(f.getPath().substring(0, at));
            if (root != null && !l.contains(root)) l.add(root);
        }
        return l;
    }
}
