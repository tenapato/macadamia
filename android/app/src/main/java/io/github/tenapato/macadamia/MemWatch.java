// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.tenapato.macadamia;

import android.content.Context;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.util.Locale;

/**
 * Memory reader of the game process: every 5 s, the game's RAM (RSS, swap), its GPU memory
 * (kgsl), the device's free memory and swap, to logcat (tag SotC-Mem) and to files/memlog.txt.
 * When Android's low memory killer ends the game (SIGKILL: the game cannot log anything), the
 * last line says how memory stood a few seconds before; the launcher shows it with the reason.
 */
final class MemWatch {
    static final String TAG = "SotC-Mem";
    static final String FILE = "memlog.txt";
    static final String PREVIOUS = "memlog_prev.txt";

    private MemWatch() {}

    static void start(Context ctx) {
        File log = new File(ctx.getFilesDir(), FILE);
        File prev = new File(ctx.getFilesDir(), PREVIOUS);
        if (log.isFile()) {
            //noinspection ResultOfMethodCallIgnored
            prev.delete();
            //noinspection ResultOfMethodCallIgnored
            log.renameTo(prev);
        }
        final int pid = android.os.Process.myPid();
        // SOTC_MEMWATCH_MS: the interval (default 5000; the benchmark uses 1000 to catch the
        // seconds before a low-memory closing).
        long every = 5000;
        try {
            String v = android.system.Os.getenv("SOTC_MEMWATCH_MS");
            if (v != null) every = Math.max(200, Long.parseLong(v.trim()));
        } catch (Exception ignored) {
        }
        final long interval = every;
        final long start = android.os.SystemClock.elapsedRealtime();
        Thread t = new Thread(() -> {
            while (true) {
                String line = sample(pid, (android.os.SystemClock.elapsedRealtime() - start) / 1000);
                Log.i(TAG, line);
                try (FileWriter out = new FileWriter(log, true)) {
                    out.write(line + "\n");
                } catch (Exception ignored) {
                }
                try {
                    Thread.sleep(interval);
                } catch (InterruptedException e) {
                    return;
                }
            }
        }, "SotcMemWatch");
        t.setDaemon(true);
        t.setPriority(Thread.MIN_PRIORITY);
        t.start();
    }

    /** One line: "t=120s game rss 4.10 GB swap 0.60 GB gpu 3.20 GB | device free 0.70 GB swap free 9.4 GB". */
    static String sample(int pid, long seconds) {
        long rss = field("/proc/self/status", "VmRSS:");
        long swap = field("/proc/self/status", "VmSwap:");
        long avail = field("/proc/meminfo", "MemAvailable:");
        long swapFree = field("/proc/meminfo", "SwapFree:");
        // kgsl: "kernel" is all the GPU memory of the process (mapped or not), never swapped.
        long gpu = number("/sys/class/kgsl/kgsl/proc/" + pid + "/kernel");
        if (gpu < 0) gpu = number("/sys/class/kgsl/kgsl/proc/" + pid + "/gpumem_mapped");
        String pressure = firstLine("/proc/pressure/memory");
        return String.format(Locale.ROOT,
                "t=%ds game rss %.2f GB swap %.2f GB gpu %s | device free %.2f GB swap free %.2f GB%s",
                seconds, gb(rss * 1024), gb(swap * 1024), gpu < 0 ? "?" : String.format(Locale.ROOT, "%.2f GB", gb(gpu)),
                gb(avail * 1024), gb(swapFree * 1024), pressure.isEmpty() ? "" : " | psi " + pressure);
    }

    private static double gb(long bytes) {
        return bytes / 1073741824.0;
    }

    /** A "Name:   123 kB" field, in kB; -1 when missing. */
    private static long field(String path, String name) {
        try (BufferedReader in = new BufferedReader(new FileReader(path))) {
            for (String l; (l = in.readLine()) != null; ) {
                if (l.startsWith(name)) return Long.parseLong(l.substring(name.length()).trim().split("\\s+")[0]);
            }
        } catch (Exception ignored) {
        }
        return -1;
    }

    private static long number(String path) {
        try {
            return Long.parseLong(firstLine(path).trim());
        } catch (Exception e) {
            return -1;
        }
    }

    private static String firstLine(String path) {
        try (BufferedReader in = new BufferedReader(new FileReader(path))) {
            String l = in.readLine();
            return l == null ? "" : l.trim();
        } catch (Exception e) {
            return "";
        }
    }

    /** The last line the reader wrote in the previous game session ("" if none). */
    static String lastLine(Context ctx, String name) {
        String last = "";
        try (BufferedReader in = new BufferedReader(new FileReader(new File(ctx.getFilesDir(), name)))) {
            for (String l; (l = in.readLine()) != null; ) if (!l.isEmpty()) last = l;
        } catch (Exception ignored) {
        }
        return last;
    }
}
