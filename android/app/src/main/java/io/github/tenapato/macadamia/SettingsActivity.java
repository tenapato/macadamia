// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Intent;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Locale;

/** Appearance, touch controls, the graphics driver, the checks, the device and the credits. */
public class SettingsActivity extends BaseActivity {
    private static final int PICK_DRIVER = 1, RUN_NATIVE = 2;

    private Settings settings;
    private LinearLayout results;
    private TextView driver;
    private Button run, mint, amber;
    private boolean running;
    private Checks.Result recompiler;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        settings = new Settings(this);

        LinearLayout page = column();
        page.setPadding(dp(32), dp(24), dp(32), dp(32));
        page.addView(text("Settings", 30, colors.text, true));
        page.addView(text("Macadamia " + version(), 15, colors.secondary, false));

        LinearLayout appearance = card(page, "Interface color");
        LinearLayout choices = actions(320);
        mint = colorChoice("Mint", Palette.MINT);
        amber = colorChoice("Amber", Palette.AMBER);
        choices.addView(mint);
        choices.addView(amber);
        Configuration config = getResources().getConfiguration();
        if (config.screenWidthDp >= 560 * config.fontScale) {
            appearance.setOrientation(LinearLayout.HORIZONTAL);
            appearance.setGravity(Gravity.CENTER_VERTICAL);
            appearance.getChildAt(0).setLayoutParams(new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
            for (Button choice : new Button[] {mint, amber}) {
                ((LinearLayout.LayoutParams) choice.getLayoutParams()).topMargin = 0;
            }
        }
        appearance.addView(choices);

        LinearLayout checks = card(page, "Checks");
        checks.addView(text("Tests the recompiler, the processor and the graphics of this device. No game is needed. The screen changes colour for a few seconds.", 15, colors.secondary, false));
        run = button("Run checks", v -> runChecks());
        checks.addView(run);
        results = column();
        checks.addView(results);

        LinearLayout graphics = card(page, "Graphics driver");
        driver = text("", 15, colors.text, false);
        graphics.addView(driver);
        LinearLayout row = actions(480);
        row.addView(button("Choose", v -> chooseDriver()));
        row.addView(button("Add a driver (.zip)", v -> startActivityForResult(
                new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_DRIVER)));
        graphics.addView(row);

        LinearLayout controls = card(page, "Touch controls");
        controls.addView(text("The buttons on the screen while you play. Automatic hides them when you use a controller, and shows them again when you touch the screen. "
                + "The quick menu in the game has the same choice: swipe from the left edge, or press L3 + R3.", 15, colors.secondary, false));
        touch = button("", v -> chooseTouch());
        controls.addView(touch);

        LinearLayout device = card(page, "This device");
        device.addView(text(String.format(Locale.ROOT, "%s, %s %s, Android %s, %.1f GB of memory", Build.MODEL, Build.SOC_MANUFACTURER, Build.SOC_MODEL,
                Build.VERSION.RELEASE, Settings.totalRam(this) / 1073741824.0), 15, colors.text, false));

        LinearLayout about = card(page, "About");
        about.addView(text(asset("about.txt"), 14, colors.secondary, false));
        about.addView(button("Licences", v -> showText("Licences", asset("licenses.txt"))));

        show(page);
        showDriver();
        (colors == Palette.MINT ? mint : amber).requestFocus();
        if (state != null && state.getBoolean("results")) {
            if (state.containsKey("checkName")) {
                recompiler = new Checks.Result(state.getString("checkName"), state.getBoolean("checkOk"), state.getString("checkText"));
                show(recompiler);
            }
            showNative();
        }
        if (state == null && getIntent().getBooleanExtra("checks", false)) runChecks();   // android/check.sh
    }

    private Button colorChoice(String label, Palette palette) {
        boolean selected = colors == palette;
        Button choice = button(selected ? "✓  " + label : label, selected, v -> {
            if (palette == colors) return;
            palette.save(this);
            recreate();
        });
        choice.setSelected(selected);
        choice.setContentDescription(label);
        if (!selected) choice.setBackgroundTintList(ColorStateList.valueOf(colors.background));
        return choice;
    }

    // ---- checks -----------------------------------------------------------------------------------

    private void runChecks() {
        if (running) return;
        running = true;
        mint.setEnabled(false);
        amber.setEnabled(false);
        run.setEnabled(false);
        run.setText("Running…");
        results.removeAllViews();
        results.addView(text("Translating the test programs…", 15, colors.secondary, false));
        new Thread(() -> {
            Checks.Result result = Checks.recompiler(this);
            runOnUiThread(() -> {
                results.removeAllViews();
                recompiler = result;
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
        mint.setEnabled(true);
        amber.setEnabled(true);
        run.setEnabled(true);
        run.setText("Run checks");
        run.requestFocus();
    }

    private void show(Checks.Result r) {
        TextView line = text((r.ok ? "✓  " : "✗  ") + r.name + ": " + r.text, 16, r.ok ? 0xff8fce8b : colors.error, false);
        line.setPadding(0, dp(8), 0, 0);
        results.addView(line);
    }

    // ---- on-screen buttons ------------------------------------------------------------------------

    private Button touch;

    @Override
    protected void onResume() {
        super.onResume();
        touch.setText(TouchButtons.MODES[TouchButtons.mode(TouchButtons.file(getFilesDir()))]);   // the game can change it too
    }

    private void chooseTouch() {
        File file = TouchButtons.file(getFilesDir());
        dialog().setTitle("Touch controls")
                .setSingleChoiceItems(TouchButtons.MODES, TouchButtons.mode(file), (dialog, i) -> {
                    try {
                        TouchButtons.setMode(file, i);
                        touch.setText(TouchButtons.MODES[i]);
                    } catch (IOException e) {
                        Toast.makeText(this, e.getMessage(), Toast.LENGTH_LONG).show();
                    }
                    dialog.dismiss();
                }).setNegativeButton("Cancel", null).show();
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
        dialog().setTitle("Graphics driver")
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
        if (recompiler != null) {
            state.putString("checkName", recompiler.name);
            state.putString("checkText", recompiler.text);
            state.putBoolean("checkOk", recompiler.ok);
        }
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
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            byte[] buffer = new byte[8192];
            for (int n; (n = in.read(buffer)) != -1; ) bytes.write(buffer, 0, n);
            return bytes.toString(StandardCharsets.UTF_8.name()).trim();
        } catch (IOException e) {
            return "missing: " + name;
        }
    }
}
