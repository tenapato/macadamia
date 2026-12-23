// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.FileUtils;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.text.format.DateUtils;
import android.util.Log;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.nio.file.Files;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/** The saves on a game's page: when it saved last, "Save a copy" and "Restore" (SaveCopy does the work). */
final class GameSaves {
    private static final int PICK_COPY = 11, PICK_RESTORE = 12;   // the page's requests

    private final BaseActivity page;
    private final Library.Game game;
    private TextView state;
    private Button copy, restore;
    private volatile long last;   // when the game saved last, 0 when there is nothing to copy
    /** A copy or a restore is running. Also when its page was closed. */
    private static volatile boolean busy;
    private static WeakReference<GameSaves> shown = new WeakReference<>(null);

    GameSaves(BaseActivity page, Library.Game game) {
        this.page = page;
        this.game = game;
    }

    private static SaveCopy saves(Context ctx, Library.Game game) throws IOException {
        File ext = ctx.getExternalFilesDir(null);
        File user = new File(ext != null ? ext : ctx.getFilesDir(), "user");   // as GameActivity
        byte[] sfo = Files.readAllBytes(new File(game.dir, "sce_sys/param.sfo").toPath());
        String id = Library.sfo(sfo, "INSTALL_DIR_SAVEDATA");   // as m3_run.cpp: games can share their saves with another edition
        return new SaveCopy(user, id.isEmpty() ? game.id : id);
    }

    /** Before the game starts: waits for a restore that is running, and ends one that was interrupted. */
    static void recover(Context ctx, Library.Game game) throws IOException {
        SaveCopy saves;
        try {
            saves = saves(ctx, game);
        } catch (IOException e) {   // then nothing was restored either
            Log.w(GameActivity.TAG, "saves", e);
            return;
        }
        try {
            saves.recover();
        } catch (IOException e) {
            Log.e(GameActivity.TAG, "saves", e);
            throw new IOException("Restoring its saves was interrupted, and it could not be finished. Free some space or restart the device, then try again.\n\n" + e.getMessage(), e);
        }
    }

    View view() {
        LinearLayout all = page.column();
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.topMargin = page.dp(20);
        all.setLayoutParams(p);
        state = page.text("Saves", 15, page.colors.secondary, false);
        all.addView(state);
        LinearLayout row = page.actions(360);
        copy = page.button("Save a copy", false, v -> pickCopy());
        restore = page.button("Restore", false, v -> pickRestore());
        copy.setContentDescription("Save a copy of the saves");
        restore.setContentDescription("Restore the saves");
        row.addView(copy);
        row.addView(restore);
        all.addView(row);
        enable();
        return all;
    }

    private void enable() {
        copy.setEnabled(!busy && last > 0);
        restore.setEnabled(!busy);
    }

    /** Shows how things are now. */
    void refresh() {
        shown = new WeakReference<>(this);
        enable();
        new Thread(() -> {
            String text;
            try {
                last = saves(page, game).lastSaved();
                text = last == 0 ? "Saves: none yet" : "Saves: the last one is of " + when(last);
            } catch (IOException e) {
                Log.e(GameActivity.TAG, "saves", e);
                last = 0;
                text = "Saves: they cannot be read";
            }
            final String now = text;
            page.runOnUiThread(() -> {
                if (!busy) state.setText(now);
                enable();
            });
        }, "saves").start();
    }

    private String when(long time) {
        return DateUtils.formatDateTime(page, time, DateUtils.FORMAT_SHOW_DATE | DateUtils.FORMAT_SHOW_YEAR | DateUtils.FORMAT_SHOW_TIME | DateUtils.FORMAT_ABBREV_MONTH);
    }

    /** The game writes its saves when it wants, and keeps some of them in memory. */
    private boolean gameRuns() {
        List<ActivityManager.RunningAppProcessInfo> all = page.getSystemService(ActivityManager.class).getRunningAppProcesses();   // only the app's own
        if (all != null) for (ActivityManager.RunningAppProcessInfo p : all) if (p.processName.endsWith(":game")) return true;
        return false;
    }

    // Called on the UI thread before preparation and again before starting the game.
    static boolean busy() {
        return busy;
    }

    private boolean refuse() {
        if (busy) return true;
        if (!gameRuns()) return false;
        page.showText("The game is still running", "Close the game first, then try again.");
        return true;
    }

    // ---- from the pickers ---------------------------------------------------------------------------

