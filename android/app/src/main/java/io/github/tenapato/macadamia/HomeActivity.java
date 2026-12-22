// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.content.res.ColorStateList;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Locale;

/** The first screen: what the app can do today, the checks, the graphics driver and the credits. */
public class HomeActivity extends Activity {
    private static final int PICK_DRIVER = 1, RUN_NATIVE = 2;
    private static final int BACK = 0xff1c1512, CARD = 0xff2a201b, TEXT = 0xfff4e9dc, DIM = 0xffb9a797, ACCENT = 0xffe8a854, GOOD = 0xff8fce8b, BAD = 0xffff8a75;

    private Settings settings;
    private LinearLayout results;
    private TextView driver;
    private Button run;
    private boolean running;
    private LinearLayout gameCard;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        settings = new Settings(this);

        LinearLayout page = column();
        page.setPadding(dp(32), dp(24), dp(32), dp(32));
        page.addView(text("Macadamia", 30, TEXT, true));
        page.addView(text("Version " + version() + ". Early development.", 15, DIM, false));

        gameCard = card(page, "Game");
        showGame();

        LinearLayout checks = card(page, "Checks");
        checks.addView(text("Tests the recompiler, the processor and the graphics of this device. No game is needed. The screen changes colour for a few seconds.", 15, DIM, false));
        run = button("Run checks", v -> runChecks());
        checks.addView(run);
        results = column();
        checks.addView(results);

        LinearLayout graphics = card(page, "Graphics driver");
        driver = text("", 15, TEXT, false);
        graphics.addView(driver);
        LinearLayout row = new LinearLayout(this);
        row.addView(button("Choose", v -> chooseDriver()));
        row.addView(button("Add a driver (.zip)", v -> startActivityForResult(
                new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_DRIVER)));
        graphics.addView(row);

        LinearLayout device = card(page, "This device");
        device.addView(text(String.format(Locale.ROOT, "%s, %s %s, Android %s, %.1f GB of memory", Build.MODEL, Build.SOC_MANUFACTURER, Build.SOC_MODEL,
                Build.VERSION.RELEASE, Settings.totalRam(this) / 1073741824.0), 15, TEXT, false));

