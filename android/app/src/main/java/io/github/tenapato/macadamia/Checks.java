// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Context;
import android.content.res.AssetManager;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.TimeUnit;

/**
 * Shows that the parts of the app work on this device, without a game.
 *  - The recompiler: it translates two small PS4-style programs (assets/selftest, made by tests/recomp/run.py --export) here on the device.
 *    The programs then run, and every value they report is compared with what the original x86-64 code gave.
 *  - The processor (JIT) and the graphics: GameActivity runs them in its own process, and leaves its results in dir().
 * The results stay in dir() as text files.
 */
final class Checks {
    static final class Result {
        final String name;
        final boolean ok;
        final String text;

        Result(String name, boolean ok, String text) {
            this.name = name;
            this.ok = ok;
            this.text = text;
        }
    }

    private static final String[] NATIVE = {"vulkan.txt", "cpu.txt", "frames.txt", "renderer.txt"};

    private Checks() {}

    static File dir(Context ctx) {
        File ext = ctx.getExternalFilesDir(null);
        File dir = new File(ext != null ? ext : ctx.getFilesDir(), "checks");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        return dir;
    }

    /** Before GameActivity starts: a result of an earlier run must not pass for one of this run. */
    static void clearNative(Context ctx) throws IOException {
        for (String name : NATIVE) Files.deleteIfExists(new File(dir(ctx), name).toPath());
    }

    // ---- the recompiler -------------------------------------------------------------------------

