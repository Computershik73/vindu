package app.vindu.stub;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.TextView;

/**
 * All the code a converted app has of its own. What runs the app is Vindu's and is taken from the Vindu that is
 * installed, so that an update of Vindu is an update of every app.
 */
public final class AppActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            Context vindu = createPackageContext("app.vindu", CONTEXT_INCLUDE_CODE | CONTEXT_IGNORE_SECURITY);
            vindu.getClassLoader().loadClass("app.vindu.runtime.AppHost").getMethod("attach", Activity.class, Context.class).invoke(null, this, vindu);
        } catch (Exception e) {
            TextView t = new TextView(this);
            int p = (int) (24 * getResources().getDisplayMetrics().density);
            t.setPadding(p, p, p, p);
            t.setTextSize(18);
            boolean ru = getResources().getConfiguration().locale.getLanguage().equals("ru");
            t.setText(ru ? "Для этого приложения нужен Vindu. Установите его и откройте приложение снова." : "This app needs Vindu. Install it and open the app again.");
            setContentView(t);
        }
    }
}
