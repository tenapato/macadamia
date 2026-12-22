// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.StatFs;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

/**
 * Adds a game from a package (PKG): looks at what is in it, unpacks it next to the library and moves it in when it is complete. One at a time. It is a
 * service so that Android does not stop it when the player leaves the app.
 */
public class Importer extends Service {
    static {
        System.loadLibrary("sotc_prepare");
    }

    private static native int spawn(String program, String folder, int packageFd, int outputFd);
    private static native int await(int pid);
    private static native void stop(int pid);

    // ---- what is in a package -----------------------------------------------------------------------

    /** The parts of a package that can be read without unpacking it. */
    static final class Pkg {
        String id = "", title = "", version = "", category = "";
        long size;
        Bitmap cover;
    }

    /** Throws an IOException with a message for the player when the package cannot be added. */
    static Pkg inspect(Context ctx, Uri uri) throws IOException {
        try (ParcelFileDescriptor file = ctx.getContentResolver().openFileDescriptor(uri, "r")) {
            if (file == null) throw new IOException("The file cannot be opened.");
            FileDescriptor fd = file.getFileDescriptor();
            long there = file.getStatSize();
            ByteBuffer head = read(fd, 0, 0x440);   // big endian, as the format
            if (head.getInt(0) != 0x7f434e54) throw new IOException("This is not a PS4 package (.pkg).");
            if ((head.getInt(4) & 0x80000000) != 0)
                throw new IOException("This package is encrypted for the PlayStation Store, and Macadamia cannot open those. It needs a dump that you made from your own PS4.");
            Pkg p = new Pkg();
            p.size = head.getLong(0x430);
            if (there >= 0 && there < p.size) throw new IOException("The file is incomplete: it has " + gb(there) + " of " + gb(p.size) + ".");
            int count = head.getInt(0x10), table = head.getInt(0x18);
            if (count < 0 || count > 4096) throw new IOException("The package is damaged.");
            ByteBuffer entries = read(fd, table & 0xffffffffL, count * 32);
            byte[] sfo = null;
            for (int i = 0; i < count; ++i) {
                int id = entries.getInt(i * 32), size = entries.getInt(i * 32 + 20);
                long at = entries.getInt(i * 32 + 16) & 0xffffffffL;
                if (id == 0x1000 && size > 0 && size < 1 << 20) sfo = read(fd, at, size).array();
                if (id == 0x1200 && size > 0 && size < 16 << 20) {
                    byte[] png = read(fd, at, size).array();
                    p.cover = BitmapFactory.decodeByteArray(png, 0, png.length);
                }
            }
            if (sfo == null) throw new IOException("The package does not say which game it is.");
            p.id = Library.sfo(sfo, "TITLE_ID");
            p.title = Library.sfo(sfo, "TITLE");
            p.version = Library.sfo(sfo, "APP_VER").replaceFirst("^0(?=[0-9])", "");
            p.category = Library.sfo(sfo, "CATEGORY");
            if (!Library.validId(p.id)) throw new IOException("The package does not say which game it is.");
            if (p.category.startsWith("gp")) throw new IOException("This is an update for " + p.title + ", not the game. Macadamia cannot use updates yet.");
            if (!p.category.startsWith("gd")) throw new IOException("This is an extra for " + p.title + ", not a game.");
            long free = new StatFs(Library.folder(ctx).getParent()).getAvailableBytes(), need = p.size + p.size / 8 + (1L << 30);
            if (free < need) throw new IOException("There is not enough free space: it needs " + gb(need) + ", and " + gb(free) + " are free.");
            return p;
        } catch (ErrnoException | SecurityException | IllegalArgumentException | IndexOutOfBoundsException e) {
            Log.w(GameActivity.TAG, "inspect " + uri, e);
            throw new IOException("The file cannot be read. If it is in the cloud, copy it to this device first.");
        }
    }

    private static ByteBuffer read(FileDescriptor fd, long at, int size) throws ErrnoException, IOException {
        ByteBuffer b = ByteBuffer.allocate(size);
        while (b.hasRemaining()) {
            int n = Os.pread(fd, b.array(), b.position(), b.remaining(), at + b.position());
            if (n <= 0) throw new IOException("The package is incomplete or damaged.");
            b.position(b.position() + n);
        }
        b.rewind();
        return b;
    }

    static String gb(long bytes) {
        return String.format(java.util.Locale.ROOT, "%.1f GB", bytes / 1e9);
    }

    // ---- the import that is running -------------------------------------------------------------------

    static final class Job {
        final Pkg pkg;
        final Uri uri;
        volatile long done, total;
        volatile boolean cancelled, finished;
        volatile String error;
        private volatile int pid;

        Job(Pkg pkg, Uri uri) {
            this.pkg = pkg;
            this.uri = uri;
        }

