package app.vindu;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.view.Menu;
import android.view.MenuItem;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.util.Arrays;

/** Runs two small ARM programs for Windows on Vindu's NT layer, on this phone, and shows what they said. */
public final class CheckActivity extends Activity {
    private TextView text;
    private Process process;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        text = new TextView(this);
        int p = (int) (12 * getResources().getDisplayMetrics().density);
        text.setPadding(p, p, p, p);
        text.setTypeface(Typeface.MONOSPACE);
        text.setTextSize(12);
        text.setTextIsSelectable(true);
        ScrollView s = new ScrollView(this);
        s.addView(text);
        setContentView(s);
        say(Build.MANUFACTURER + " " + Build.MODEL + ", Android " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")\n"
                + Arrays.toString(Build.SUPPORTED_ABIS) + ", Linux " + System.getProperty("os.version") + "\n\n");
        if (Build.SUPPORTED_32_BIT_ABIS.length == 0) {
            say(getString(R.string.no32));
        } else {
            new Thread("vindu-check") {
                @Override public void run() { check(); }
            }.start();
        }
    }

    @Override public boolean onCreateOptionsMenu(Menu m) {
        m.add(0, 1, 0, R.string.share).setShowAsAction(MenuItem.SHOW_AS_ACTION_ALWAYS);
        return true;
    }
    @Override public boolean onOptionsItemSelected(MenuItem i) {
        if (i.getItemId() != 1) return false;
        startActivity(Intent.createChooser(new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, text.getText().toString()),
                getString(R.string.share)));
        return true;
    }

    private void say(final String s) {
        runOnUiThread(new Runnable() {
            @Override public void run() { text.append(s); }
        });
    }

    private void check() {
        try {
            if (!Files.systemReady(this)) say(getString(R.string.system_unpacking) + "\n\n");
            if (!Files.unpackBundled(this)) {
                say(getString(R.string.system_missing));
                return;
            }
            // Each program ends with the number its source says when everything it tried was right.
            boolean ok = run("hello.exe", 5) & run("winrt.exe", 6);
            say("\n" + (ok ? "OK" : "FAILED") + "\n");
        } catch (IOException | InterruptedException e) {
            say("\nFAILED: " + e + "\n");
        }
    }

    private boolean run(String name, int right) throws IOException, InterruptedException {
        File root = new File(getFilesDir(), "check"), exe = new File(root, "Test/" + name);
        exe.getParentFile().mkdirs();
        new File(root, "Data/Users/DefApps/AppData/Local/Temp").mkdirs();
        try (InputStream in = getAssets().open(name); FileOutputStream out = new FileOutputStream(exe)) {
            Files.copy(in, out);
        }
        say("== " + name + "\n");
        long t = System.nanoTime();
        String image = Files.system(this).getPath();
        if (Files.packed(this)) try (android.content.res.AssetFileDescriptor d = Files.lend(this)) {
            image = "part:" + d.getStartOffset() + "," + d.getLength() + ":" + getApplicationInfo().sourceDir;
        }
        process = new ProcessBuilder(getApplicationInfo().nativeLibraryDir + "/libvindurun.so", "--root", root.getPath(), "--zip", image, "", "", "C:\\Test\\" + name)
                .redirectErrorStream(true).start();
        process.getOutputStream().close();
        BufferedReader r = new BufferedReader(new InputStreamReader(process.getInputStream(), "UTF-8"));
        for (String l; (l = r.readLine()) != null;) say(l + "\n");
        int code = process.waitFor();
        say((code == right ? "ok" : "WRONG") + ": exit code " + code + " (" + right + " is right), " + (System.nanoTime() - t) / 1000000 + " ms\n\n");
        return code == right;
    }

    @Override protected void onDestroy() {
        if (process != null) process.destroy();
        super.onDestroy();
    }
}
