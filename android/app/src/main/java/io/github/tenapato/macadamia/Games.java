// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Context;

import java.io.File;
import java.io.IOException;

/** The unpacked game in the app's folder (GameLocator), and its preparation: the eboot and its modules linked into one image. */
final class Games {
    static {
        System.loadLibrary("sotc_prepare");
    }

    private static native int prepare(String gameDir, String outputDir, String[] systemModules, StringBuilder error);

    private Games() {}

    /** The game's folder, or null. */
    static File find(Context ctx) {
        return GameLocator.find(ctx);
    }

    /** The folder with the linked image of a game. */
    static File preparedDir(Context ctx, File game) {
        File ext = ctx.getExternalFilesDir(null);
        return new File(new File(ext != null ? ext : ctx.getFilesDir(), "prepared"), GameLocator.titleId(game));
    }

    static boolean prepared(Context ctx, File game) {
        File image = new File(preparedDir(ctx, game), "boot-linked.bin");
        return image.length() > 0 && image.lastModified() >= new File(game, "eboot.bin").lastModified();
    }

    static void prepare(Context ctx, File game) throws IOException {
        File out = preparedDir(ctx, game);
        if (!out.isDirectory() && !out.mkdirs()) throw new IOException("cannot create " + out);
        StringBuilder error = new StringBuilder();
        if (prepare(game.getPath(), out.getPath(), new String[0], error) != 0) {
            //noinspection ResultOfMethodCallIgnored
            new File(out, "boot-linked.bin").delete();
            throw new IOException(error.length() > 0 ? error.toString() : "the game could not be prepared");
        }
    }
}
