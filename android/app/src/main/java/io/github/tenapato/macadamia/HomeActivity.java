// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Intent;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Typeface;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.IOException;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import static android.view.ViewGroup.LayoutParams.MATCH_PARENT;
import static android.view.ViewGroup.LayoutParams.WRAP_CONTENT;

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
        if (state != null) selectedId = state.getString("selected");
        else {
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
        showLibrary();
    }

    @Override
    protected void onResume() {
        super.onResume();
        loadPalette();
        if (Importer.job == null) Importer.cleanUp(this);
        Importer.listener = this::importChanged;
        if (Importer.job != null && Importer.job.finished) importChanged();
        else showLibrary();   // a game may have been added, or played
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
        dialog().setTitle("Add " + pkg.title + "?").setMessage(question)
                .setIcon(pkg.cover == null ? null : new BitmapDrawable(getResources(), pkg.cover))
                .setNegativeButton("Cancel", null).setPositiveButton("Add", (d, w) -> {
                    Importer.start(this, pkg, uri);
                    showLibrary();
                }).show();
    }

    private View importing() {
        LinearLayout holder = column();
        LinearLayout card = card(holder, "Adding " + Importer.job.pkg.title);
        progress = text("", 15, colors.secondary, false);
        card.addView(progress);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminateTintList(ColorStateList.valueOf(colors.accent));
        bar.setProgressTintList(ColorStateList.valueOf(colors.accent));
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

    private String selectedId;
    private View add, settings;
    private final ExecutorService images = Executors.newFixedThreadPool(2);
    private volatile Shelf shelf;

    @Override
    protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putString("selected", selectedId);
    }

    @Override
    protected void onDestroy() {
        shelf = null;
        images.shutdownNow();
        super.onDestroy();
    }

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        View target = key == KeyEvent.KEYCODE_BUTTON_X ? add : key == KeyEvent.KEYCODE_BUTTON_Y ? settings : null;
        if (target == null) return super.onKeyDown(key, event);
        if (target.isEnabled() && event.getRepeatCount() == 0) target.performClick();
        return true;
    }

    private void showLibrary() {
        shelf = null;
        FrameLayout root = new FrameLayout(this);
        ImageView art = backdrop(root);
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        keepClear(scroll);
        root.addView(scroll);
        LinearLayout page = column();
        page.setPadding(dp(24), dp(8), dp(24), dp(16));
        scroll.addView(page);

        LinearLayout top = actions(510);
        top.setGravity(Gravity.CENTER_VERTICAL);
        ImageView brand = new ImageView(this);
        brand.setImageResource(R.drawable.macadamia);
        brand.setContentDescription("Macadamia");
        brand.setScaleType(ImageView.ScaleType.FIT_START);
        boolean narrow = top.getOrientation() == LinearLayout.VERTICAL;
        top.addView(brand, new LinearLayout.LayoutParams(narrow ? MATCH_PARENT : 0, dp(42), narrow ? 0 : 1));
        List<Library.Game> games = Library.games(this);
        LinearLayout controls = actions(320);
        add = button("+  Add game", games.isEmpty(), v -> startActivityForResult(
                new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_PKG));
        add.setEnabled(Importer.job == null || Importer.job.finished);
        settings = button("Settings", false, v -> startActivity(new Intent(this, SettingsActivity.class)));
        controls.addView(add);
        controls.addView(settings);
        top.addView(controls);
        page.addView(top);
        if (!add.isEnabled()) page.addView(importing());

        if (games.isEmpty()) {
            if (add.isEnabled()) {
                LinearLayout empty = column();
                empty.setGravity(Gravity.CENTER);
                empty.setPadding(dp(12), dp(24), dp(12), dp(24));
                TextView heading = text("No games yet", 28, colors.text, true);
                heading.setGravity(Gravity.CENTER);
                empty.addView(heading);
                TextView help = text("Choose a .pkg file from your own PS4 dump. Macadamia unpacks it on this device.\nUninstalling Macadamia deletes the games in its library.", 16, colors.secondary, false);
                help.setGravity(Gravity.CENTER);
                empty.addView(help);
                controls.removeView(add);
                LinearLayout.LayoutParams centered = new LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT);
                centered.topMargin = dp(16);
                empty.addView(add, centered);
                page.addView(empty, new LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT, 1));
            }
            setContentView(root);
            (add.isEnabled() ? add : settings).requestFocus();
            return;
        }

        shelf = new Shelf(games, art);
        shelf.populate(page);
        TextView hints = text("D-pad  Move       A  Details       X  Add game       Y  Settings", 14, colors.secondary, false);
        hints.setGravity(Gravity.END);
        hints.setPadding(0, dp(12), 0, 0);
        page.addView(hints);
        setContentView(root);
        shelf.select(shelf.index);
        View current = shelf.tiles.getChildAt(shelf.index);
        current.requestFocus();
        current.post(() -> current.requestRectangleOnScreen(new android.graphics.Rect(0, 0, current.getWidth(), current.getHeight()), true));
    }

    /** A new shelf invalidates pending artwork loads when the library or palette changes. */
    private final class Shelf {
        final List<Library.Game> games;
        final ImageView art;
        final LinearLayout tiles = new LinearLayout(HomeActivity.this);
        final TextView count = text("", 15, colors.secondary, true);
        final TextView title = text("", 40, colors.text, true);
        final TextView status = text("", 16, colors.accent, true);
        volatile int index;

        Shelf(List<Library.Game> games, ImageView art) {
            this.games = games;
            this.art = art;
        }

        void populate(LinearLayout page) {
            Configuration config = getResources().getConfiguration();
            LinearLayout hero = column();
            hero.setPadding(dp(6), dp(24), 0, dp(24));
            hero.setGravity(Gravity.CENTER_VERTICAL);
            title.setTypeface(Typeface.create("sans-serif-black", Typeface.ITALIC));
            title.setAllCaps(true);
            title.setLetterSpacing(-0.03f);
            title.setPadding(0, dp(6), dp(6), dp(6));
            hero.addView(count);
            hero.addView(title);
            hero.addView(status);
            int width = config.screenWidthDp;
            boolean narrow = width < 560 || config.fontScale > 1.25f;
            if (narrow) art.setAlpha(0.26f);
            page.addView(hero, new LinearLayout.LayoutParams(narrow ? MATCH_PARENT : dp(width / 2 - 24), WRAP_CONTENT, 1));
            HorizontalScrollView strip = new HorizontalScrollView(HomeActivity.this);
            strip.setHorizontalScrollBarEnabled(false);
            strip.setFocusable(false);
            strip.addView(tiles);
            page.addView(strip);
            int size = dp(Math.min(124, Math.max(76, width / 8)));
            int initial = 0;
            for (int i = 0; i < games.size(); i++) {
                if (games.get(i).id.equals(selectedId)) initial = i;
                LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(size, size);
                p.rightMargin = dp(10);
                tiles.addView(tile(i, size), p);
            }
            index = initial;
        }

        private View tile(int i, int size) {
            Library.Game game = games.get(i);
            FrameLayout tile = new FrameLayout(HomeActivity.this);
            tile.setBackground(rounded(colors.surface));
            tile.setClipToOutline(true);
            tile.setPadding(dp(5), dp(5), dp(5), dp(5));
            tile.setFocusable(true);
            tile.setDefaultFocusHighlightEnabled(false);
            tile.setForegroundGravity(Gravity.FILL);
            tile.setContentDescription(game.title + (game.supported() ? ", experimental" : ", not supported yet"));
            TextView letter = text(game.title.substring(0, game.title.offsetByCodePoints(0, 1)), 32, colors.secondary, true);
            letter.setGravity(Gravity.CENTER);
            tile.addView(letter);
            ImageView cover = new ImageView(HomeActivity.this);
            cover.setBackground(rounded(0));
            cover.setClipToOutline(true);
            cover.setScaleType(ImageView.ScaleType.CENTER_CROP);
            tile.addView(cover);
            tile.setOnClickListener(v -> {
                if (index != i) select(i);
                else startActivity(new Intent(HomeActivity.this, GamePageActivity.class).putExtra(GamePageActivity.ID, game.id));
            });
            tile.setOnFocusChangeListener((v, focused) -> {
                if (focused && index != i) select(i);
                decorate(v);
            });
            images.execute(() -> {
                if (shelf != this) return;
                Bitmap bitmap = game.cover(size);
                if (bitmap != null) runOnUiThread(() -> {
                    if (shelf == this) {
                        letter.setVisibility(View.GONE);
                        cover.setImageBitmap(bitmap);
                    }
                });
            });
            return tile;
        }

        void decorate(View tile) {
            GradientDrawable ring = rounded(0);
            if (tile.isSelected()) ring.setStroke(dp(tile.hasFocus() ? 4 : 3), colors.accent);
            tile.setForeground(ring);
        }

        void select(int next) {
            View old = tiles.getChildAt(index);
            old.setSelected(false);
            decorate(old);
            index = next;
            View selected = tiles.getChildAt(next);
            selected.setSelected(true);
            decorate(selected);
            Library.Game game = games.get(next);
            selectedId = game.id;
            count.setText("Library   /   " + (next + 1) + " of " + games.size());
            title.setText(game.title);
            status.setText(game.supported() ? "●  Experimental" : "○  Not supported yet");
            status.setTextColor(game.supported() ? colors.accent : colors.secondary);
            art.setImageDrawable(null);
            int width = getResources().getDisplayMetrics().widthPixels;
            images.execute(() -> {
                if (shelf != this || next != index) return;
                Bitmap b = game.background(width);
                if (b == null) b = game.cover(width / 2);
                Bitmap picture = b;
                runOnUiThread(() -> {
                    if (shelf == this && index == next) art.setImageBitmap(picture);
                });
            });
        }
    }
}
