// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;

/** Lets the app that the player picked in the share sheet read the report, and nothing else. */
public class ReportFiles extends ContentProvider {
    private static final String AUTHORITY = Scrub.APP + ".reports";

    /** Reports wait here for the app they are shared with. Only the newest is kept. */
    static File folder(Context ctx) {
        return new File(ctx.getCacheDir(), "reports");
    }

    static Uri uri(File report) {
        return new Uri.Builder().scheme("content").authority(AUTHORITY).appendPath(report.getName()).build();
    }

    private File file(Uri uri) throws FileNotFoundException {
        String name = uri.getLastPathSegment();
        if (name == null || uri.getPathSegments().size() != 1 || !name.matches("macadamia-report-[0-9-]+\\.zip")) throw new FileNotFoundException("no such report");
        return new File(folder(getContext()), name);
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!mode.equals("r")) throw new FileNotFoundException("reports can only be read");
        return ParcelFileDescriptor.open(file(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] columns, String where, String[] values, String order) {
        try {
            File f = file(uri);
            String[] wanted = columns != null ? columns : new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
            MatrixCursor out = new MatrixCursor(wanted, 1);
            MatrixCursor.RowBuilder row = out.newRow();
            for (String c : wanted) row.add(c.equals(OpenableColumns.DISPLAY_NAME) ? f.getName() : c.equals(OpenableColumns.SIZE) ? (Object) f.length() : null);
            return out;
        } catch (FileNotFoundException e) {
            return null;
        }
    }

    @Override
    public String getType(Uri uri) {
        return "application/zip";
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int delete(Uri uri, String where, String[] values) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int update(Uri uri, ContentValues values, String where, String[] args) {
        throw new UnsupportedOperationException();
    }
}