    static Result recompiler(Context ctx) {
        StringBuilder log = new StringBuilder();
        Result result;
        try {
            File work = new File(ctx.getFilesDir(), "selftest");
            deleteTree(work);
            copyAssets(ctx.getAssets(), "selftest", work);
            File bundle = new File(ctx.getFilesDir(), "bundle");
            deleteTree(bundle);
            copyAssets(ctx.getAssets(), "bundle", bundle);
            int values = 0;
            long millis = 0;
            List<String> wrong = new ArrayList<>();
            for (String program : new String[] {"alpha", "beta"}) {
                File lib = new File(work, program + ".so");
                long start = System.nanoTime();
                run(ctx, work, log, 120, "libmacadamia_recomp.so", "--elf", program + ".elf", "--boot", program + "/image.bin", "--prx-dir", ".",
                    "--so", lib.getPath(), "--bundle-dir", bundle.getPath(), "--resume-entries", "--clean-work", "--no-nice");
                millis += (System.nanoTime() - start) / 1_000_000;
                Map<String, String> got = parse(run(ctx, work, log, 60, "libmacadamia_testhost.so", program + "/image.bin", lib.getPath()));
                Map<String, String> want = parse(text(new File(work, program + ".expected")));
                if (want.size() < 2) throw new IOException("no expected values for " + program);
                for (Map.Entry<String, String> e : want.entrySet()) {
                    ++values;
                    if (!e.getValue().equals(got.get(e.getKey())))
                        wrong.add(program + " " + e.getKey() + ": expected " + e.getValue() + ", got " + got.get(e.getKey()));
                }
            }
            for (String w : wrong) log.append("WRONG ").append(w).append('\n');
            result = new Result("Recompiler", wrong.isEmpty(), wrong.isEmpty()
                    ? "2 test programs translated here in " + millis + " ms, " + values + " of " + values + " results correct"
                    : wrong.size() + " of " + values + " results wrong, first: " + wrong.get(0));
        } catch (Exception e) {
            Log.e(GameActivity.TAG, "recompiler check", e);
            log.append(e).append('\n');
            result = new Result("Recompiler", false, String.valueOf(e.getMessage()));
        }
        try {
            Files.write(new File(dir(ctx), "recompiler.txt").toPath(),
                        ((result.ok ? "PASS " : "FAIL ") + result.text + "\n\n" + log).getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            Log.w(GameActivity.TAG, "cannot write recompiler.txt", e);
        }
        return result;
    }

    /** Runs a program of the APK. Android only lets an app start programs that were installed with it, and those must be named lib*.so. */
    private static String run(Context ctx, File cwd, StringBuilder log, int seconds, String program, String... args) throws Exception {
        String libs = ctx.getApplicationInfo().nativeLibraryDir;
        List<String> command = new ArrayList<>();
        command.add(libs + "/" + program);
        command.addAll(List.of(args));
        ProcessBuilder builder = new ProcessBuilder(command).directory(cwd).redirectErrorStream(true);
        builder.environment().put("LD_LIBRARY_PATH", libs);
        builder.environment().put("TMPDIR", ctx.getCacheDir().getPath());
        Process process = builder.start();
        process.getOutputStream().close();
        StringBuilder out = new StringBuilder();
        Thread reader = new Thread(() -> {
            try (BufferedReader in = new BufferedReader(new InputStreamReader(process.getInputStream(), StandardCharsets.UTF_8))) {
                for (String line; (line = in.readLine()) != null; ) synchronized (out) { out.append(line).append('\n'); }
            } catch (IOException ignored) {
            }
        });
        reader.start();
        // The end of the output, not waitFor(time) first: Android's looks only every 100 ms, and the caller measures the time.
        reader.join(seconds * 1000L);
        boolean finished = !reader.isAlive() && process.waitFor(5, TimeUnit.SECONDS);
        if (!finished) {
            process.destroyForcibly();
            reader.join(5000);
        }
        String text;
        synchronized (out) { text = out.toString(); }
        log.append("$ ").append(program).append(' ').append(String.join(" ", args)).append('\n').append(text);
        if (!finished) throw new IOException(program + " did not finish in " + seconds + " s");
        if (process.exitValue() != 0) {
            String[] lines = text.trim().split("\n");
            throw new IOException(program + " stopped with status " + process.exitValue() + ": " + lines[lines.length - 1]);
        }
        return text;
    }

    /** "name value" lines; the last line of a program that finished is "done". */
    private static Map<String, String> parse(String text) {
        Map<String, String> out = new LinkedHashMap<>();
        for (String line : text.split("\n")) {
            int space = line.indexOf(' ');
            out.put(space < 0 ? line : line.substring(0, space), space < 0 ? "" : line.substring(space + 1));
        }
        return out;
    }

    // ---- what GameActivity left -------------------------------------------------------------------

    static List<Result> nativeResults(Context ctx) {
        List<Result> out = new ArrayList<>();
        String cpu = text(new File(dir(ctx), "cpu.txt")), vulkan = text(new File(dir(ctx), "vulkan.txt")), frames = text(new File(dir(ctx), "frames.txt"));

        int pass = count(cpu, "[PASS]"), fail = count(cpu, "[FAIL]");
        boolean cpuOk = pass > 0 && fail == 0 && cpu.contains("M1 OK");
        out.add(new Result("Processor (JIT)", cpuOk, cpu.isEmpty() ? "stopped before a result" : pass + " of " + (pass + fail) + " tests passed"));

        Map<String, String> f = parse(frames);
        boolean drew = f.containsKey("done") && "0".equals(f.get("failed"));
        String device = after(vulkan, "\ndevice: "), driver = after(vulkan, "\ndriver: ");
        String text = vulkan.isEmpty() ? "stopped before a result" : device.isEmpty() ? "Vulkan did not start" : device.replaceAll(" \\(vendor.*", "") + ", " + driver;
        if (f.containsKey("done")) text += ". Drew " + f.get("drawn") + " frames at " + f.get("fps") + " FPS";
        else if (!device.isEmpty()) text += ". No frames were drawn";
        out.add(new Result("Graphics (Vulkan)", drew, text));

        String renderer = text(new File(dir(ctx), "renderer.txt"));
        boolean ready = renderer.startsWith("ready");
        out.add(new Result("Game renderer", ready, ready ? "starts with this driver" : renderer.isEmpty() ? "not reached"
                : "does not start with this driver. Add a Turnip driver below and run the checks again"));
        return out;
    }

    /** The Vulkan features and extensions the renderer would use and this driver does not have. */
    static List<String> missingVulkan(Context ctx) {
        List<String> out = new ArrayList<>();
        for (String line : text(new File(dir(ctx), "vulkan.txt")).split("\n")) if (line.startsWith("  - ")) out.add(line.substring(4).trim());
        return out;
    }

    private static String after(String text, String label) {
        int at = text.indexOf(label);
        if (at < 0) return "";
        int end = text.indexOf('\n', at + label.length());
        return text.substring(at + label.length(), end < 0 ? text.length() : end);
    }

    private static int count(String text, String word) {
        int n = 0;
        for (int at = text.indexOf(word); at >= 0; at = text.indexOf(word, at + 1)) ++n;
        return n;
    }

    // ---- files ------------------------------------------------------------------------------------

    static String text(File f) {
        try {
            return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    private static void copyAssets(AssetManager assets, String path, File to) throws IOException {
        String[] names = assets.list(path);
        if (names != null && names.length > 0) {
            if (!to.isDirectory() && !to.mkdirs()) throw new IOException("cannot create " + to);
            for (String name : names) copyAssets(assets, path + "/" + name, new File(to, name));
            return;
        }
        try (InputStream in = assets.open(path); OutputStream out = new FileOutputStream(to)) {
            byte[] buffer = new byte[1 << 16];
            for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
        }
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }
}
