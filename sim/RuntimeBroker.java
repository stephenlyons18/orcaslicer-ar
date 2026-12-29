package org.orcaslicerar.sim;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;

/** Tells the OpenXR loader of any app where the simulated headset's runtime is (the Khronos runtime broker's contract). */
public class RuntimeBroker extends ContentProvider {
    @Override public boolean onCreate() { return true; }
    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) {
        if (uri.getPath() == null || !uri.getPath().contains("/runtimes/active")) return null;
        MatrixCursor c = new MatrixCursor(new String[] {"package_name", "native_lib_dir", "so_filename", "has_functions"});
        c.addRow(new Object[] {getContext().getPackageName(), getContext().getApplicationInfo().nativeLibraryDir, "liborcasim.so", 0});
        return c;
    }
    @Override public String getType(Uri uri) { return null; }
    @Override public Uri insert(Uri uri, ContentValues v) { return null; }
    @Override public int delete(Uri uri, String s, String[] a) { return 0; }
    @Override public int update(Uri uri, ContentValues v, String s, String[] a) { return 0; }
}
