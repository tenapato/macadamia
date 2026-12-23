// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.tenapato.macadamia;

import android.graphics.Bitmap;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.system.Os;
import android.util.Log;
import android.view.PixelCopy;
import android.view.SurfaceView;
import android.view.WindowManager;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/**
 * The game, or for now the checks (Checks.java). Runs in its own process (":game"), started by HomeActivity. SDL3 owns the
 * surface, input and the native main thread; this class turns the launcher's settings into the
 * game's environment (as SotC-PC's launcher does) and passes paths and the GPU driver as argv.
 */
public class GameActivity extends SDLActivity {
    static final String TAG = "Macadamia";

    private long started;
    private boolean reporting;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // The GPU library reads its environment in static constructors, when libmain.so loads
        // (inside super.onCreate): everything must be in place before that.
        Settings settings = new Settings(this);
        try {
            File ext = getExternalFilesDir(null);
            File user = new File(ext != null ? ext : getFilesDir(), "user");
            File gpuDir = new File(user, "gpu");
            //noinspection ResultOfMethodCallIgnored
            gpuDir.mkdirs();
            Os.setenv("BB_GPU_USER_DIR", gpuDir.getAbsolutePath(), true);
            Os.setenv("HOME", getFilesDir().getAbsolutePath(), false);
            for (Map.Entry<String, String> e : settings.gameEnvironment(this).entrySet()) {
                Os.setenv(e.getKey(), e.getValue(), true);
            }
            String prepared = getIntent().getStringExtra("prepared");
            if (prepared != null) Os.setenv("SOTC_PREPARED_DIR", prepared, true);
            // Measurements (tools/bench-game.sh): NAME=value lines in the app's folder, which other apps cannot write.
            for (String line : Checks.text(new File(ext != null ? ext : getFilesDir(), "env.txt")).split("\n")) {
                int eq = line.indexOf('=');
                if (eq > 0) Os.setenv(line.substring(0, eq).trim(), line.substring(eq + 1).trim(), true);
            }
            Log.i(TAG, "game environment: " + settings.gameEnvironment(this));
        } catch (Exception e) {
            Log.e(TAG, "cannot set the native environment", e);
        }
        started = System.currentTimeMillis();
        MemWatch.start(this);
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        // The game cannot be restarted inside the same process (guest state, FEX, Vulkan): end
        // the ":game" process so the next JOGAR starts clean.
        if (isFinishing()) System.exit(0);
    }

    /**
     * "Report a problem" in the in-game menu, once the menu is off the screen (bbport_overlay.cpp, on its own thread): takes the picture and opens the
     * report over the game. PixelCopy reads the buffer that was last given to the screen, whoever drew it: a view's draw() would give black here.
     */
    @SuppressWarnings("unused")
    void reportProblem() {
        runOnUiThread(() -> {
            SurfaceView from = mSurface;
            if (reporting || from == null || isFinishing()) return;
            reporting = true;
            File to = ReportActivity.picture(this);
            //noinspection ResultOfMethodCallIgnored
            to.delete();   // never the picture of an earlier report
            try {
                Bitmap picture = Bitmap.createBitmap(from.getWidth(), from.getHeight(), Bitmap.Config.ARGB_8888);
                PixelCopy.request(from, picture, result -> new Thread(() -> {
                    if (result == PixelCopy.SUCCESS) save(picture, to);
                    else Log.w(TAG, "no picture for the report: PixelCopy error " + result);
                    runOnUiThread(this::openReport);
                }, "report picture").start(), new Handler(Looper.getMainLooper()));
            } catch (IllegalArgumentException e) {   // the surface is gone or has no size
                Log.w(TAG, "no picture for the report", e);
                openReport();
            }
        });
    }

    private static void save(Bitmap picture, File to) {
        //noinspection ResultOfMethodCallIgnored
        to.getParentFile().mkdirs();
        try (OutputStream out = new FileOutputStream(to)) {
            picture.compress(Bitmap.CompressFormat.PNG, 100, out);
        } catch (IOException e) {
            Log.w(TAG, "no picture for the report", e);
            //noinspection ResultOfMethodCallIgnored
            to.delete();
        }
    }

    private void openReport() {
        reporting = false;
        startActivity(ReportActivity.intent(this, getIntent().getStringExtra(ReportActivity.GAME), started, null));
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"c++_shared", "SDL3", "main"};
    }

    @Override
    protected String[] getArguments() {
        Settings settings = new Settings(this);
        List<String> args = new ArrayList<>();
        args.add("--native-lib-dir");
        args.add(getApplicationInfo().nativeLibraryDir);
        args.add("--files-dir");
        args.add(getFilesDir().getAbsolutePath());
        File ext = getExternalFilesDir(null);
        if (ext != null) {
            args.add("--external-dir");
            args.add(ext.getAbsolutePath());
        }

        String game = getIntent().getStringExtra("game");
        args.add(game != null ? "--app0" : "--checks");
        args.add(game != null ? game : Checks.dir(this).getAbsolutePath());

        DriverInstaller.Driver driver = null;
        try {
            driver = DriverInstaller.prepare(this, settings.str("driver"));
        } catch (Exception e) {
            Log.e(TAG, "GPU driver setup failed, falling back to the system driver", e);
        }
        if (driver != null) {
            args.add("--driver-dir");
            args.add(driver.dir);
            args.add("--driver-lib");
            args.add(driver.libraryName);
            args.add("--driver-name");
            args.add(driver.name);
        }
        Log.i(TAG, "native args: " + args);
        return args.toArray(new String[0]);
    }
}
