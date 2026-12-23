// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.os.Build;
import android.provider.Settings.Global;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.TimeZone;
import java.util.concurrent.TimeUnit;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * A report about a problem with a game: what ReportActivity shows is what goes into the file. It is made on the device and stays there until the
 * player shares it. Personal data is taken out first (Scrub).
 *
 * Where it comes from: the game's own process writes user/last_run.log line by line (main.cpp) and memlog.txt (MemWatch), so both survive its end.
 * What only goes to Android's log (a crash with its stack, the translator's messages) is still there afterwards. Android also keeps why a process ended.
 */
final class Report {
    static final String SUMMARY = "report.txt", PICTURE = "picture.png";
    private static final int HEAD = 96 << 10, TAIL = 512 << 10;

    /** How the game ended, when that was not the player's or the game's own wish. */
    static final class Stop {
        final long when;
        final String why;

        Stop(long when, String why) {
            this.when = when;
            this.why = why;
        }
    }

    private Report() {}

    // ---- why it stopped -----------------------------------------------------------------------------

    /** How the game that was started at this time ended; null while it runs, or when it ended normally. */
    static Stop stop(Context ctx, long started) {
        ActivityManager manager = ctx.getSystemService(ActivityManager.class);
        ApplicationExitInfo first = null;   // the first end after the start: the checks use the same process later
        for (ApplicationExitInfo e : manager.getHistoricalProcessExitReasons(ctx.getPackageName(), 0, 0)) {
            if (!e.getProcessName().endsWith(":game") || e.getTimestamp() < started) continue;
            if (first == null || e.getTimestamp() < first.getTimestamp()) first = e;
        }
        String why = first == null ? null : why(first.getReason(), first.getStatus());
        return why == null ? null : new Stop(first.getTimestamp(), why);
    }

    /** In the player's words; null when nothing went wrong. */
    static String why(int reason, int status) {
        switch (reason) {
            case ApplicationExitInfo.REASON_CRASH:
                return "It crashed (error in the app).";
            case ApplicationExitInfo.REASON_CRASH_NATIVE:
                return "It crashed (signal " + status + ").";
            case ApplicationExitInfo.REASON_ANR:
                return "It did not respond any more.";
            case ApplicationExitInfo.REASON_LOW_MEMORY:
                return "Android closed it because the memory ran out.";
            case ApplicationExitInfo.REASON_SIGNALED:
                return "It was closed from outside (signal " + status + "). Often the memory ran out.";
            case ApplicationExitInfo.REASON_EXIT_SELF:   // 0: the player left, or the game ended
                return status == 0 ? null : "It stopped itself because of an error (code " + status + ").";
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE:
                return "It could not start.";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE:
                return "Android closed it because it used too much.";
            default:   // the player closed it, the app was updated, ...
                return null;
        }
    }

    // ---- what is in it ------------------------------------------------------------------------------

    /** The texts of the report by file name, the summary first. Slow: not for the main thread. */
    static Map<String, String> texts(Context ctx, String game, long started, String happened) {
        File ext = ctx.getExternalFilesDir(null), files = ext != null ? ext : ctx.getFilesDir();
        String player = new Settings(ctx).str("player_name"), device = Global.getString(ctx.getContentResolver(), Global.DEVICE_NAME);
        // Many devices are called what they are: that is the model, not a person.
        if (device != null && (Build.MODEL + " " + Build.MANUFACTURER + " " + Build.MODEL).toLowerCase(Locale.ROOT).contains(device.toLowerCase(Locale.ROOT))) device = null;

        Map<String, String> out = new LinkedHashMap<>();
        out.put(SUMMARY, summary(ctx, files, game, started, happened));
        out.put("game-log.txt", ends(new File(files, "user/last_run.log"), started, HEAD, TAIL));
        out.put("android-log.txt", logcat(started));
        out.put("memory-log.txt", ends(new File(ctx.getFilesDir(), MemWatch.FILE), started, 0, 16 << 10));
        for (Map.Entry<String, String> e : out.entrySet()) e.setValue(Scrub.clean(e.getValue(), player, device));
        return out;
    }

