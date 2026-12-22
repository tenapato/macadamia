// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Intent;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.GridLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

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
        showLibrary();   // a game may have been added, or played
    }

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
        View settings = button("Settings", v -> startActivity(new Intent(this, SettingsActivity.class)));
        LinearLayout.LayoutParams plain = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        top.addView(settings, plain);
        page.addView(top);

        List<Library.Game> games = Library.games(this);
        if (games.isEmpty()) {
            LinearLayout empty = card(page, "No games yet");
            empty.addView(text("Copy the folder of your own unpacked game (the one with eboot.bin and sce_sys) into this folder, and it appears here:\n\n"
                    + Library.folder(this) + "\n\nUninstalling Macadamia deletes that folder.", 15, DIM, false));
            show(page);
            settings.requestFocus();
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
