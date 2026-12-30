package app.vindu;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.net.Uri;
import android.os.Binder;
import android.os.ParcelFileDescriptor;
import java.io.FileNotFoundException;
import java.io.IOException;

/** Lends the image of the Windows system files, to be read only, to the apps that Vindu has made; there is one for all of them. */
public final class SystemProvider extends ContentProvider {
    @Override public boolean onCreate() { return true; }

    @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        boolean ours = false;
        String[] who = getContext().getPackageManager().getPackagesForUid(Binder.getCallingUid());
        if (who != null) for (String p : who) ours |= p.startsWith("app.vindu.a.") || p.equals("app.vindu");
        if (!ours) throw new SecurityException("not an app of Vindu's");
        if (!"r".equals(mode) || !"/image".equals(uri.getPath())) throw new FileNotFoundException(uri.toString());
        long id = Binder.clearCallingIdentity();
        try {
            if (!Files.unpackBundled(getContext())) throw new FileNotFoundException("no system files yet");
            return ParcelFileDescriptor.open(Files.system(getContext()), ParcelFileDescriptor.MODE_READ_ONLY);
        } catch (FileNotFoundException e) {
            throw e;
        } catch (IOException e) {
            throw new FileNotFoundException(e.toString());
        } finally {
            Binder.restoreCallingIdentity(id);
        }
    }

    @Override public Cursor query(Uri u, String[] a, String b, String[] c, String d) { return null; }
    @Override public String getType(Uri u) { return "application/octet-stream"; }
    @Override public Uri insert(Uri u, ContentValues v) { return null; }
    @Override public int delete(Uri u, String s, String[] a) { return 0; }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { return 0; }
}