    private static String summary(Context ctx, File files, String game, long started, String happened) {
        String version = "?";
        try {
            version = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), 0).versionName;
        } catch (Exception ignored) {
        }
        String chosen = new Settings(ctx).str("driver"), title = chosen;
        for (DriverInstaller.Entry e : DriverInstaller.discover(ctx)) if (e.value.equals(chosen)) title = e.title + " (" + e.detail + ")";
        // What the last start really got: a driver that does not load is replaced by the device's own.
        String vulkan = ends(new File(files, "m0-report.txt"), started, 0, 64 << 10);
        SimpleDateFormat utc = new SimpleDateFormat("yyyy-MM-dd HH:mm 'UTC'", Locale.ROOT);
        utc.setTimeZone(TimeZone.getTimeZone("UTC"));
        return "What happened: " + happened
                + "\nGame: " + game
                + "\nStarted: " + utc.format(new Date(started)) + ", report made: " + utc.format(new Date())
                + "\n\nMacadamia: " + version
                + "\nDriver chosen: " + title
                + "\nDriver used: " + line(vulkan, "GPU driver loaded: ").replaceAll(" \\[.*", "")
                + "\nVulkan driver: " + line(vulkan, "driver: ")
                + "\nGraphics chip: " + line(vulkan, "device: ")
                + "\n\nDevice: " + Build.MANUFACTURER + " " + Build.MODEL + ", " + Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL
                + "\nAndroid: " + Build.VERSION.RELEASE + " (" + Build.DISPLAY + ")"
                + String.format(Locale.ROOT, "\nMemory: %.1f GB\n", Settings.totalRam(ctx) / 1073741824.0);
    }

    /** The rest of the line that starts like this. */
    static String line(String text, String start) {
        for (String l : text.split("\n")) if (l.startsWith(start)) return l.substring(start.length()).trim();
        return "not known";
    }

    /** The beginning and the end of a log. One from before the start is of another run. */
    static String ends(File log, long started, int head, int tail) {
        // (some file systems keep only every second one)
        if (!log.isFile() || log.lastModified() < started - 2000) return "There is no log of this run.\n";
        try (RandomAccessFile in = new RandomAccessFile(log, "r")) {
            long size = in.length();
            if (size <= head + tail) return read(in, 0, (int) size);
            String first = read(in, 0, head), last = read(in, size - tail, tail);
            // Whole lines only: a rule of Scrub may need the part that was cut off.
            first = first.substring(0, first.lastIndexOf('\n') + 1);
            int newline = last.indexOf('\n');
            last = newline < 0 ? "" : last.substring(newline + 1);
            return first + "[... " + (size - head - tail >> 10) + " KB left out ...]\n" + last;
        } catch (IOException e) {
            return "The log could not be read.\n";
        }
    }

    private static String read(RandomAccessFile in, long at, int length) throws IOException {
        byte[] data = new byte[length];
        in.seek(at);
        in.readFully(data);
        return new String(data, StandardCharsets.UTF_8);
    }

    /** What the app wrote to Android's log since the start. An app only sees its own lines, and only these tags are asked for. SotC-RT is last_run.log again. */
    private static String logcat(long started) {
        try {
            Process p = new ProcessBuilder("logcat", "-d", "-b", "main,crash", "-v", "threadtime", "-T", String.format(Locale.ROOT, "%d.%03d", started / 1000, started % 1000),
                    "-s", GameActivity.TAG, "SotC-FEX", "SotC-Prep", "SDL", "SDL/APP", "AndroidRuntime", "DEBUG", "libc").redirectErrorStream(true).start();
            p.getOutputStream().close();
            // -d ends by itself; the limit is for a device where it does not.
            Thread limit = new Thread(() -> {
                try {
                    if (!p.waitFor(10, TimeUnit.SECONDS)) p.destroyForcibly();
                } catch (InterruptedException ignored) {
                }
            }, "logcat limit");
            limit.setDaemon(true);
            limit.start();
            try (InputStream in = p.getInputStream()) {
                String text = logTail(in, TAIL);
                return text.isEmpty() ? "Android has no messages of this run.\n" : text;
            }
        } catch (IOException e) {
            return "Android's log could not be read.\n";
        }
    }

    /** Keep a bounded tail on Android 12 too. Never include a line whose identifying prefix was discarded. */
    static String logTail(InputStream in, int limit) throws IOException {
        byte[] ring = new byte[limit];
        int at = 0;
        long count = 0;
        for (int n; (n = in.read(ring, at, limit - at)) != -1; ) {
            at = (at + n) % limit;
            count += n;
        }
        if (count <= limit) return new String(ring, 0, (int) count, StandardCharsets.UTF_8);
        byte[] ordered = new byte[limit];
        System.arraycopy(ring, at, ordered, 0, limit - at);
        System.arraycopy(ring, 0, ordered, limit - at, at);
        String tail = new String(ordered, StandardCharsets.UTF_8);
        int newline = tail.indexOf('\n');
        return "[... the beginning is left out ...]\n" + (newline < 0 ? "" : tail.substring(newline + 1));
    }

    // ---- the file -----------------------------------------------------------------------------------

    static String fileName() {
        return "macadamia-report-" + new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date()) + ".zip";
    }

    /** picture: null for a report without one. */
    static void write(OutputStream to, Map<String, String> texts, byte[] picture) throws IOException {
        try (ZipOutputStream zip = new ZipOutputStream(to)) {
            for (Map.Entry<String, String> e : texts.entrySet()) {
                zip.putNextEntry(new ZipEntry(e.getKey()));
                zip.write(e.getValue().getBytes(StandardCharsets.UTF_8));
            }
            if (picture != null) {
                zip.putNextEntry(new ZipEntry(PICTURE));
                zip.write(picture);
            }
        }
    }
}
