// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.shadows.ShadowActivityManager;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.function.BooleanSupplier;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 33, qualifiers = "w864dp-h486dp-land")
@GraphicsMode(GraphicsMode.Mode.NATIVE)
public class ReportTest {
    private static final String GAME = "Shadow of the Colossus, CUSA08809, version 1.00";
    private final Context ctx = RuntimeEnvironment.getApplication();
    private final long started = System.currentTimeMillis() - 60_000;

    @Before
    public void aRunOfTheGame() throws Exception {
        ctx.getSharedPreferences(Settings.PREFS, Context.MODE_PRIVATE).edit().putString("player_name", "Zoë").commit();
        write(new File(ctx.getExternalFilesDir(null), "user/last_run.log"),
                "Runtime: game update overlaid from /storage/4A21-0000/Zoë and Bob/CUSA08809-patch\nRuntime: ImeDialog text: hello\nSTOP: Ajm codec 2 is not implemented\n");
        write(new File(ctx.getExternalFilesDir(null), "m0-report.txt"),
                "SotC-Android M0 report\nGPU driver loaded: custom: Macadamia Turnip (1.0.0) [/data/user/0/io.github.tenapato.macadamia/files/drivers/x/lib.so]\n"
                        + "device: Adreno (TM) 740 (vendor 0x5143, device 0x43050a01)\napi: 1.4.0\ndriver: turnip Mesa driver | Mesa 26.0.0 (id 18, conformance 1.4.0.0)\n");
        write(new File(ctx.getFilesDir(), MemWatch.FILE), "t=5s game rss 4.10 GB\n");
    }

    private static void write(File to, String text) throws Exception {
        Files.createDirectories(to.getParentFile().toPath());
        Files.write(to.toPath(), text.getBytes(StandardCharsets.UTF_8));
    }

    // ---- why it stopped -----------------------------------------------------------------------------

    @Test
    public void onlyAbnormalEndsAreStops() {
        assertNull(Report.why(ApplicationExitInfo.REASON_EXIT_SELF, 0));
        assertNull(Report.why(ApplicationExitInfo.REASON_USER_REQUESTED, 0));
        assertNull(Report.why(ApplicationExitInfo.REASON_USER_STOPPED, 0));
        assertNull(Report.why(ApplicationExitInfo.REASON_OTHER, 0));
        assertTrue(Report.why(ApplicationExitInfo.REASON_EXIT_SELF, 23).contains("code 23"));
        assertTrue(Report.why(ApplicationExitInfo.REASON_CRASH_NATIVE, 11).contains("signal 11"));
        assertTrue(Report.why(ApplicationExitInfo.REASON_LOW_MEMORY, 0).contains("memory"));
    }

    private void ended(String process, long when, int reason, int status) {
        ShadowActivityManager manager = Shadows.shadowOf(ctx.getSystemService(ActivityManager.class));
        manager.addApplicationExitInfo(ShadowActivityManager.ApplicationExitInfoBuilder.newBuilder()
                .setProcessName(process).setTimestamp(when).setReason(reason).setStatus(status).build());
    }

    @Test
    public void theFirstEndOfTheGameAfterItsStartCounts() {
        String app = ctx.getPackageName();
        ended(app + ":game", started - 1000, ApplicationExitInfo.REASON_CRASH_NATIVE, 6);     // the run before
        ended(app, started + 500, ApplicationExitInfo.REASON_CRASH, 0);                       // the app, not the game
        assertNull(Report.stop(ctx, started));
        ended(app + ":game", started + 2000, ApplicationExitInfo.REASON_CRASH_NATIVE, 11);
        ended(app + ":game", started + 9000, ApplicationExitInfo.REASON_EXIT_SELF, 0);        // the checks, later
        Report.Stop stop = Report.stop(ctx, started);
        assertNotNull(stop);
        assertEquals(started + 2000, stop.when);
        assertTrue(stop.why.contains("signal 11"));
    }

    // ---- what is in it ------------------------------------------------------------------------------

    @Test
    public void theTextsHaveTheVersionsAndNoPerson() {
        Map<String, String> texts = Report.texts(ctx, GAME, started, "The game stopped.");
        assertEquals(List.of("report.txt", "game-log.txt", "android-log.txt", "memory-log.txt"), new ArrayList<>(texts.keySet()));
        String summary = texts.get(Report.SUMMARY);
        for (String part : new String[] {"What happened: The game stopped.", "Game: " + GAME, "Driver used: custom: Macadamia Turnip (1.0.0)\n", "Mesa 26.0.0", "Adreno (TM) 740"})
            assertTrue(part + " in\n" + summary, summary.contains(part));
        String all = String.join("\n", texts.values());
        assertTrue(all.contains("STOP: Ajm codec 2 is not implemented"));
        assertTrue(all.contains("t=5s game rss"));
        for (String secret : new String[] {"Zoë", "Bob", "hello", "4A21-0000", "/data/user"}) assertFalse(secret, all.contains(secret));
    }

