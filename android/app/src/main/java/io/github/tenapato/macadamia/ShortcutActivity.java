// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.TaskInfo;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.drawable.Icon;
import android.os.Bundle;

import java.util.ArrayList;
import java.util.List;

/**
 * What a game's icon on the home screen opens: it shows nothing itself. A game that is still running comes back as it was, otherwise it is started.
 * In a task of its own, so that opening it cannot end the running game's.
 */
public class ShortcutActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        String id = getIntent().getStringExtra(HomeActivity.GAME);
        if (id != null && !(id.equals(Library.lastPlayed(this)) && resumeGame())) {
            startActivity(new Intent(this, HomeActivity.class).putExtra(HomeActivity.GAME, id)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
        }
        finish();
    }

    private boolean resumeGame() {
        for (ActivityManager.AppTask task : getSystemService(ActivityManager.class).getAppTasks()) {
            TaskInfo info = task.getTaskInfo();
            if (info.topActivity == null || !info.topActivity.getClassName().equals(GameActivity.class.getName())) continue;
            task.moveToFront();
            return true;
        }
        return false;
    }

    // ---- making them ------------------------------------------------------------------------------

    static ShortcutInfo shortcut(Context ctx, Library.Game game) {
        Intent open = new Intent(Intent.ACTION_VIEW).setClass(ctx, ShortcutActivity.class).putExtra(HomeActivity.GAME, game.id);
        String name = game.title.replaceAll("[™®©]", "").trim();
        return new ShortcutInfo.Builder(ctx, "game-" + game.id).setShortLabel(name).setLongLabel(name).setIcon(icon(ctx, game)).setIntent(open).build();
    }

    /** The icon of a game that was removed says so. It works again when the game is back (refresh). */
    static void disable(Context ctx, Library.Game game) {
        ShortcutManager manager = ctx.getSystemService(ShortcutManager.class);
        if (manager != null) manager.disableShortcuts(List.of("game-" + game.id), "This game was removed from Macadamia");
    }

    /** Brings the icons that are on the home screen already up to date with this version of the app. */
    static void refresh(Context ctx) {
        ShortcutManager manager = ctx.getSystemService(ShortcutManager.class);
        if (manager == null) return;
        List<ShortcutInfo> update = new ArrayList<>();
        for (ShortcutInfo s : manager.getPinnedShortcuts()) {
            Library.Game game = Library.game(ctx, s.getId().replaceFirst("^game-", ""));
            if (game == null) continue;
            if (!s.isEnabled()) manager.enableShortcuts(List.of(s.getId()));
            update.add(shortcut(ctx, game));
        }
        if (!update.isEmpty()) manager.updateShortcuts(update);
    }

    /** The cover as an adaptive icon: launchers cut a shape out of the middle two thirds, so the picture fills exactly those. */
    private static Icon icon(Context ctx, Library.Game game) {
        Bitmap cover = game.cover(288);
        if (cover == null) return Icon.createWithResource(ctx, R.drawable.ic_launcher);
        final int size = 432, inner = size * 2 / 3, edge = (size - inner) / 2;
        Bitmap out = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(out);
        Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        canvas.drawBitmap(cover, null, new Rect(0, 0, size, size), paint);   // behind it, for launchers that show more
        canvas.drawBitmap(cover, null, new Rect(edge, edge, edge + inner, edge + inner), paint);
        return Icon.createWithAdaptiveBitmap(out);
    }
}
