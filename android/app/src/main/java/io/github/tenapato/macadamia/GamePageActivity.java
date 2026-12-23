// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Intent;
import android.content.pm.ShortcutManager;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.os.Bundle;
import android.text.format.DateUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.Toast;

import java.io.IOException;

/** One game: play it, put it on the home screen, and its options. */
public class GamePageActivity extends BaseActivity {
    static final String ID = "id", PLAY = "play";

    private Settings settings;
    private Library.Game game;
    private Button play;
    private LinearLayout report;
    private GameSaves saves;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        settings = new Settings(this);
        String id = getIntent().getStringExtra(ID);
        game = id == null ? null : Library.game(this, id);
        if (game == null) {   // a shortcut to a game that is gone
            Toast.makeText(this, "This game is not in the library any more", Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        build();
        if (state == null && getIntent().getBooleanExtra(PLAY, false) && game.supported()) play();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (report != null) ReportOffer.show(this, report, game.id, about());   // back from the game, or it stopped
        if (saves != null) saves.refresh();   // the game may have saved
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (saves != null && result == RESULT_OK) saves.picked(request, data);
    }

    private void build() {
        FrameLayout root = new FrameLayout(this);
        ImageView art = backdrop(root);
        art.setAlpha(0f);

        LinearLayout page = column();
        page.setPadding(dp(40), dp(28), dp(40), dp(28));
        page.setGravity(Gravity.CENTER_VERTICAL);
        ImageView cover = new ImageView(this);
        cover.setBackground(rounded(colors.surface));
        cover.setClipToOutline(true);
        cover.setScaleType(ImageView.ScaleType.CENTER_CROP);
        page.addView(cover, new LinearLayout.LayoutParams(dp(120), dp(120)));
        LinearLayout.LayoutParams under = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        under.topMargin = dp(16);
        page.addView(text(game.title, 28, colors.text, true), under);
        String info = game.id + (game.version.isEmpty() ? "" : " · version " + game.version);
        if (game.lastPlayed > 0) info += " · played " + DateUtils.getRelativeTimeSpanString(game.lastPlayed, System.currentTimeMillis(), DateUtils.MINUTE_IN_MILLIS).toString().toLowerCase();
        page.addView(text(info, 15, colors.secondary, false));
        page.addView(text(game.supported() ? "Experimental: it runs slowly and without most of its sound." : "Macadamia does not support this game yet.", 15, game.supported() ? colors.accent : colors.error, false));

        LinearLayout row = actions(780);
        play = button("Play", v -> play());
        play.setEnabled(game.supported());
        play.setFocusable(game.supported());
        row.addView(play);
        Button pin = button("Add to home screen", false, v -> pin());
        row.addView(pin);
        if (game.supported()) {
            Switch shadows = new Switch(this);
            shadows.setText("Sun shadows");
            shadows.setTooltipText("Turn off for faster play");
            shadows.setTextColor(colors.text);
            shadows.setTextSize(16);
            shadows.setChecked(settings.bool("fx_shadows"));
            shadows.setSwitchPadding(dp(14));
            shadows.setMinHeight(dp(48));
            shadows.setBackground(rounded(colors.surface));
            shadows.setThumbTintList(new ColorStateList(
                    new int[][] {{android.R.attr.state_checked}, {}}, new int[] {colors.accent, colors.secondary}));
            shadows.setPadding(dp(14), dp(12), dp(14), dp(12));
            focusRing(shadows);
            shadows.setOnCheckedChangeListener((v, on) -> settings.put("fx_shadows", on));
            row.addView(shadows, new LinearLayout.LayoutParams((LinearLayout.LayoutParams) pin.getLayoutParams()));
        } else {
            pin.setVisibility(View.GONE);
        }
        Button remove = button("Remove", false, v -> remove());
        remove.setTextColor(colors.error);
        row.addView(remove);
        page.addView(row);
        report = column();
        page.addView(report);
        if (game.supported()) {
            saves = new GameSaves(this, game);
            page.addView(saves.view());
        }

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.addView(page);
        keepClear(scroll);
        root.addView(scroll);
        setContentView(root);
        if (game.supported()) play.requestFocus();
        else remove.requestFocus();

        final int width = getResources().getDisplayMetrics().widthPixels;
        new Thread(() -> {
            Bitmap c = game.cover(dp(120)), b = game.background(width);
            runOnUiThread(() -> {
                if (c != null) cover.setImageBitmap(c);
                else cover.setVisibility(View.GONE);
                if (b != null) {
                    art.setImageBitmap(b);
                    art.animate().alpha(0.28f).setDuration(250);
                }
            });
        }, "art").start();
    }

    /** The game in one line, for a report. */
    private String about() {
        return game.title + ", " + game.id + (game.version.isEmpty() ? "" : ", version " + game.version);
    }

    private void remove() {
        new Thread(() -> {
            String size = Importer.gb(Library.size(game.dir));
            runOnUiThread(() -> {
                if (isFinishing()) return;
                android.app.AlertDialog confirm = dialog().setTitle("Remove " + game.title + "?")
                        .setMessage("Its files are deleted from Macadamia, which frees " + size + ". The package you added it from and your saves stay.")
                        .setNegativeButton("Cancel", null).setPositiveButton("Remove", (d, w) -> {
                            play.setEnabled(false);
                            new Thread(() -> {
                                boolean gone = Library.remove(this, game);
                                ShortcutActivity.disable(this, game);
                                runOnUiThread(() -> {
                                    Toast.makeText(this, gone ? "Removed" : "Some files could not be deleted", Toast.LENGTH_LONG).show();
                                    finish();
                                });
                            }, "remove").start();
                        }).show();
                confirm.getButton(android.app.AlertDialog.BUTTON_NEGATIVE).requestFocus();
            });
        }, "size").start();
    }

    // ---- play -------------------------------------------------------------------------------------

    private boolean savesBusy() {
        if (!GameSaves.busy()) return false;
        Toast.makeText(this, "Wait for the save copy or restore to finish, then press Play.", Toast.LENGTH_LONG).show();
        return true;
    }

    private void play() {
        if (savesBusy()) return;
        play.setEnabled(false);
        play.setText("Preparing…");
        new Thread(() -> {
            String error = null;
            try {
                GameSaves.recover(this, game);
                Library.prepare(this, game);
            } catch (IOException e) {
                error = e.getMessage();
            }
            final String message = error;
            runOnUiThread(() -> {
                play.setEnabled(true);
                play.setText("Play");
                if (isFinishing()) return;
                if (message != null) {
                    showText("The game could not be prepared", message);
                    return;
                }
                if (isDestroyed() || savesBusy()) return;
                Library.notePlayed(this, game);
                startActivity(new Intent(this, GameActivity.class).putExtra("game", game.dir.getPath()).putExtra(ReportActivity.GAME, about())
                        .putExtra("prepared", Library.preparedDir(this, game).getPath()));
            });
        }, "prepare").start();
    }

    // ---- home screen ------------------------------------------------------------------------------

    private void pin() {
        ShortcutManager manager = getSystemService(ShortcutManager.class);
        if (manager == null || !manager.isRequestPinShortcutSupported()) {
            showText("Your home screen does not take shortcuts", "The launcher you use as home screen does not let apps add icons. Another launcher may.");
            return;
        }
        manager.requestPinShortcut(ShortcutActivity.shortcut(this, game), null);
        Toast.makeText(this, "Confirm it on your home screen", Toast.LENGTH_LONG).show();   // on the Thor that question can be on the other screen
    }
}
