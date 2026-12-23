// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

/**
 * When the game shows its on-screen buttons. The choice is in the file where the game's quick menu keeps it, next to the
 * places of the buttons (bbport_overlay.cpp, Touch::Load), so that both always show the same. No Android here: android/tests
 * runs it on the computer.
 */
final class TouchButtons {
    /** In the order of the numbers in the file (touch_visibility.h). */
    static final String[] MODES = {"Automatic", "Always", "Never"};

    private TouchButtons() {}

    static File file(File filesDir) {
        return new File(filesDir, "touch_controls.txt");
    }

    /** The place in MODES; Automatic when nothing was chosen yet. */
    static int mode(File file) {
        for (String line : read(file).split("\n")) {
            String[] words = line.trim().split("\\s+");
            if (words.length != 2 || !words[0].equals("mode")) continue;
            try {
                return Math.max(0, Math.min(MODES.length - 1, Integer.parseInt(words[1])));
            } catch (NumberFormatException e) {
                return 0;
            }
        }
        return 0;
    }

    /** Changes the mode and keeps the places of the buttons. */
    static void setMode(File file, int mode) throws IOException {
        StringBuilder text = new StringBuilder("mode " + mode + "\n");
        for (String line : read(file).split("\n")) {
            if (!line.trim().isEmpty() && !line.trim().startsWith("mode")) text.append(line).append('\n');
        }
        File part = new File(file.getPath() + ".part");   // the game may read it at the same time
        Files.write(part.toPath(), text.toString().getBytes(StandardCharsets.UTF_8));
        Files.move(part.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }

    private static String read(File file) {
        try {
            return new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";   // no choice yet
        }
    }
}
