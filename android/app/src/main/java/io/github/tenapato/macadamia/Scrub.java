// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import java.util.regex.Pattern;

/**
 * Takes personal data out of a log before it goes into a report. When it is not clear where a private piece ends, more is taken out, not less.
 * What the app's own logs hold: the player's name, typed text and pressed keys, the names of controllers and speakers (often "Ana's ..."), and
 * paths, whose folder names the player chose. The rest is for the lines of the driver and of Android.
 */
final class Scrub {
    static final String APP = "io.github.tenapato.macadamia";

    // The end of a path that may have spaces in it: what follows its last slash, up to something that a file name hardly ever has.
    private static final String REST = "(?:[^\\n]*/)?(?:(?!: | -> )[^\\n\"'<>|;,)\\]}])*";
    private static final String INSIDE = "/(?:data/(?:user(?:_de)?/\\d+|data)|(?:storage/emulated/\\d+|sdcard|storage/self/primary|data/media/\\d+)/Android/data)/" + Pattern.quote(APP);

    private static final String[][] RULES = {
            {"\\x1b\\[[0-9;]*[A-Za-z]", ""},   // colours, which would also split what the rules look for

            // What the app writes about the player. main.cpp, runtime_services.c, runtime_pad.c, runtime_audio.c, Settings.gameEnvironment.
            {"(\\bMacadamia\\s*: key )[^\\n]*", "$1<removed>"},
            {"(ImeDialog text: ).*", "$1<removed>"},
            {"(BB_(?:USER_NAME|IME_TEXT)=)[^,}\\n]*", "$1<removed>"},
            {"(gamepad connected: |Controller (?:dis)?connected: |Controle (?:des)?conectado: |audio device(?: chosen| \\d+): )[^\\n]*", "$1<name>"},
            {"(gamepad added: )[^\\n]*?( \\(type -?\\d+\\))", "$1<name>$2"},
            {"(gamepad=)(?!none\\b)[^\\n]*", "$1<name>"},
            {"(audio device )\"[^\\n]*\"", "$1<name>"},

            // Places. The app's own folders stay readable: they say which file it was.
            {"/data/app/[^\\s\"']*?" + Pattern.quote(APP) + "[^/\\s\"']*", "<app>"},
            {INSIDE + "(?![\\w.])", "<data>"},
            {"(?:content|file)://[^\\n\"'<>|;,)\\]}]*", "<file>"},
            {"(?<![\\w>])/(?:storage|sdcard|mnt|data/media)/" + REST, "<folder>"},
            {"/(?:Users|home)/[^/\\s:\"']+", "<home>"},

            // Addresses and numbers that belong to one person, device or network.
            {"(?<![A-Za-z0-9._%+-])[A-Za-z0-9._%+-]++@[A-Za-z0-9-]+(?:\\.[A-Za-z0-9-]+)*\\.[A-Za-z]{2,}\\b", "<email>"},
            {"(?i)(?<![\\w:-])[0-9a-f]{2}([:-])(?:[0-9a-f]{2}\\1){4}[0-9a-f]{2}(?![\\w:-])", "<address>"},
            {"(?i)(?<![\\w:.])(?:[0-9a-f]{1,4}:){4,7}[0-9a-f]{1,4}(?:%\\w+)?(?![\\w:])", "<address>"},
            {"(?i)(?<![\\w:])(?=[0-9a-f:]*\\d)(?:[0-9a-f]{1,4}:){1,6}(?::[0-9a-f]{1,4}){1,6}(?:%\\w+)?(?![\\w:])", "<address>"},
            {"(?i)(?<![\\w.])(?<!version )(?<!version: )(?<!conformance )(?<!driver )(?:(?:25[0-5]|2[0-4]\\d|1?\\d?\\d)\\.){3}(?:25[0-5]|2[0-4]\\d|1?\\d?\\d)(?![\\w]|\\.\\d)", "<address>"},
            {"(?i)\\b((?:serial(?: ?(?:no|number))?|imei|meid|android_?id|ssaid|advertising_?id|b?ssid|account(?:_?(?:id|name))?|user_?name)\"?\\s*[:=]\\s*)(?!\"?[A-Z]{4}\\d{5}\\b)(?:\"[^\"\\n]*\"|[^\\s,;}\\])]+)", "$1<removed>"},
            {"(?i)(?<![\\w-])[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}(?![\\w-])", "<id>"},
    };
    private static final Pattern[] PATTERNS = new Pattern[RULES.length];

    static {
        for (int i = 0; i < RULES.length; ++i) PATTERNS[i] = Pattern.compile(RULES[i][0]);
    }

    private Scrub() {}

    /** The text without personal data. names: what this player and this device are called; null and names too short to look for are skipped. */
    static String clean(String text, String... names) {
        text = PATTERNS[0].matcher(text).replaceAll(RULES[0][1]);
        for (String name : names) {
            if (name == null || name.trim().length() < 2) continue;
            text = Pattern.compile("(?<![\\p{L}\\p{N}])" + Pattern.quote(name.trim()) + "(?![\\p{L}\\p{N}])", Pattern.CASE_INSENSITIVE | Pattern.UNICODE_CASE)
                    .matcher(text).replaceAll("<name>");
        }
        for (int i = 1; i < RULES.length; ++i) text = PATTERNS[i].matcher(text).replaceAll(RULES[i][1]);
        return text;
    }
}