        int percent() {
            return total > 0 ? (int) (done * 100 / total) : 0;
        }
    }

    /** The import that runs, or the last one until its result was shown. Main thread. */
    static Job job;
    /** Called on the main thread when the job changes. */
    static Runnable listener;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    static void start(Context ctx, Pkg pkg, Uri uri) {
        if (job != null && !job.finished) return;
        job = new Job(pkg, uri);
        ctx.startForegroundService(new Intent(ctx, Importer.class));
    }

    static void cancel() {
        if (job == null) return;
        job.cancelled = true;
        stop(job.pid);
    }

    private static File staging(Context ctx) {
        return new File(Library.folder(ctx).getParentFile(), "importing");
    }

    /** What an import that was cut off (a crash, an empty battery) left behind. */
    static void cleanUp(Context ctx) {
        if (job == null || job.finished) Library.delete(staging(ctx));
    }

    private static final int NOTE = 1;
    private static final String CHANNEL = "import";

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        final Job j = job;
        getSystemService(NotificationManager.class).createNotificationChannel(new NotificationChannel(CHANNEL, "Adding games", NotificationManager.IMPORTANCE_LOW));
        Notification note = note(j);
        if (Build.VERSION.SDK_INT >= 34) startForeground(NOTE, note, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        else startForeground(NOTE, note);
        if (j == null || j.finished) {   // Android started it again without a job
            stopSelf();
            return START_NOT_STICKY;
        }
        new Thread(() -> {
            String error = null;
            try {
                unpack(j);
            } catch (IOException | ErrnoException e) {
                Log.e(GameActivity.TAG, "import", e);
                error = e.getMessage();
            }
            Library.delete(staging(this));
            final String message = j.cancelled ? null : error;
            MAIN.post(() -> {
                j.error = message;
                j.finished = true;
                changed(j);
                stopForeground(STOP_FOREGROUND_REMOVE);
                stopSelf();
            });
        }, "import").start();
        return START_NOT_STICKY;
    }

    private Notification note(Job j) {
        Notification.Builder b = new Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.ic_nut).setOngoing(true).setOnlyAlertOnce(true)
                .setContentTitle(j == null ? "Adding a game" : "Adding " + j.pkg.title)
                .setContentIntent(PendingIntent.getActivity(this, 0, new Intent(this, HomeActivity.class), PendingIntent.FLAG_IMMUTABLE));
        if (j != null) b.setProgress(100, j.percent(), j.total == 0);
        return b.build();
    }

    private void changed(Job j) {
        if (!j.finished) getSystemService(NotificationManager.class).notify(NOTE, note(j));
        if (listener != null) listener.run();
    }

    private void unpack(Job j) throws IOException, ErrnoException {
        File staging = staging(this), to = new File(staging, j.pkg.id), log = new File(staging.getParentFile(), "import.log");
        Library.delete(staging);
        if (!to.mkdirs()) throw new IOException("The folder for the game cannot be made.");
        StringBuilder said = new StringBuilder();
        int status;
        ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
        try (ParcelFileDescriptor file = getContentResolver().openFileDescriptor(j.uri, "r")) {
            if (file == null) throw new IOException("The file cannot be opened.");
            j.pid = spawn(getApplicationInfo().nativeLibraryDir + "/libmacadamia_unpack.so", to.getPath(), file.getFd(), pipe[1].getFd());
        } finally {
            pipe[1].close();
        }
        if (j.pid <= 0) {
            pipe[0].close();
            throw new IOException("The unpacker does not start (" + -j.pid + ").");
        }
        if (j.cancelled) stop(j.pid);
        try (BufferedReader in = new BufferedReader(new InputStreamReader(new ParcelFileDescriptor.AutoCloseInputStream(pipe[0]), StandardCharsets.UTF_8))) {
            int shown = -1;
            for (String line; (line = in.readLine()) != null; ) {
                if (!line.startsWith("Progress-bytes: ")) {
                    if (said.length() < 20000) said.append(line).append('\n');
                    continue;
                }
                String[] w = line.split(" ");
                j.total = Long.parseLong(w[2]);
                j.done = Long.parseLong(w[1]);
                if (j.percent() == shown) continue;
                shown = j.percent();
                MAIN.post(() -> { if (!j.finished) changed(j); });
            }
        }
        status = await(j.pid);
        j.pid = 0;
        java.nio.file.Files.write(log.toPath(), said.append("status ").append(status).append('\n').toString().getBytes(StandardCharsets.UTF_8));
        if (j.cancelled) return;
        if (status != 0) throw new IOException("The package could not be unpacked. It may be damaged, or not a kind Macadamia can open.");
        if (!new File(to, "eboot.bin").isFile() || !new File(to, "sce_sys/param.sfo").isFile()) throw new IOException("The package has no game in it.");
        Library.install(this, to, j.pkg.id);
    }
}