        LinearLayout about = card(page, "About");
        about.addView(text(asset("about.txt"), 14, DIM, false));
        about.addView(button("Licences", v -> showText("Licences", asset("licenses.txt"))));

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(BACK);
        scroll.setFillViewport(true);
        scroll.addView(page);
        scroll.setOnApplyWindowInsetsListener((v, insets) -> {
            android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom);
            return WindowInsets.CONSUMED;
        });
        setContentView(scroll);
        showDriver();
        run.requestFocus();
        if (state != null && state.getBoolean("results")) showNative();
        if (state == null && getIntent().getBooleanExtra("checks", false)) runChecks();   // android/check.sh
    }

    // ---- the game ---------------------------------------------------------------------------------

    private void showGame() {
        while (gameCard.getChildCount() > 1) gameCard.removeViewAt(1);
        File game = Games.find(this);
        if (game == null) {
            gameCard.addView(text("No game found. Put the folder of your own unpacked dump (with eboot.bin) here:\n"
                    + new File(getExternalFilesDir(null), "game/" + GameLocator.SERIALS[0]), 15, DIM, false));
            return;
        }
        gameCard.addView(text("Shadow of the Colossus, " + GameLocator.titleId(game) + ". Experimental: it may not start.", 15, DIM, false));
        Button play = button("Play", v -> play(game, (Button) v));
        LinearLayout row = new LinearLayout(this);
        row.addView(play);
        Button shadows = button("", v -> {
            settings.put("fx_shadows", !settings.bool("fx_shadows"));
            ((Button) v).setText(shadowsLabel());
        });
        shadows.setText(shadowsLabel());
        row.addView(shadows);
        gameCard.addView(row);
        if (getIntent().getBooleanExtra("play", false)) {   // adb shell am start ... --ez play true
            getIntent().removeExtra("play");
            play(game, play);
        }
    }

    private String shadowsLabel() {
        return settings.bool("fx_shadows") ? "Sun shadows: on" : "Sun shadows: off (faster)";
    }

    private void play(File game, Button button) {
        button.setEnabled(false);
        button.setText("Preparing…");
        new Thread(() -> {
            String error = null;
            try {
                if (!Games.prepared(this, game)) Games.prepare(this, game);
            } catch (IOException e) {
                error = e.getMessage();
            }
            final String message = error;
            runOnUiThread(() -> {
                button.setEnabled(true);
                button.setText("Play");
                if (message != null) showText("The game could not be prepared", message);
                else startActivity(new Intent(this, GameActivity.class).putExtra("game", game.getPath())
                        .putExtra("prepared", Games.preparedDir(this, game).getPath()));
            });
        }, "prepare").start();
    }

    // ---- checks -----------------------------------------------------------------------------------

    private void runChecks() {
        if (running) return;
        running = true;
        run.setEnabled(false);
        run.setText("Running…");
        results.removeAllViews();
        results.addView(text("Translating the test programs…", 15, DIM, false));
        new Thread(() -> {
            Checks.Result result = Checks.recompiler(this);
            runOnUiThread(() -> {
                results.removeAllViews();
                show(result);
                try {
                    Checks.clearNative(this);
                    startActivityForResult(new Intent(this, GameActivity.class), RUN_NATIVE);
                } catch (Exception e) {
                    show(new Checks.Result("Processor and graphics", false, String.valueOf(e.getMessage())));
                    finishChecks();
                }
            });
        }, "checks").start();
    }

    private void showNative() {
        for (Checks.Result r : Checks.nativeResults(this)) show(r);
        List<String> missing = Checks.missingVulkan(this);
        if (!missing.isEmpty()) results.addView(button("Missing driver features: " + missing.size(), v -> showText("Not offered by this driver", String.join("\n", missing))));
    }

    private void finishChecks() {
        running = false;
        run.setEnabled(true);
        run.setText("Run checks");
        run.requestFocus();
    }

    private void show(Checks.Result r) {
        TextView line = text((r.ok ? "✓  " : "✗  ") + r.name + ": " + r.text, 16, r.ok ? GOOD : BAD, false);
        line.setPadding(0, dp(8), 0, 0);
        results.addView(line);
    }

    // ---- driver -----------------------------------------------------------------------------------

    private void chooseDriver() {
        List<DriverInstaller.Entry> found = DriverInstaller.discover(this);
        String[] names = new String[found.size()];
        int current = 0;
        for (int i = 0; i < names.length; ++i) {
            names[i] = found.get(i).title + "\n" + found.get(i).detail;
            if (found.get(i).value.equals(settings.str("driver"))) current = i;
        }
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle("Graphics driver")
                .setSingleChoiceItems(names, current, (dialog, i) -> {
                    settings.put("driver", found.get(i).value);
                    showDriver();
                    dialog.dismiss();
                }).setNegativeButton("Cancel", null).show();
    }

    private void showDriver() {
        String value = settings.str("driver"), name = value;
        for (DriverInstaller.Entry e : DriverInstaller.discover(this)) if (e.value.equals(value)) name = e.title + " (" + e.detail + ")";
        driver.setText(name);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == RUN_NATIVE) {
            showNative();
            finishChecks();
        } else if (request == PICK_DRIVER && result == RESULT_OK && data != null && data.getData() != null) {
            try (InputStream in = getContentResolver().openInputStream(data.getData())) {
                if (in == null) throw new IOException("cannot open the file");
                settings.put("driver", DriverInstaller.importPackage(this, in, fileName(data.getData())));
                showDriver();
            } catch (IOException e) {
                Toast.makeText(this, e.getMessage(), Toast.LENGTH_LONG).show();
            }
        }
    }

    private String fileName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0);
        }
        return "driver.zip";
    }

    @Override
    protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putBoolean("results", !running && results.getChildCount() > 0);
    }

    // ---- views ------------------------------------------------------------------------------------

    private String version() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception e) {
            return "?";
        }
    }

    private String asset(String name) {
        try (InputStream in = getAssets().open(name)) {
            return new String(in.readAllBytes(), StandardCharsets.UTF_8).trim();
        } catch (IOException e) {
            return "missing: " + name;
        }
    }

    private void showText(String title, String body) {
        ScrollView scroll = new ScrollView(this);
        TextView view = text(body, 13, TEXT, false);
        view.setPadding(dp(24), dp(8), dp(24), dp(8));
        scroll.addView(view);
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle(title).setView(scroll).setPositiveButton("Close", null).show();
    }

    private LinearLayout column() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    private LinearLayout card(LinearLayout page, String title) {
        LinearLayout l = column();
        l.setPadding(dp(20), dp(16), dp(20), dp(16));
        l.setBackground(rounded(CARD));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(16);
        page.addView(l, p);
        l.addView(text(title, 19, ACCENT, true));
        return l;
    }

    private GradientDrawable rounded(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(12));
        return d;
    }

    private TextView text(String s, int sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setLineSpacing(0, 1.15f);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private Button button(String label, View.OnClickListener action) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(16);
        b.setTextColor(BACK);
        b.setPadding(dp(20), dp(10), dp(20), dp(10));
        GradientDrawable shape = rounded(ACCENT), focus = rounded(Color.WHITE);
        android.graphics.drawable.StateListDrawable states = new android.graphics.drawable.StateListDrawable();
        states.addState(new int[] {android.R.attr.state_focused}, focus);   // seen from a controller
        states.addState(new int[] {-android.R.attr.state_enabled}, rounded(DIM));
        states.addState(new int[] {}, shape);
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x40000000), states, null));
        b.setOnClickListener(action);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(12);
        p.rightMargin = dp(12);
        b.setLayoutParams(p);
        return b;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
