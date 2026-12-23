// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.drawable.GradientDrawable;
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
        root.setBackgroundColor(BACK);
        ImageView art = new ImageView(this);
        art.setScaleType(ImageView.ScaleType.CENTER_CROP);
        art.setAlpha(0f);
        root.addView(art, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        View shade = new View(this);   // so that the text can be read over any picture
        shade.setBackground(new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[] {0xf21c1512, 0xcc1c1512, 0x661c1512}));
        root.addView(shade, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        LinearLayout page = column();
        page.setPadding(dp(40), dp(28), dp(40), dp(28));
        page.setGravity(Gravity.CENTER_VERTICAL);
        ImageView cover = new ImageView(this);
        cover.setBackground(rounded(CARD));
        cover.setClipToOutline(true);
        cover.setScaleType(ImageView.ScaleType.CENTER_CROP);
        page.addView(cover, new LinearLayout.LayoutParams(dp(120), dp(120)));
        LinearLayout.LayoutParams under = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        under.topMargin = dp(16);
        page.addView(text(game.title, 28, TEXT, true), under);
        String info = game.id + (game.version.isEmpty() ? "" : " · version " + game.version);
        if (game.lastPlayed > 0) info += " · played " + DateUtils.getRelativeTimeSpanString(game.lastPlayed, System.currentTimeMillis(), DateUtils.MINUTE_IN_MILLIS).toString().toLowerCase();
        page.addView(text(info, 15, DIM, false));
        page.addView(text(game.supported() ? "Experimental: it runs slowly and without most of its sound." : "Macadamia does not support this game yet.", 15, game.supported() ? ACCENT : BAD, false));

        LinearLayout row = new LinearLayout(this);
        play = button("Play", v -> play());
        play.setEnabled(game.supported());
        play.setFocusable(game.supported());
        row.addView(play);
        Button pin = button("Add to home screen", v -> pin());
        row.addView(pin);
        if (game.supported()) {
            Button shadows = button(shadowsLabel(), v -> {
                settings.put("fx_shadows", !settings.bool("fx_shadows"));
                ((Button) v).setText(shadowsLabel());
            });
            row.addView(shadows);
        } else {
            pin.setVisibility(View.GONE);
        }
        row.addView(button("Remove", v -> remove()));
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
        play.requestFocus();

        final int width = getResources().getDisplayMetrics().widthPixels;
        new Thread(() -> {
            Bitmap c = game.cover(dp(120)), b = game.background(width);
            runOnUiThread(() -> {
                if (c != null) cover.setImageBitmap(c);
                else cover.setVisibility(View.GONE);
                if (b != null) {
                    art.setImageBitmap(b);
                    art.animate().alpha(1).setDuration(250);
                }
            });
        }, "art").start();
    }

    /** The game in one line, for a report. */
    private String about() {
        return game.title + ", " + game.id + (game.version.isEmpty() ? "" : ", version " + game.version);
    }

    private String shadowsLabel() {
        return settings.bool("fx_shadows") ? "Sun shadows: on" : "Sun shadows: off (faster)";
    }

    private void remove() {
        new Thread(() -> {
            String size = Importer.gb(Library.size(game.dir));
            runOnUiThread(() -> {
                if (isFinishing()) return;
                new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle("Remove " + game.title + "?")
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
