// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;

/** The choice of the on-screen buttons, in the file that the game reads and writes too. */
final class TouchButtonsTest {
    private static int checks;

    private static void equal(Object expected, Object found) {
        checks++;
        if (!expected.equals(found)) throw new AssertionError("expected " + expected + ", found " + found);
    }

    public static void main(String[] args) throws Exception {
        Path dir = Files.createTempDirectory("touch");
        File file = TouchButtons.file(dir.toFile());
        equal(0, TouchButtons.mode(file));   // no file: automatic

        TouchButtons.setMode(file, 2);
        equal(2, TouchButtons.mode(file));
        equal("mode 2\n", Files.readString(file.toPath()));

        // As the game writes it: the places of the buttons stay.
        Files.writeString(file.toPath(), "mode 1\nlstick 0.13 0.7\noptions 0.58 0.13\n");
        equal(1, TouchButtons.mode(file));
        TouchButtons.setMode(file, 0);
        equal("mode 0\nlstick 0.13 0.7\noptions 0.58 0.13\n", Files.readString(file.toPath()));

        for (String broken : new String[] {"", "mode\n", "mode x\n", "lstick 0.13 0.7\n"}) {
            Files.writeString(file.toPath(), broken);
            equal(0, TouchButtons.mode(file));
        }
        Files.writeString(file.toPath(), "mode 9\n");   // the game reads it as the last one
        equal(2, TouchButtons.mode(file));

        equal(1, dir.toFile().list().length);   // nothing left beside it
        Files.delete(file.toPath());
        Files.delete(dir);
        System.out.println(checks + " checks of the app's Java code, 0 failures");
    }
}