    private void pickCopy() {
        if (refuse()) return;
        String name = game.title.replaceAll("[™®©]", "").replaceAll("[\\\\/:*?\"<>|\\p{Cntrl}]", " ").replaceAll(" +", " ").trim();
        page.startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip")
                .putExtra(Intent.EXTRA_TITLE, name + " saves " + new SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(new Date()) + ".zip"), PICK_COPY);
    }

    private void pickRestore() {
        if (refuse()) return;
        page.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_RESTORE);
    }

    void picked(int request, Intent data) {
        if (data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if (request == PICK_COPY) run("Copying the saves…", "The saves were not copied", () -> copyTo(uri));
        if (request == PICK_RESTORE) inspect(uri);
    }

    private interface Work {
        /** Returns what to tell the player. */
        String run() throws IOException;
    }

    private void run(String doing, String failed, Work work) {
        if (refuse()) return;
        busy = true;
        state.setText(doing);
        enable();
        new Thread(() -> {
            String done = null, error = null;
            try {
                done = work.run();
            } catch (IOException | RuntimeException e) {
                Log.e(GameActivity.TAG, failed, e);
                error = message(e);
            }
            busy = false;
            final String good = done, bad = error;
            page.runOnUiThread(() -> {
                if (good != null) Toast.makeText(page.getApplicationContext(), good, Toast.LENGTH_LONG).show();
                else if (page.isFinishing() || page.isDestroyed()) Toast.makeText(page.getApplicationContext(), failed + ". " + bad, Toast.LENGTH_LONG).show();
                else page.showText(failed, bad);
                GameSaves on = shown.get();   // the page may have been closed and opened again
                (on != null ? on : this).refresh();
            });
        }, "saves").start();
    }

    private static String message(Exception e) {
        return e instanceof SaveCopy.Problem ? e.getMessage() : "Something went wrong with a file: " + e.getMessage();
    }

    private void inspect(Uri uri) {
        new Thread(() -> {
            String error;
            try (InputStream in = open(uri)) {
                SaveCopy saves = saves(page, game);
                SaveCopy.Contents c = saves.inspect(in);
                long now = saves.lastSaved();
                page.runOnUiThread(() -> confirm(uri, c, now));
                return;
            } catch (IOException | RuntimeException e) {
                Log.w(GameActivity.TAG, "inspect " + uri, e);
                error = message(e);
            }
            page.runOnUiThread(() -> { if (!page.isFinishing() && !page.isDestroyed()) page.showText("These saves cannot be restored", error); });
        }, "inspect").start();
    }

    private void confirm(Uri uri, SaveCopy.Contents c, long now) {
        if (page.isFinishing() || page.isDestroyed()) return;
        String question = "The last save in this copy is of " + when(c.newest()) + ".";
        if (now > 0) question += "\n\nIt replaces all saves of this game in Macadamia. The last of those is of " + when(now) + ". To keep them, save a copy of them first.";
        AlertDialog confirm = page.dialog().setTitle("Restore the saves of " + game.title + "?").setMessage(question)
                .setNegativeButton("Cancel", null).setPositiveButton("Restore", (d, w) -> run("Restoring the saves…", "The saves were not restored", () -> {
                    try (InputStream in = open(uri)) {
                        saves(page, game).restore(in);
                    }
                    return "The saves are restored";
                })).show();
        confirm.getButton(AlertDialog.BUTTON_NEGATIVE).requestFocus();
    }

    private InputStream open(Uri uri) throws IOException {
        InputStream in;
        try {
            in = page.getContentResolver().openInputStream(uri);
        } catch (IOException | RuntimeException e) {   // (a provider can throw anything)
            Log.w(GameActivity.TAG, "open " + uri, e);
            in = null;
        }
        if (in == null) throw new SaveCopy.Problem("The file cannot be opened. If it is in the cloud, copy it to this device first.");
        return in;
    }

    /** The copy is made in the app's own folder first, and read again where the player wants it: it may be all that is left of the saves one day. */
    private String copyTo(Uri uri) throws IOException {
        File made = new File(page.getCacheDir(), "saves.zip");
        try {
            try (OutputStream out = new FileOutputStream(made)) {
                saves(page, game).write(out, game.title);
            }
            boolean same = false;
            try {
                try (InputStream in = new FileInputStream(made); OutputStream out = page.getContentResolver().openOutputStream(uri, "wt")) {
                    if (out == null) throw new IOException("no stream");
                    FileUtils.copy(in, out);
                }
                try (InputStream in = page.getContentResolver().openInputStream(uri)) {
                    same = in != null && SaveCopy.hash(in).equals(SaveCopy.hash(made));
                }
            } catch (IOException | RuntimeException e) {
                Log.e(GameActivity.TAG, "copy to " + uri, e);
            }
            if (!same) throw new SaveCopy.Problem("The file could not be written completely. The place you chose may be full, or not let apps write there. Try another one.");
            return "The saves are copied";
        } catch (IOException | RuntimeException e) {
            // A provider can refuse to open an existing document or fail on read-back.
            // Only remove an empty placeholder. A nonempty document may still be a good backup.
            try {
                if (isEmpty(uri)) DocumentsContract.deleteDocument(page.getContentResolver(), uri);
            } catch (IOException | RuntimeException x) {
                Log.w(GameActivity.TAG, "delete " + uri, x);
            }
            throw e;
        } finally {
            //noinspection ResultOfMethodCallIgnored
            made.delete();
        }
    }

    private boolean isEmpty(Uri uri) throws IOException {
        try (ParcelFileDescriptor file = page.getContentResolver().openFileDescriptor(uri, "r")) {
            return file != null && file.getStatSize() == 0;
        }
    }
}
