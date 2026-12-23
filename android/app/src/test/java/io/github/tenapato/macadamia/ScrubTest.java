// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;

/** Lines as the app, the driver and Android write them, with made-up people in them. */
public class ScrubTest {
    private static final String DATA = "/storage/emulated/0/Android/data/io.github.tenapato.macadamia/files";

    private static void becomes(String expected, String line) {
        assertEquals(expected, Scrub.clean(line, "Ana María", "Ana's Thor"));
    }

    private static void stays(String line) {
        becomes(line, line);
    }

    @Test
    public void whatTheAppWritesAboutThePlayer() {
        becomes("Runtime: ImeDialog text: <removed>\nnext", "Runtime: ImeDialog text: my secret, really\nnext");
        becomes("12-23 09:14:05.120  4321  4400 I Macadamia: key <removed>", "12-23 09:14:05.120  4321  4400 I Macadamia: key P");
        becomes("Runtime: gamepad connected: <name>", "Runtime: gamepad connected: Bob's DualSense (rumble)");
        becomes("Runtime: pad reads=812, gamepad=<name>", "Runtime: pad reads=812, gamepad=Bob's DualSense");
        stays("Runtime: pad reads=812, gamepad=none");
        becomes("I Macadamia: gamepad added: <name> (type 6)", "I Macadamia: gamepad added: Bob (home) pad (type 6)");
        becomes("Runtime: audio device 2: <name>", "Runtime: audio device 2: Bob's Buds");
        becomes("Runtime: audio device <name> not found; the Windows default plays the sound", "Runtime: audio device \"Bob's Buds\" not found; the Windows default plays the sound");
        becomes("game environment: {SOTC_MODES=grassbuf, BB_USER_NAME=<removed>, SOTC_PERF_BAR=1}", "game environment: {SOTC_MODES=grassbuf, BB_USER_NAME=Zoë, SOTC_PERF_BAR=1}");
        becomes("Runtime: MsgDialog USER_MSG OK \"Welcome back, <name>!\" -> OK", "Runtime: MsgDialog USER_MSG OK \"Welcome back, ANA MARÍA!\" -> OK");
        becomes("host <name> joined", "host Ana's Thor joined");
        stays("Banana Maríachi");   // only whole names
    }

    @Test
    public void controllerEventsHideNamesInBothRuntimeLanguages() {
        for (String action : new String[] {"Controller connected", "Controller disconnected", "Controle conectado", "Controle desconectado"}) {
            String prefix = "[00:00:02.479] [INPUT   ] " + action + ": ";
            becomes(prefix + "<name>\nnext", prefix + "Bob's Controller (rumble)\nnext");
        }
    }

    @Test
    public void places() {
        becomes("Runtime: cannot open save file /savedata0/x (<data>/files/user/savedata/x): errno 2", "Runtime: cannot open save file /savedata0/x (" + DATA + "/user/savedata/x): errno 2");
        becomes("native args: [--files-dir, <data>/files]", "native args: [--files-dir, /data/user/0/io.github.tenapato.macadamia/files]");
        becomes("[--native-lib-dir, <app>/lib/arm64]", "[--native-lib-dir, /data/app/~~kT3x9Q==/io.github.tenapato.macadamia-7Hq_w==/lib/arm64]");
        becomes("Runtime: game update overlaid from <folder>", "Runtime: game update overlaid from /storage/4A21-0000/Ana & Bob/PlayStation 4/CUSA08809-patch");
        becomes("SOTC_GAME_DIR=<folder>, SOTC_MODES=x", "SOTC_GAME_DIR=/storage/emulated/0/Ana, private/Games/CUSA08809, SOTC_MODES=x");
        becomes("Mods: open /app0/a -> <folder>", "Mods: open /app0/a -> /sdcard/Bob's mods/a");
        becomes("cannot open <folder>: Permission denied", "cannot open /mnt/media_rw/4A21-0000/x.pkg: Permission denied");
        becomes("reading <file>", "reading content://com.android.externalstorage.documents/document/primary%3ABob%2Fgame.pkg");
        becomes("GPU [Render] <critical> <home>/macadamia/vk_instance.cpp:289 f: Device fault", "GPU [Render] <critical> /Users/bob/macadamia/vk_instance.cpp:289 f: Device fault");
        // another app whose name starts the same is not this app's folder
        becomes("<folder>", "/storage/emulated/0/Android/data/io.github.tenapato.macadamia.other/files/x");
        stays("Runtime: open(/app0/data/sound/a.at9) -> not found");
        stays("#00 pc 000000000004f1c8  /apex/com.android.runtime/lib64/bionic/libc.so (abort+164)");
    }

    @Test
    public void addressesAndNumbers() {
        becomes("mail <email> now", "mail ana.maria+ps4@example.co.uk now");
        becomes("bt <address> bonded", "bt 3C:5A:B4:01:9f:Ee bonded");
        becomes("connect <address>:9000 failed", "connect 192.168.1.23:9000 failed");
        becomes("connect <address> failed", "connect fe80::3e5a:b4ff:fe01:9fee%wlan0 failed");
        becomes("connect <address> failed", "connect 2001:db8:0:1:3e5a:b4ff:fe01:9fee failed");
        becomes("serial=<removed>, ok", "serial=R58M12ABCDE, ok");
        becomes("\"android_id\":<removed>}", "\"android_id\":\"9774d56d682e549c\"}");
        becomes("ssid: <removed>", "ssid: \"Casa de Ana\"");
        becomes("session <id>", "session 123e4567-e89b-12d3-a456-426614174000");
    }

    /** What a report is for must survive. */
    @Test
    public void theRestStays() {
        stays("STOP: GPU library assertion failed (see GPU log above)");
        stays("[00:01:02.345] [MENU    ] Quick menu opened");
        stays("SOTC SCREEN FPS 12s: lowest 14, now 16");
        stays("driver: turnip Mesa driver | Mesa 26.0.0-devel (git-0123abcdef) (id 18, conformance 1.4.0.0)");
        stays("GPU driver version 25.3.0.1, api: 1.3.296");
        stays("12-23 09:14:05.120  4321  4400 F DEBUG   : signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x0000000000000010");
        stays("    x0  0000007b2c4d5e6f  x1  0000000000000000  x2  00000000deadbeef  x3  0000000000000001");
        stays("      #01 pc 00000000012ab4c8  libmain.so (Vulkan::Presenter::Present(Vulkan::Frame*)+812) (BuildId: 5f0c1d2e3a4b5c6d7e8f90123456789abcdef012)");
        stays("serial: CUSA08809");
        stays("t=120s game rss 4.10 GB swap 0.60 GB gpu 3.20 GB | device free 0.70 GB swap free 9.40 GB");
        becomes("red text", "\u001b[1;31mred\u001b[0m text");
    }

    /** Lists of extensions and shader dumps are long: no rule may start over at every letter. */
    @Test(timeout = 5000)
    public void longLinesAreNoProblem() {
        for (String word : new String[] {"abc_def.gh-", "0a1b2c3d", "ab:", "/x", "1.", "key=", "<"}) stays("x " + word.repeat(20000) + " y");
    }

    @Test
    public void withoutNames() {
        assertEquals("a b", Scrub.clean("a b", null, "", " ", "b"));   // one letter is not a name to look for
        assertFalse(Scrub.clean("x (a+b) $1 y", "(a+b) $1").contains("a+b"));
    }
}
