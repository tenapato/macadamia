// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * The games in the app's folder: every folder in files/game with an eboot.bin and a sce_sys/param.sfo. Name, version and pictures are the game's own,
 * read from the player's dump; none of them is in the app.
 */
final class Library {
    static {
        System.loadLibrary("sotc_prepare");
    }

    private static native int prepare(String gameDir, String outputDir, String[] systemModules, StringBuilder error);

    static final class Game {
        final File dir;
        final String id, title, version;
        final long lastPlayed;

        Game(File dir, String id, String title, String version, long lastPlayed) {
            this.dir = dir;
            this.id = id;
            this.title = title;
            this.version = version;
            this.lastPlayed = lastPlayed;
        }

        /** Whether the runtime knows this game. Everything else would only crash. */
        boolean supported() {
            return Arrays.asList(GameLocator.SERIALS).contains(id);
        }

        Bitmap cover(int size) {
            return picture("icon0.png", size);
        }

        Bitmap background(int width) {
            Bitmap b = picture("pic1.png", width);
            return b != null ? b : picture("pic0.png", width);
        }

        private Bitmap picture(String name, int width) {
            String path = new File(dir, "sce_sys/" + name).getPath();
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(path, o);
            if (o.outWidth <= 0) return null;
            o.inSampleSize = 1;
            while (o.outWidth / (o.inSampleSize * 2) >= width) o.inSampleSize *= 2;
            o.inJustDecodeBounds = false;
            return BitmapFactory.decodeFile(path, o);
        }
    }

    private Library() {}

    static File folder(Context ctx) {
        File ext = ctx.getExternalFilesDir(null);
        return new File(ext != null ? ext : ctx.getFilesDir(), "game");
    }

    /** The games that can be played first; the last played before the others, then by name. */
    static List<Game> games(Context ctx) {
        List<Game> out = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        File[] dirs = folder(ctx).listFiles(File::isDirectory);
        if (dirs != null) for (File dir : dirs) {
            Game g = read(ctx, dir);
            if (g != null && seen.add(g.id)) out.add(g);
        }
        out.sort((a, b) -> a.supported() != b.supported() ? (a.supported() ? -1 : 1) : a.lastPlayed != b.lastPlayed ? Long.compare(b.lastPlayed, a.lastPlayed) : a.title.compareToIgnoreCase(b.title));
        return out;
    }

    static Game game(Context ctx, String id) {
        for (Game g : games(ctx)) if (g.id.equals(id)) return g;
        return null;
    }

    private static Game read(Context ctx, File dir) {
        if (!new File(dir, "eboot.bin").isFile()) return null;
        byte[] sfo;
        try {
            sfo = Files.readAllBytes(new File(dir, "sce_sys/param.sfo").toPath());
        } catch (IOException e) {
            return null;
        }
        String id = sfo(sfo, "TITLE_ID"), title = sfo(sfo, "TITLE"), version = sfo(sfo, "APP_VER");
        if (!id.matches("[A-Z]{4}[0-9]{5}")) return null;   // it names folders and preferences
        return new Game(dir, id, title.isEmpty() ? id : title, version.replaceFirst("^0(?=[0-9])", ""), played(ctx).getLong(id, 0));
    }

    /** A text value of a param.sfo, "" when it is not there. */
    static String sfo(byte[] data, String wanted) {
        try {
            ByteBuffer b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
            if (b.getInt(0) != 0x46535000) return "";   // "\0PSF"
            int keys = b.getInt(8), values = b.getInt(12), count = b.getInt(16);
            for (int i = 0; i < count; ++i) {
                int e = 20 + 16 * i;
                int key = keys + (b.getShort(e) & 0xffff), end = key;
                while (data[end] != 0) ++end;
                if (b.getShort(e + 2) != 0x0204 || !new String(data, key, end - key, StandardCharsets.UTF_8).equals(wanted)) continue;
                int at = values + b.getInt(e + 12), length = b.getInt(e + 4);
                while (length > 0 && data[at + length - 1] == 0) --length;
                return new String(data, at, length, StandardCharsets.UTF_8).trim();
            }
        } catch (IndexOutOfBoundsException ignored) {   // damaged file
        }
        return "";
    }

    // ---- playing ----------------------------------------------------------------------------------

    private static SharedPreferences played(Context ctx) {
        return ctx.getSharedPreferences("played", Context.MODE_PRIVATE);
    }

    /** The ID of the game that was started last, or "". */
    static String lastPlayed(Context ctx) {
        String last = "";
        long when = 0;
        for (Map.Entry<String, ?> e : played(ctx).getAll().entrySet()) {
            if (!(e.getValue() instanceof Long) || (Long) e.getValue() <= when) continue;
            when = (Long) e.getValue();
            last = e.getKey();
        }
        return last;
    }

    static void notePlayed(Context ctx, Game game) {
        played(ctx).edit().putLong(game.id, System.currentTimeMillis()).apply();
    }

    /** The folder with the linked image of a game. */
    static File preparedDir(Context ctx, Game game) {
        File ext = ctx.getExternalFilesDir(null);
        return new File(new File(ext != null ? ext : ctx.getFilesDir(), "prepared"), game.id);
    }

    /** Links the eboot and its modules into one image, unless that is done already. */
    static void prepare(Context ctx, Game game) throws IOException {
        File out = preparedDir(ctx, game), image = new File(out, "boot-linked.bin");
        if (image.length() > 0 && image.lastModified() >= new File(game.dir, "eboot.bin").lastModified()) return;
        if (!out.isDirectory() && !out.mkdirs()) throw new IOException("cannot create " + out);
        StringBuilder error = new StringBuilder();
        if (prepare(game.dir.getPath(), out.getPath(), new String[0], error) != 0) {
            //noinspection ResultOfMethodCallIgnored
            image.delete();
            throw new IOException(error.length() > 0 ? error.toString() : "the game could not be prepared");
        }
    }
}
