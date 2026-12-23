// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.AlertDialog;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.graphics.BitmapFactory;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Map;

/** Shows what a report has in it, then shares it or saves it as one file. Opened from a game's page, and over the running game from its menu. */
public class ReportActivity extends BaseActivity {
    /** The game in one line, also in GameActivity's intent. */
    static final String GAME = "about";
    private static final String STARTED = "started", HAPPENED = "happened";
    private static final int SAVE = 1;

    private Map<String, String> texts;
    private byte[] picture;
    private boolean withPicture;

    /** happened: how the game ended; null while it runs, and then GameActivity left a picture. */
    static Intent intent(Context ctx, String game, long started, String happened) {
        return new Intent(ctx, ReportActivity.class).putExtra(GAME, game).putExtra(STARTED, started).putExtra(HAPPENED, happened);
    }

    /** Where GameActivity, in its own process, leaves the picture. Deleted when the report is closed. */
    static File picture(Context ctx) {
        return new File(ctx.getFilesDir(), "report/" + Report.PICTURE);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout page = page();
        page.addView(text("Collecting…", 15, DIM, false));
        show(page);
        String game = getIntent().getStringExtra(GAME), happened = getIntent().getStringExtra(HAPPENED);
        long started = getIntent().getLongExtra(STARTED, 0);
        new Thread(() -> {
            Map<String, String> found = Report.texts(this, game == null ? "not known" : game, started,
                    happened != null ? happened : "The game was running. The player reports a problem.");
            byte[] image = null;
            try {
                if (happened == null) image = Files.readAllBytes(picture(this).toPath());
            } catch (IOException ignored) {   // the page says that there is none
            }
            byte[] taken = image;
            runOnUiThread(() -> {
                if (isFinishing()) return;
                texts = found;
                picture = taken;
                withPicture = taken != null;
                build(happened == null);
            });
        }, "report").start();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        //noinspection ResultOfMethodCallIgnored
        if (isFinishing()) picture(this).delete();
    }

    private LinearLayout page() {
        LinearLayout page = column();
        page.setPadding(dp(32), dp(24), dp(32), dp(32));
        page.addView(text("Save a report", 30, TEXT, true));
        page.addView(text("This is everything in it. It stays on this device until you share it.", 15, DIM, false));
        return page;
    }

    private void build(boolean running) {
        LinearLayout page = page();
        card(page, "Summary").addView(text(texts.get(Report.SUMMARY).trim(), 15, TEXT, false));

        LinearLayout shot = card(page, "Picture");
        if (picture == null) {
            shot.addView(text(running ? "The picture could not be taken." : "None: the game is not running any more. To send one, open the menu in the game (L3 + R3) and choose Report a problem.", 15, DIM, false));
        } else {
            ImageView view = new ImageView(this);
            view.setImageBitmap(BitmapFactory.decodeByteArray(picture, 0, picture.length));
            view.setAdjustViewBounds(true);
            view.setContentDescription("The game's picture");
            LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(200));
            size.topMargin = dp(8);
            shot.addView(view, size);
            shot.addView(button("Leave the picture out", v -> {
                withPicture = !withPicture;
                view.setAlpha(withPicture ? 1f : 0.2f);
                ((Button) v).setText(withPicture ? "Leave the picture out" : "Put the picture in");
            }));
        }

        LinearLayout logs = card(page, "Logs");
        logs.addView(text("Your player name, typed text, names of controllers, folders outside the app and addresses are taken out. Select a log to read it.", 15, DIM, false));
        for (Map.Entry<String, String> e : texts.entrySet()) {
            if (e.getKey().equals(Report.SUMMARY)) continue;
            int kb = (e.getValue().getBytes(StandardCharsets.UTF_8).length + 1023) >> 10;
            logs.addView(button(e.getKey() + ", " + kb + " KB", v -> read(e.getKey(), e.getValue())));
        }

        LinearLayout row = new LinearLayout(this);
        row.addView(button("Share", v -> share()));
        row.addView(button("Save as a file", v -> startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/zip").putExtra(Intent.EXTRA_TITLE, Report.fileName()), SAVE)));
        row.addView(button(running ? "Back to the game" : "Close", v -> finish()));
        page.addView(row);
        show(page);
    }

    /** A list, not one text: a log can have thousands of lines. */
    private void read(String name, String log) {
        ListView list = new ListView(this);
        list.setAdapter(new ArrayAdapter<String>(this, 0, log.split("\n")) {
            @Override
            public View getView(int at, View old, ViewGroup parent) {
                TextView line = old != null ? (TextView) old : text("", 12, TEXT, false);
                line.setPadding(dp(24), 0, dp(24), 0);
                line.setText(getItem(at));
                return line;
            }
        });
        list.setDividerHeight(0);
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle(name).setView(list).setPositiveButton("Close", null).show();
    }

    // ---- the file -----------------------------------------------------------------------------------

    private void share() {
        File folder = ReportFiles.folder(this), file = new File(folder, Report.fileName());
        File[] older = folder.listFiles();
        //noinspection ResultOfMethodCallIgnored
        if (older != null) for (File f : older) f.delete();
        write(() -> {
            if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException("no folder for the report");
            return new FileOutputStream(file);
        }, () -> {
            Intent send = new Intent(Intent.ACTION_SEND).setType("application/zip").putExtra(Intent.EXTRA_STREAM, ReportFiles.uri(file)).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            send.setClipData(ClipData.newRawUri(null, ReportFiles.uri(file)));   // the share sheet itself may read it too
            startActivity(Intent.createChooser(send, "Share the report"));
        });
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != SAVE || result != RESULT_OK || data == null || data.getData() == null || texts == null) return;
        write(() -> getContentResolver().openOutputStream(data.getData()), () -> Toast.makeText(this, "The report is saved", Toast.LENGTH_LONG).show());
    }

    private interface Target {
        OutputStream open() throws IOException;
    }

    private void write(Target target, Runnable done) {
        byte[] image = withPicture ? picture : null;
        new Thread(() -> {
            try (OutputStream out = target.open()) {
                if (out == null) throw new IOException("the file cannot be opened");
                Report.write(out, texts, image);
                runOnUiThread(() -> { if (!isFinishing()) done.run(); });
            } catch (IOException e) {
                runOnUiThread(() -> { if (!isFinishing()) showText("The report could not be saved", e.getMessage()); });
            }
        }, "write report").start();
    }
}