    @Test
    public void aLogOfAnotherRunIsNotUsed() {
        File log = new File(ctx.getExternalFilesDir(null), "user/last_run.log");
        assertTrue(log.setLastModified(started - 3_600_000));
        assertFalse(Report.ends(log, started, 1000, 1000).contains("STOP"));
        assertFalse(Report.ends(new File("/nowhere"), started, 1000, 1000).isEmpty());
    }

    @Test
    public void aLongLogKeepsWholeLinesOfBothEnds() throws Exception {
        StringBuilder text = new StringBuilder();
        for (int i = 0; i < 20000; ++i) text.append("line ").append(i).append(" é\n");
        File log = new File(ctx.getFilesDir(), "long.log");
        write(log, text.toString());
        String[] lines = Report.ends(log, started, 1000, 5000).split("\n");
        assertEquals("line 0 é", lines[0]);
        assertEquals("line 19999 é", lines[lines.length - 1]);
        int cut = 0;
        for (String l : lines) if (l.startsWith("[... ")) ++cut; else assertTrue(l, l.matches("line \\d+ é"));
        assertEquals(1, cut);
    }

    @Test
    public void truncatedLogsDropPrivateLinesEvenWithoutATrailingNewline() throws Exception {
        File log = new File(ctx.getFilesDir(), "private.log");
        String line = "Runtime: ImeDialog text: private";
        write(log, line);
        assertFalse(Report.ends(log, started, 4, 7).contains("private"));
        assertFalse(Report.logTail(new ByteArrayInputStream(line.getBytes()), 7).contains("private"));
        String tail = Report.logTail(new ByteArrayInputStream((line + "\nSTOP\n").getBytes()), 13);
        assertFalse(tail.contains("private"));
        assertTrue(tail.endsWith("STOP\n"));
        assertEquals("STOP", Report.logTail(new ByteArrayInputStream("STOP".getBytes()), 4));
    }

    private static Map<String, byte[]> unzip(byte[] zip) throws Exception {
        Map<String, byte[]> out = new LinkedHashMap<>();
        try (ZipInputStream in = new ZipInputStream(new ByteArrayInputStream(zip))) {
            for (ZipEntry e; (e = in.getNextEntry()) != null; ) out.put(e.getName(), in.readAllBytes());
        }
        return out;
    }

    // ---- the screens --------------------------------------------------------------------------------

    /** Work of other threads, then of the main one. */
    private static void until(BooleanSupplier done) throws Exception {
        for (int i = 0; i < 400; ++i) {
            if (done.getAsBoolean()) return;
            Thread.sleep(25);
            Shadows.shadowOf(Looper.getMainLooper()).idle();
        }
        fail("it never happened");
    }

