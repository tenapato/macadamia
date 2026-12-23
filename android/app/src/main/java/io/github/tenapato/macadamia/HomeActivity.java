// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.AlertDialog;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.GridLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.IOException;
import java.util.Arrays;
import java.util.List;

/**
 * The first screen: the games. Also the way in from outside: a shortcut on the home screen (GAME) and the test scripts
 * (android/check.sh, tools/bench-game.sh).
 */
public class HomeActivity extends BaseActivity {
    /** The title ID of the game to start, in the intent of a shortcut. */
    static final String GAME = "io.github.tenapato.macadamia.GAME";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (state == null) {
            start(getIntent());
            new Thread(() -> ShortcutActivity.refresh(this), "shortcuts").start();
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        start(intent);
    }

    @Override
    public void onConfigurationChanged(Configuration changed) {
        super.onConfigurationChanged(changed);
        showLibrary();   // another width, another number of columns
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (Importer.job == null) Importer.cleanUp(this);
        Importer.listener = this::importChanged;
        importChanged();
        showLibrary();   // a game may have been added, or played
    }

    @Override
    protected void onPause() {
        super.onPause();
        Importer.listener = null;
    }

    // ---- adding a game ----------------------------------------------------------------------------

    private static final int PICK_PKG = 1;
    private ProgressBar bar;
    private TextView progress;

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_PKG || result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        new Thread(() -> {
            try {
                Importer.Pkg pkg = Importer.inspect(this, uri);
                runOnUiThread(() -> { if (!isFinishing()) confirm(pkg, uri); });
            } catch (IOException e) {
                runOnUiThread(() -> { if (!isFinishing()) showText("This file cannot be added", e.getMessage()); });
            }
        }, "inspect").start();
    }

    private void confirm(Importer.Pkg pkg, Uri uri) {
        String question = "Version " + pkg.version + ", " + pkg.id + ". It takes about " + Importer.gb(pkg.size) + " and a minute or more.";
        if (Library.game(this, pkg.id) != null) question += "\n\nThis game is in your library already: the copy there is replaced. Your saves stay.";
        if (!Arrays.asList(GameLocator.SERIALS).contains(pkg.id)) question += "\n\nMacadamia cannot run this game yet.";
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle("Add " + pkg.title + "?").setMessage(question)
                .setIcon(pkg.cover == null ? null : new BitmapDrawable(getResources(), pkg.cover))
                .setNegativeButton("Cancel", null).setPositiveButton("Add", (d, w) -> {
                    Importer.start(this, pkg, uri);
                    showLibrary();
                }).show();
    }

    private View importing() {
        LinearLayout holder = column();
        LinearLayout card = card(holder, "Adding " + Importer.job.pkg.title);
        progress = text("", 15, DIM, false);
        card.addView(progress);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setProgressTintList(ColorStateList.valueOf(ACCENT));
        card.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(button("Cancel", v -> {
            v.setEnabled(false);
            Importer.cancel();
        }));
        updateProgress();
        return holder;
    }

    private void updateProgress() {
        Importer.Job j = Importer.job;
        bar.setIndeterminate(j.total == 0);
        bar.setProgress(j.percent());
        progress.setText(j.total == 0 ? "Reading the package…" : j.percent() + " %, " + Importer.gb(j.done) + " of " + Importer.gb(j.total) + ". You can leave the app.");
    }

    private void importChanged() {
        Importer.Job j = Importer.job;
        if (j == null) return;
        if (!j.finished) {
            if (bar != null) updateProgress();
            return;
        }
        Importer.job = null;
        bar = null;
        showLibrary();
        if (j.error != null) showText("The game was not added", j.error);
        else if (!j.cancelled) Toast.makeText(this, j.pkg.title + " is in your library", Toast.LENGTH_LONG).show();
        new Thread(() -> ShortcutActivity.refresh(this), "shortcuts").start();   // an icon it had before works again
    }

    // ---- the library ------------------------------------------------------------------------------

    private void start(Intent intent) {
        if (intent.getBooleanExtra("checks", false)) {
            startActivity(new Intent(this, SettingsActivity.class).putExtra("checks", true));
            return;
        }
        String id = intent.getStringExtra(GAME);
        if (intent.getBooleanExtra("play", false)) {   // the first supported game
            for (Library.Game g : Library.games(this)) if (id == null && g.supported()) id = g.id;
        }
        if (id != null) startActivity(new Intent(this, GamePageActivity.class).putExtra(GamePageActivity.ID, id).putExtra(GamePageActivity.PLAY, true));
    }

    private void showLibrary() {
        LinearLayout page = column();
        page.setPadding(dp(32), dp(20), dp(32), dp(32));
        LinearLayout top = new LinearLayout(this);
        top.setGravity(Gravity.CENTER_VERTICAL);
        top.addView(text("Macadamia", 30, TEXT, true), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        View add = button("Add game", v -> startActivityForResult(
                new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_PKG));
        add.setEnabled(Importer.job == null || Importer.job.finished);
        View settings = button("Settings", v -> startActivity(new Intent(this, SettingsActivity.class)));
        LinearLayout.LayoutParams plain = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        LinearLayout.LayoutParams spaced = new LinearLayout.LayoutParams(plain);
        spaced.rightMargin = dp(12);
        top.addView(add, spaced);
        top.addView(settings, plain);
        page.addView(top);
        if (Importer.job != null && !Importer.job.finished) page.addView(importing());

        List<Library.Game> games = Library.games(this);
        if (games.isEmpty()) {
            LinearLayout empty = card(page, "No games yet");
            empty.addView(text("Press Add game and pick the package (.pkg) of a game that you dumped from your own PS4. Macadamia unpacks it here, on the device.\n\n"
                    + "Uninstalling Macadamia deletes the games in its library.", 15, DIM, false));
            show(page);
            add.requestFocus();
            return;
        }
        int cell = dp(176), gap = dp(16);
        GridLayout grid = new GridLayout(this);
        grid.setClipChildren(false);
        page.setClipChildren(false);
        page.setClipToPadding(false);
        grid.setColumnCount(Math.max(1, (getResources().getDisplayMetrics().widthPixels - dp(64) + gap) / (cell + gap)));
        for (Library.Game g : games) {
            GridLayout.LayoutParams p = new GridLayout.LayoutParams();
            p.width = cell;
            p.setMargins(0, dp(16), gap, 0);
            grid.addView(tile(g, cell), p);
        }
        page.addView(grid);
        show(page);
        grid.getChildAt(0).requestFocus();
    }

    private View tile(Library.Game game, int size) {
        LinearLayout tile = column();
        tile.setClipChildren(false);   // the selected one is a little larger
        FrameLayout frame = new FrameLayout(this);
        frame.setBackground(rounded(CARD));
        frame.setClipToOutline(true);
        ImageView cover = new ImageView(this);
        cover.setScaleType(ImageView.ScaleType.CENTER_CROP);
        frame.addView(cover, new FrameLayout.LayoutParams(size, size));
        TextView letter = text(game.title.substring(0, 1), 64, 0xff5a473c, true);   // until there is a cover
        letter.setGravity(Gravity.CENTER);
        frame.addView(letter, 0, new FrameLayout.LayoutParams(size, size));
        if (!game.supported()) cover.setAlpha(0.35f);
        tile.addView(frame);

        TextView title = text(game.title, 15, TEXT, true);
        title.setMaxLines(2);
        title.setEllipsize(TextUtils.TruncateAt.END);
        title.setPadding(dp(2), dp(8), dp(2), 0);
        tile.addView(title);
        TextView state = text(game.supported() ? "Experimental" : "Not supported yet", 13, game.supported() ? ACCENT : DIM, false);
        state.setPadding(dp(2), dp(2), dp(2), 0);
        tile.addView(state);

        tile.setFocusable(true);
        tile.setDefaultFocusHighlightEnabled(false);   // the ring below instead
        tile.setClickable(true);
        tile.setContentDescription(game.title + ", " + state.getText());
        tile.setOnClickListener(v -> startActivity(new Intent(this, GamePageActivity.class).putExtra(GamePageActivity.ID, game.id)));
        tile.setOnFocusChangeListener((v, focused) -> {
            GradientDrawable ring = rounded(0);
            if (focused) ring.setStroke(dp(4), 0xffffffff);
            frame.setForeground(ring);
            frame.animate().scaleX(focused ? 1.03f : 1).scaleY(focused ? 1.03f : 1).setDuration(120);
        });
        new Thread(() -> {
            Bitmap b = game.cover(size);
            if (b != null) runOnUiThread(() -> cover.setImageBitmap(b));
        }, "cover").start();
        return tile;
    }
}
