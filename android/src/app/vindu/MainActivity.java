package app.vindu;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Process;
import android.provider.Settings;
import android.view.Gravity;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;
import app.vindu.convert.AppxPackage;
import app.vindu.convert.Converter;
import app.vindu.convert.PackageSearch;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/** The Windows apps there are, and the way to add one. */
public final class MainActivity extends Activity {
    private static final int PICK_APP = 1, PICK_SYSTEM = 2, ASK_STORAGE = 3;
    private static final String INSTALL_STATUS = "app.vindu.INSTALL_STATUS";
    private static boolean busy;
    private ArrayAdapter<ResolveInfo> apps;
    private TextView status;
    private Button add;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        final int dp = (int) getResources().getDisplayMetrics().density;
        LinearLayout all = new LinearLayout(this);
        all.setOrientation(LinearLayout.VERTICAL);
        ListView list = new ListView(this);
        apps = new ArrayAdapter<ResolveInfo>(this, 0) {
            @Override public View getView(int i, View v, ViewGroup parent) {
                TextView t = v instanceof TextView ? (TextView) v : new TextView(MainActivity.this);
                ResolveInfo r = getItem(i);
                android.graphics.drawable.Drawable d = r.loadIcon(getPackageManager());
                d.setBounds(0, 0, 48 * dp, 48 * dp);
                t.setCompoundDrawables(d, null, null, null);
                t.setCompoundDrawablePadding(16 * dp);
                t.setPadding(16 * dp, 8 * dp, 16 * dp, 8 * dp);
                t.setGravity(Gravity.CENTER_VERTICAL);
                t.setTextSize(18);
                t.setText(r.loadLabel(getPackageManager()));
                return t;
            }
        };
        list.setAdapter(apps);
        list.setOnItemClickListener(new AdapterView.OnItemClickListener() {
            @Override public void onItemClick(AdapterView<?> p, View v, int i, long id) { open(apps.getItem(i).activityInfo.packageName); }
        });
        list.setOnItemLongClickListener(new AdapterView.OnItemLongClickListener() {
            @Override public boolean onItemLongClick(AdapterView<?> p, View v, int i, long id) {
                startActivity(new Intent(Intent.ACTION_DELETE, Uri.parse("package:" + apps.getItem(i).activityInfo.packageName)));
                return true;
            }
        });
        all.addView(list, new LinearLayout.LayoutParams(-1, 0, 1));
        status = new TextView(this);
        status.setTextSize(16);
        status.setPadding(16 * dp, 16 * dp, 16 * dp, 16 * dp);
        all.addView(status);
        add = new Button(this);
        add.setText(R.string.add);
        add.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { addApp(); }
        });
        all.addView(add, new LinearLayout.LayoutParams(-1, -2));
        setContentView(all);
        if (state == null) take(getIntent());
        background(new Work() {
            @Override public void run() throws Exception {
                if (!Files.systemReady(MainActivity.this)) say(getString(R.string.system_unpacking));
                boolean ready = Files.unpackBundled(MainActivity.this);
                if (ready && status.getText().toString().equals(getString(R.string.system_unpacking))) say(getString(R.string.none));
            }
        });
    }

    @Override protected void onResume() {
        super.onResume();
        refresh();
    }

    private void refresh() {
        apps.clear();
        List<ResolveInfo> l = getPackageManager().queryIntentActivities(new Intent("app.vindu.APP"), 0);
        apps.addAll(l);
        if (l.isEmpty() && !busy && status.length() == 0) status.setText(R.string.none);
        else if (!l.isEmpty() && getString(R.string.none).contentEquals(status.getText())) status.setText("");
        add.setEnabled(!busy);
    }

    private void open(String pkg) {
        Intent i = getPackageManager().getLaunchIntentForPackage(pkg);
        if (i != null) startActivity(i);
    }

    @Override public boolean onCreateOptionsMenu(Menu m) {
        m.add(0, 1, 0, R.string.system);
        m.add(0, 2, 0, R.string.check);
        return true;
    }
    @Override public boolean onOptionsItemSelected(MenuItem i) {
        if (i.getItemId() == 1) askSystem();
        else if (i.getItemId() == 2) startActivity(new Intent(this, CheckActivity.class));
        else return false;
        return true;
    }

    private void askSystem() {
        boolean ready = Files.systemReady(this);
        new AlertDialog.Builder(this).setTitle(R.string.system)
                .setMessage(ready ? getString(R.string.system_ready, Files.systemSize(this) / 1000000) : getString(R.string.system_missing))
                .setPositiveButton(R.string.choose, new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int w) { pick(PICK_SYSTEM); }
                }).setNegativeButton(R.string.cancel, null).show();
    }

    /** Vindu's own list of the packages on the phone, where it may look; else the choice between that and Android's picker. */
    private void addApp() {
        if (Storage.allowed(this)) {
            find();
            return;
        }
        new AlertDialog.Builder(this).setTitle(R.string.add).setMessage(R.string.find_ask)
                .setPositiveButton(R.string.find, new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int w) { Storage.ask(MainActivity.this, ASK_STORAGE); }
                }).setNegativeButton(R.string.choose, new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int w) { pick(PICK_APP); }
                }).show();
    }

    private void find() {
        say(getString(R.string.finding));
        background(new Work() {
            @Override public void run() {
                final PackageSearch s = new PackageSearch(Storage.roots(MainActivity.this), 20000);
                say("");
                runOnUiThread(new Runnable() {
                    @Override public void run() { if (!isFinishing()) show(s.found, s.complete); }
                });
            }
        });
    }

    private void show(final List<File> found, boolean complete) {
        AlertDialog.Builder b = new AlertDialog.Builder(this).setTitle(R.string.add)
                .setNegativeButton(R.string.cancel, null).setNeutralButton(R.string.choose_other, new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int w) { pick(PICK_APP); }
                });
        if (found.isEmpty()) {
            b.setMessage(R.string.found_none).show();
            return;
        }
        b.setAdapter(new ArrayAdapter<File>(this, android.R.layout.simple_list_item_2, android.R.id.text1, found) {
            @Override public View getView(int i, View v, ViewGroup parent) {
                v = super.getView(i, v, parent);
                File f = getItem(i);
                ((TextView) v.findViewById(android.R.id.text1)).setText(f.getName());
                ((TextView) v.findViewById(android.R.id.text2)).setText(
                        android.text.format.Formatter.formatShortFileSize(getContext(), f.length()) + ", " + f.getParent());
                return v;
            }
        }, new android.content.DialogInterface.OnClickListener() {
            @Override public void onClick(android.content.DialogInterface d, int i) { convert(Uri.fromFile(found.get(i))); }
        }).show();
        if (!complete) android.widget.Toast.makeText(this, R.string.found_part, android.widget.Toast.LENGTH_LONG).show();
    }

    @Override public void onRequestPermissionsResult(int what, String[] permissions, int[] results) {
        if (what == ASK_STORAGE && Storage.allowed(this)) find();
    }

    private void pick(int what) {
        // Android's picker begins with "Recent", which has not every file; the Download folder has.
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                .putExtra("android.provider.extra.INITIAL_URI", Uri.parse("content://com.android.externalstorage.documents/document/primary%3ADownload"));
        startActivityForResult(i, what);
    }

    @Override protected void onActivityResult(int what, int result, Intent data) {
        if (what == ASK_STORAGE) {  // Android's settings say nothing back: what counts is whether it is allowed now
            if (Storage.allowed(this)) find();
            return;
        }
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        if (what == PICK_APP) convert(data.getData());
        if (what == PICK_SYSTEM) importSystem(data.getData());
    }

    @Override protected void onNewIntent(Intent i) { take(i); }

    private void take(Intent i) {
        if (Intent.ACTION_VIEW.equals(i.getAction()) && i.getData() != null) convert(i.getData());
        if (Intent.ACTION_SEND.equals(i.getAction()) && i.getParcelableExtra(Intent.EXTRA_STREAM) != null)
            convert((Uri) i.getParcelableExtra(Intent.EXTRA_STREAM));
        if (INSTALL_STATUS.equals(i.getAction())) installStatus(i);
    }

    private void say(final String s) {
        runOnUiThread(new Runnable() {
            @Override public void run() {
                status.setText(s);
                refresh();
            }
        });
    }

    private interface Work { void run() throws Exception; }
    private void background(final Work w) {
        if (busy) return;
        busy = true;
        add.setEnabled(false);
        new Thread("vindu-work") {
            @Override public void run() {
                String wrong = null;
                try {
                    w.run();
                } catch (AppxPackage.Unusable e) {
                    wrong = why(e);
                } catch (Exception e) {
                    wrong = getString(R.string.failed, e.getMessage() == null ? e.toString() : e.getMessage());
                } catch (OutOfMemoryError e) {
                    wrong = getString(R.string.failed, e.toString());
                }
                busy = false;
                if (wrong != null) say(wrong);
                else runOnUiThread(new Runnable() { @Override public void run() { refresh(); } });
            }
        }.start();
    }

    private String why(AppxPackage.Unusable e) {
        String k = String.valueOf(e.kind);
        int text = k.equals("xap") ? R.string.bad_xap : k.equals("encrypted") ? R.string.bad_encrypted : k.equals("library") ? R.string.bad_library
                : k.equals("processor") ? R.string.bad_processor : k.equals("damaged") ? R.string.bad_damaged : k.equals("other") ? R.string.bad_other : 0;
        return text == 0 ? getString(R.string.failed, e.getMessage()) : getString(text);
    }

    private void importSystem(final Uri from) {
        say(getString(R.string.copying));
        background(new Work() {
            @Override public void run() throws Exception {
                say(getString(Files.importSystem(MainActivity.this, from) ? R.string.system_done : R.string.system_bad));
            }
        });
    }

    /**
     * What kind of process Android is to make for the app: the phone's own first one, as Vindu's is. (The Windows program is another process, 32-bit always;
     * an app that says it is 32-bit gets a warning from new Androids that it is out of date.)
     */
    static String abi() { return Build.SUPPORTED_ABIS[0].equals("arm64-v8a") ? "arm64-v8a" : "armeabi-v7a"; }

    private byte[] asset(String name) throws IOException {
        try (InputStream in = getAssets().open(name)) {
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            Files.copy(in, o);
            return o.toByteArray();
        }
    }

    private void convert(final Uri from) {
        if (Build.VERSION.SDK_INT >= 26 && !getPackageManager().canRequestPackageInstalls()) {
            new AlertDialog.Builder(this).setMessage(R.string.allow_install)
                    .setPositiveButton(R.string.ok, new android.content.DialogInterface.OnClickListener() {
                        @Override public void onClick(android.content.DialogInterface d, int w) {
                            startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
                        }
                    }).setNegativeButton(R.string.cancel, null).show();
            return;
        }
        say(getString(R.string.copying));
        background(new Work() {
            @Override public void run() throws Exception {
                File dir = new File(getCacheDir(), "convert");
                Files.delete(dir);
                dir.mkdirs();
                try {
                    File in = new File(dir, "in.appx"), out = new File(dir, "out.apk");
                    Files.copy(MainActivity.this, from, in);
                    Converter.Options o = new Converter.Options();
                    o.abi = abi();
                    o.language = Locale.getDefault().toString().replace('_', '-');
                    o.painter = new AndroidPainter();
                    o.packed = dir.getUsableSpace() < (600L << 20) + 6 * in.length();
                    o.stubDex = asset("stub/classes.dex");
                    o.stubLibrary = asset("stub/" + o.abi + ".so");
                    o.progress = new Converter.Progress() {
                        int last = -1;
                        @Override public void at(long done, long total) {
                            int p = total == 0 ? 100 : (int) (done * 100 / total);
                            if (p != last) say(getString(R.string.making, last = p));
                        }
                    };
                    Converter.Result r = Converter.convert(in, out, Files.signingKey(MainActivity.this), dir, o);
                    in.delete();
                    install(out, r);
                    say(getString(R.string.installing, r.label));
                } finally {
                    Files.delete(dir);
                }
            }
        });
    }

    private void install(File apk, Converter.Result r) throws IOException {
        PackageInstaller pi = getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(r.packageName);
        p.setAppLabel(r.label);
        p.setSize(apk.length());
        int id = pi.createSession(p);
        boolean sent = false;
        try (PackageInstaller.Session s = pi.openSession(id)) {
            try (OutputStream o = s.openWrite("base.apk", 0, apk.length()); InputStream in = new FileInputStream(apk)) {
                Files.copy(in, o);
                s.fsync(o);
            }
            Intent i = new Intent(this, MainActivity.class).setAction(INSTALL_STATUS).putExtra("label", r.label);
            // Android writes its answer into the intent, so it has to be a mutable one; it names its receiver itself.
            int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? 0x02000000 : 0);
            s.commit(PendingIntent.getActivity(this, id, i, flags).getIntentSender());
            sent = true;
        } finally {
            if (!sent) pi.abandonSession(id);
        }
    }

    private void installStatus(Intent i) {
        int s = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        String label = i.getStringExtra("label");
        if (s == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent ask = i.getParcelableExtra(Intent.EXTRA_INTENT);
            if (ask != null) startActivity(ask);
        } else if (s == PackageInstaller.STATUS_SUCCESS) {
            say(getString(R.string.installed, label));
        } else {
            say(getString(R.string.not_installed, String.valueOf(i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE))));
        }
    }
}