    private static TextView find(View view, String start) {
        if (view instanceof TextView && ((TextView) view).getText().toString().startsWith(start)) return (TextView) view;
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); ++i) {
            TextView found = find(((ViewGroup) view).getChildAt(i), start);
            if (found != null) return found;
        }
        return null;
    }

    /** With REPORT_SHOTS=<folder> in the environment: how a screen looks, whole. */
    private static void look(View root, String name) throws Exception {
        String folder = System.getenv("REPORT_SHOTS");
        if (folder == null) return;
        View page = ((ViewGroup) ((ViewGroup) root).getChildAt(0)).getChildAt(0);
        Bitmap b = Bitmap.createBitmap(page.getWidth(), page.getHeight(), Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(b);
        canvas.drawColor(Palette.read(root.getContext()).background);
        page.draw(canvas);
        new File(folder).mkdirs();
        try (OutputStream out = new FileOutputStream(new File(folder, name + ".png"))) {
            b.compress(Bitmap.CompressFormat.PNG, 100, out);
        }
    }

    private void leavePicture() throws Exception {
        Bitmap b = Bitmap.createBitmap(192, 108, Bitmap.Config.ARGB_8888);
        b.eraseColor(0xff336699);
        File to = ReportActivity.picture(ctx);
        to.getParentFile().mkdirs();
        try (OutputStream out = new FileOutputStream(to)) {
            b.compress(Bitmap.CompressFormat.PNG, 100, out);
        }
    }

    @Test
    public void aReportOverTheRunningGameIsShownAndSharedWithItsPicture() throws Exception {
        leavePicture();
        byte[] taken = Files.readAllBytes(ReportActivity.picture(ctx).toPath());
        try (var controller = Robolectric.buildActivity(ReportActivity.class, ReportActivity.intent(ctx, GAME, started, null)).setup()) {
            ReportActivity activity = controller.get();
            View root = activity.findViewById(android.R.id.content);
            until(() -> find(root, "Share") != null);
            look(root, "running");
            assertNotNull(find(root, "What happened: The game was running."));
            assertNotNull(find(root, "Back to the game"));

            Map<String, byte[]> files = share(activity, root);
            assertEquals(List.of("report.txt", "game-log.txt", "android-log.txt", "memory-log.txt", "picture.png"), new ArrayList<>(files.keySet()));
            assertArrayEquals(taken, files.get("picture.png"));
            assertEquals(find(root, "What happened").getText().toString(), new String(files.get("report.txt"), StandardCharsets.UTF_8).trim());   // shown = sent

            find(root, "Leave the picture out").performClick();
            assertFalse(share(activity, root).containsKey("picture.png"));
            activity.finish();
        }
        assertFalse(ReportActivity.picture(ctx).exists());
    }

    /** Presses Share and reads the file as the other app would. */
    private Map<String, byte[]> share(ReportActivity activity, View root) throws Exception {
        find(root, "Share").performClick();
        Intent[] sheet = new Intent[1];
        until(() -> (sheet[0] = Shadows.shadowOf(activity).getNextStartedActivity()) != null);
        Intent send = sheet[0].getParcelableExtra(Intent.EXTRA_INTENT);
        assertEquals(Intent.ACTION_SEND, send.getAction());
        assertTrue((send.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION) != 0);
        android.net.Uri uri = send.getParcelableExtra(Intent.EXTRA_STREAM);
        Robolectric.setupContentProvider(ReportFiles.class, uri.getAuthority());
        try (InputStream in = ctx.getContentResolver().openInputStream(uri)) {
            return unzip(in.readAllBytes());
        }
    }

    @Test
    public void afterAStopThereIsNoPictureNotEvenAnOldOne() throws Exception {
        leavePicture();
        try (var controller = Robolectric.buildActivity(ReportActivity.class, ReportActivity.intent(ctx, GAME, started, "The game stopped. It crashed (signal 11).")).setup()) {
            View root = controller.get().findViewById(android.R.id.content);
            until(() -> find(root, "Share") != null);
            look(root, "stopped");
            assertNotNull(find(root, "None: the game is not running"));
            assertFalse(share(controller.get(), root).containsKey("picture.png"));
        }
    }

    @Test
    public void thePageOffersAReportWithTheReasonUntilNotNow() throws Exception {
        try (var controller = Robolectric.buildActivity(ReportActivity.class, ReportActivity.intent(ctx, GAME, started, "x")).setup()) {   // any screen of the app
            BaseActivity page = controller.get();
            until(() -> find(page.findViewById(android.R.id.content), "Share") != null);   // it is done with its own page
            LinearLayout holder = page.column();
            page.show(holder);
            ReportOffer.offer(page, holder, GAME, started);
            assertNotNull(find(holder, "Save a report"));
            assertNull(find(holder, "The game stopped"));

            ended(ctx.getPackageName() + ":game", started + 2000, ApplicationExitInfo.REASON_CRASH_NATIVE, 11);   // Android's note comes later
            until(() -> find(holder, "The game stopped") != null);
            assertNotNull(find(holder, "It crashed (signal 11)."));
            Shadows.shadowOf(Looper.getMainLooper()).idle();
            look(page.findViewById(android.R.id.content), "offer");
            find(holder, "Save a report").performClick();
            Intent opened = Shadows.shadowOf(page).getNextStartedActivity();
            assertEquals(ReportActivity.class.getName(), opened.getComponent().getClassName());

            find(holder, "Not now").performClick();
            holder.removeAllViews();
            ReportOffer.offer(page, holder, GAME, started);
            Thread.sleep(300);
            Shadows.shadowOf(Looper.getMainLooper()).idle();
            assertNull(find(holder, "The game stopped"));
            assertNotNull(find(holder, "Save a report"));
        }
    }

    @Test
    public void onlyReportsCanBeReadThroughTheProvider() throws Exception {
        write(new File(ctx.getCacheDir(), "secret.txt"), "x");
        Robolectric.setupContentProvider(ReportFiles.class, "io.github.tenapato.macadamia.reports");
        for (String path : new String[] {"secret.txt", "..%2Fsecret.txt", "a/macadamia-report-1.zip", ""}) {
            try (InputStream in = ctx.getContentResolver().openInputStream(android.net.Uri.parse("content://io.github.tenapato.macadamia.reports/" + path))) {
                fail(path + " was opened: " + in);
            } catch (java.io.FileNotFoundException expected) {
            }
        }
    }
}
