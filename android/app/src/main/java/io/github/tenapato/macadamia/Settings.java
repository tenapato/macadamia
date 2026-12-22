// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.tenapato.macadamia;

import android.content.Context;
import android.content.SharedPreferences;

import java.io.File;
import java.util.LinkedHashMap;
import java.util.Map;

import org.json.JSONObject;

/**
 * The launcher's settings and the game environment they turn into. Same keys, defaults and
 * mapping as SotC-PC's launcher (sotc_launcher_win.py: PLAY_MODE_VALUES, game_environment), minus
 * what Android has no use for (DLSS, FSR 3/4 frame generation, HDR, mouse, monitors), plus the
 * Android choices (GPU driver, Turnip debug flags, FEX memory ordering).
 */
final class Settings {
    static final String PREFS = "sotc_launcher";

    // Choice lists: {value, label}.
    // sotc-android: only the plain PS4 mode on Android (the user's decision): no PS4 Pro modes.
    static final String[][] PLAY_MODES = {
            {"normal", "Normal (PS4 puro)"}, {"custom", "Personalizado"}};
    static final String[][] FPS_MODES = {
            {"30", "30 FPS (como no PS4)"}, {"60", "60 FPS (modo 60 do jogo)"}, {"unlimited", "Ilimitado (acima de 60)"}};
    static final String[][] TEXTURES = {
            {"off", "Desligada"}, {"high", "Alta (estável)"}, {"max", "Máxima (nítida, experimental no modo Pro)"}};
    static final String[][] UPSCALERS = {{"fsr1", "FSR 1 (nítido)"}, {"bilinear", "Bilinear (simples)"}};
    static final String[][] SHARPNESS = {
            {"0", "Alta"}, {"250", "Média (padrão)"}, {"600", "Baixa"}, {"off", "Desligada"}};
    // Internal render size (SOTC_RENDER; FSR 1 scales it to the output). ShadowOfTheColossus-
    // Android-Aot ships 720p/540p/360p; on the Odin 3 the field near the Sanctuary runs at 13 FPS
    // in 1080p, 18-19 in 720p and 20-22 in 540p (with its other settings).
    static final String[][] RENDER_SIZES = {
            {"1920x1080", "1080p (como no PS4)"}, {"1280x720", "720p (recomendado)"}, {"960x540", "540p (mais rápido)"}};
    static final String[][] OUTPUTS = {
            {"1280x720", "1280 × 720 (720p)"}, {"1920x1080", "1920 × 1080 (1080p, tela do Odin 3)"}};
    // The memory the emulator may use: the textures and the copies of the game's buffers (the
    // guest's own memory is the game's, it is not in this budget). The automatic level follows the
    // RAM of the device: the game, the Android and the emulator share it.
    // What each level does: it collects the image cache earlier (the textures) and evicts the
    // arena blocks that the game stopped using (the copies of the game's buffers). The eviction
    // only shows in long sessions: in a live scene every block is in use.
    static final String[][] VRAM_USE = {
            {"auto", "Automático (pela RAM do aparelho)"}, {"low", "Econômico (4-6 GB)"},
            {"medium", "Médio (6-9 GB)"}, {"normal", "Padrão (9-12 GB)"}, {"high", "Alto (12 GB+)"}};
    static final String[][] VRAM_PROFILES = {
            {"light", "Leve (recomendado no Android)"}, {"full", "Completo"}};
    static final String[][] PRESENT_MODES = {
            {"Fifo", "FIFO (VSync, padrão)"}, {"Mailbox", "Mailbox (baixa latência)"}, {"Immediate", "Immediate (pode cortar)"}};
    static final String[][] LANGUAGES = {
            {"", "Automático (o do jogo)"}, {"7", "Português"},
            {"1", "Inglês"}, {"3", "Espanhol"}, {"2", "Francês"}, {"4", "Alemão"}, {"5", "Italiano"}, {"0", "Japonês"}};
    static final String[][] AUDIO_CHANNELS = {{"2", "Estéreo (2)"}, {"6", "5.1 (6)"}, {"8", "7.1 (8)"}};
    static final String[][] READBACKS = {{"", "Precisas (padrão; o jogo precisa)"}, {"1", "Relaxadas (pode travar)"}};
    // Engine effects verified on SotC-PC (key, label, cvars when turned off).
    static final String[][] EFFECTS = {
            {"fx_vignette", "Vinheta (cantos escurecidos)", "r_vignetteOverrideEnable=1 r_vignetteEnable=0"},
            {"fx_fog", "Névoa atmosférica", "fog_enable=0"},
            {"fx_ssao", "Oclusão ambiente (SSAO)", "AO_Mode=0"},
            {"fx_motionblur", "Motion blur", "r_motionBlurEnable=0"}};
    // Effects turned off by patching the game (Bachata S4+ patches, SOTC_BACHATA_PERF) or by the
    // renderer (TAA, SOTC_TAA_OFF): {key, label, patch name or "" }. Off by default on Android,
    // as ShadowOfTheColossus-Android-Aot runs (bloom and blur: 16 -> 18.6 FPS in 720p).
    static final String[][] PERF_EFFECTS = {
            {"fx_bloom", "Bloom (brilho em volta da luz)", "bloom"},
            {"fx_blur", "Desfoque de profundidade", "blur"},
            {"fx_shadows", "Sombras do sol", "shadows"},   // macadamia: 16 -> 18-19 FPS there
            {"fx_taa", "Antisserrilhado temporal (TAA)", ""}};

    // Grass options of the in-game menu (values as on SotC-PC; "1"/"2" = as on PS4).
    static final String[] GRASS_KEYS = {"grass_shadows", "grass_distance", "grass_height", "weed_distance",
            "weed_height", "grass_fade", "grass_detail"};

    private static final Map<String, Object> DEFAULTS = new LinkedHashMap<>();
    static {
        DEFAULTS.put("game_dir", "");
        DEFAULTS.put("prepared_dir", "");
        // Folder with the user's own firmware modules (libSceUlt.sprx, libSceNgs2.sprx) for audio.
        DEFAULTS.put("sys_modules_dir", "");
        DEFAULTS.put("driver", DriverInstaller.DEFAULT);
        DEFAULTS.put("play_mode", "normal");
        for (String k : GRASS_KEYS) DEFAULTS.put(k, k.equals("grass_shadows") ? "2" : "1");
        DEFAULTS.put("fps_mode", "30");
        DEFAULTS.put("fps_dynamic", true);
        DEFAULTS.put("neo", false);
        DEFAULTS.put("textures", "high");
        DEFAULTS.put("af16", false);
        DEFAULTS.put("upscaler", "fsr1");
        DEFAULTS.put("sharpness", "250");
        DEFAULTS.put("output_res", "1920x1080");
        DEFAULTS.put("vram_use", "auto");
        DEFAULTS.put("vram_profile", "light");
        DEFAULTS.put("present_mode", "Fifo");
        DEFAULTS.put("show_fps", true);
        DEFAULTS.put("ui_language", "");
        DEFAULTS.put("skip_version", "");     // the release the player said "not now" to  // launcher language: "" = the device's, "pt", "en"
        DEFAULTS.put("shadow_reuse", false);  // the far shadows reused (the in-game menu's choice)
        DEFAULTS.put("skip_logos", false);
        DEFAULTS.put("skip_film", false);
        for (String[] e : EFFECTS) DEFAULTS.put(e[0], true);
        for (String[] e : PERF_EFFECTS) DEFAULTS.put(e[0], false);
        DEFAULTS.put("fx_shadows", true);
        DEFAULTS.put("render_res", "960x540");   // macadamia: 16 FPS in front of the Shrine on the Thor, 14 with 1280x720
        DEFAULTS.put("perf_culling", true);
        DEFAULTS.put("perf_record_thread", true);
        DEFAULTS.put("perf_dma", true);
        DEFAULTS.put("rb_hot", false); // Android: off, as ShadowOfTheColossus-Android-Aot runs
        DEFAULTS.put("volume", "100");
        DEFAULTS.put("audio_channels", "2");
        DEFAULTS.put("rumble", true);
        DEFAULTS.put("language", "");
        DEFAULTS.put("player_name", "");
        DEFAULTS.put("readbacks", "");
        DEFAULTS.put("engine_cvars", "");
        DEFAULTS.put("extra_env", "");
        DEFAULTS.put("debug_menu", false);
        // Android
        DEFAULTS.put("tu_debug", "");
        DEFAULTS.put("fex_tso", true);
        DEFAULTS.put("selftest", false);
    }

    private final SharedPreferences prefs;
    private final Context app;

    Settings(Context ctx) {
        app = ctx.getApplicationContext();
        prefs = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        // sotc-android: PS4 language ids: 7 Portuguese, 15 Norwegian, 17 Brazilian Portuguese.
        // "Português (Brasil)" used to send 15 (the game came up in Norwegian) and the game has
        // no Brazilian Portuguese (17 falls back to English): both go to its Portuguese, 7.
        // sotc-android: the PS4 Pro modes left the list: a saved "pro"/"extreme" becomes custom.
        String saved = str("play_mode");
        if (saved.equals("pro") || saved.equals("extreme")) {
            prefs.edit().putString("play_mode", "custom").putBoolean("neo", false).apply();
        }
        String lang = str("language");
        if (lang.equals("15") || lang.equals("17")) prefs.edit().putString("language", "7").apply();
        L.set(str("ui_language"));
    }

    // sotc: a value of the wrong type (a file edited by hand: "true" as a string, a boolean where a
    // string goes) made getString/getBoolean throw. Read it as text, keep what can be kept and
    // rewrite it with the right type; only that key changes (game_dir and the others stay).
    String str(String key) {
        Object d = DEFAULTS.get(key);
        String def = d instanceof String ? (String) d : "";
        try {
            return prefs.getString(key, def);
        } catch (ClassCastException e) {
            Object v = prefs.getAll().get(key);
            String fixed = v != null ? String.valueOf(v) : def;
            android.util.Log.w(GameActivity.TAG, "setting " + key + " had the wrong type, rewritten: " + fixed);
            prefs.edit().remove(key).putString(key, fixed).apply();
            return fixed;
        }
    }

    boolean bool(String key) {
        Object d = DEFAULTS.get(key);
        boolean def = d instanceof Boolean && (Boolean) d;
        try {
            return prefs.getBoolean(key, def);
        } catch (ClassCastException e) {
            Object v = prefs.getAll().get(key);
            String t = v != null ? String.valueOf(v).trim() : "";
            boolean fixed = t.equalsIgnoreCase("true") || t.equals("1") || (!t.equalsIgnoreCase("false") && !t.equals("0") && def);
            android.util.Log.w(GameActivity.TAG, "setting " + key + " had the wrong type, rewritten: " + fixed);
            prefs.edit().remove(key).putBoolean(key, fixed).apply();
            return fixed;
        }
    }

    // sotc: every change also goes to launcher_settings.json at once. The launcher reads that file
    // back on resume and before the game starts (for the in-game menu's changes); when only the game
    // start wrote it, a change made in the launcher was undone by the old file.
    void put(String key, String value) {
        prefs.edit().putString(key, value).apply();
        if (PLAY_MODE_KEYS.contains(key)) prefs.edit().putString("play_mode", "custom").apply();
        exportMenuSettings(app);
    }

    void put(String key, boolean value) {
        prefs.edit().putBoolean(key, value).apply();
        if (PLAY_MODE_KEYS.contains(key)) prefs.edit().putString("play_mode", "custom").apply();
        exportMenuSettings(app);
    }

    // Settings a play mode sets (changing one by hand makes the mode Custom, as on SotC-PC).
    private static final java.util.Set<String> PLAY_MODE_KEYS = new java.util.HashSet<>(java.util.Arrays.asList(
            "neo", "fps_mode", "textures", "af16", "upscaler", "sharpness", "vram_use"));

    /** Applies a play mode's values (SotC-PC PLAY_MODE_VALUES; Extreme without DLSS on Android). */
    void applyPlayMode(String mode) {
        SharedPreferences.Editor e = prefs.edit().putString("play_mode", mode);
        switch (mode) {
            case "normal":
                e.putBoolean("neo", false).putString("fps_mode", "30").putString("textures", "high")
                        .putBoolean("af16", false).putString("upscaler", "fsr1").putString("sharpness", "250")
                        .putString("vram_use", "normal");
                break;
            case "pro":
                e.putBoolean("neo", true).putString("fps_mode", "30").putString("textures", "high")
                        .putBoolean("af16", true).putString("vram_use", "high");
                break;
            case "extreme":
                e.putBoolean("neo", true).putString("fps_mode", "60").putString("textures", "max")
                        .putBoolean("af16", true).putString("vram_use", "high");
                break;
            default:
                break;
        }
        e.apply();
        exportMenuSettings(app);
    }

    /** Copies an APK asset to the app's files (once per size change); its path, or null. */
    static String copyAsset(Context ctx, String name) {
        File out = new File(ctx.getFilesDir(), name);
        try (java.io.InputStream in = ctx.getAssets().open(name)) {
            byte[] data = new byte[in.available()];
            int n = 0;
            while (n < data.length) {
                int r = in.read(data, n, data.length - n);
                if (r < 0) break;
                n += r;
            }
            if (!out.isFile() || out.length() != n) {
                //noinspection ResultOfMethodCallIgnored
                out.getParentFile().mkdirs();
                try (java.io.FileOutputStream o = new java.io.FileOutputStream(out)) {
                    o.write(data, 0, n);
                }
            }
            return out.getAbsolutePath();
        } catch (Exception e) {
            android.util.Log.w(GameActivity.TAG, "cannot copy asset " + name, e);
            return null;
        }
    }

    static String label(String[][] list, String value) {
        for (String[] item : list) if (item[0].equals(value)) return L.tr(item[1]);
        return value;
    }

    File preparedDir(Context ctx) {
        String p = str("prepared_dir");
        if (!p.isEmpty()) return new File(p);
        File ext = ctx.getExternalFilesDir(null);
        return new File(ext != null ? ext : ctx.getFilesDir(), "game");
    }

    /** The environment of the game process (SotC-PC game_environment, Android subset). */
    Map<String, String> gameEnvironment(Context ctx) {
        Map<String, String> env = new LinkedHashMap<>();
        env.put("SOTC_GAME_DIR", str("game_dir"));
        File prepared = preparedDir(ctx);
        env.put("SOTC_PREPARED_DIR", prepared.getAbsolutePath());
        env.put("SOTC_PORT_VERSION", versionName(ctx));

        String fps = str("fps_mode");
        StringBuilder modes = new StringBuilder();
        if (bool("af16")) modes.append("af16,");
        if (!fps.equals("30")) modes.append("fps60game,");
        modes.append("grassbuf");
        env.put("SOTC_MODES", modes.toString());
        env.put("SOTC_FPS_CAP", fps.equals("30") ? "30" : "off");
        env.put("SOTC_FPS_LIMIT", fps.equals("60") ? "60" : "0");
        if (fps.equals("60") && bool("fps_dynamic")) env.put("SOTC_FPS_DYNAMIC", dynamicFpsStep(displayHz(ctx)));
        env.put("BB_VBLANK_HZ", "120");
        env.put("BB_FULLSCREEN", "1");
        env.put("BB_PRESENT_MODE", str("present_mode"));
        if (!str("language").isEmpty()) env.put("BB_LANGUAGE", str("language"));
        if (!str("player_name").trim().isEmpty()) env.put("BB_USER_NAME", str("player_name").trim());
        // Android: a one-line bar at the top (FPS, CPU, GPU, RAM, VRAM, battery, time).
        if (bool("show_fps")) env.put("SOTC_PERF_BAR", "1");
        if (!str("readbacks").isEmpty()) env.put("BB_READBACKS", str("readbacks"));

        StringBuilder cvars = new StringBuilder();
        for (String[] e : EFFECTS) if (!bool(e[0])) cvars.append(e[2]).append(' ');
        if (bool("perf_culling")) cvars.append("doIndexBufferCulling=0 doSunShadowIndexBufferCulling=0 ");
        if (bool("skip_logos")) cvars.append("skipSplash=1 ");
        if (bool("skip_film")) cvars.append("nointro ");
        // Grass: shadow cascades and fade are engine cvars read at start (as on SotC-PC).
        String grassShadows = str("grass_shadows");
        if (grassShadows.equals("3") || grassShadows.equals("4")) {
            for (String m : new String[]{"", "_BasePS4", "_Perf", "_Cinematic"})
                cvars.append("r_virtualGeometryNumShadowCascades").append(m).append('=').append(grassShadows).append(' ');
        }
        String fade = str("grass_fade");
        if (java.util.Arrays.asList("0.5", "0.75", "2", "3").contains(fade))
            cvars.append("r_virtualGeometryFadeMultiplier=").append(fade).append(' ');
        cvars.append(str("engine_cvars"));
        env.put("SOTC_CVARS", cvars.toString().trim());
        env.put("SOTC_GRASS", str("grass_distance") + " " + str("grass_height") + " " + str("weed_distance")
                + " " + str("weed_height") + " " + str("grass_detail"));
        env.put("SOTC_RECORD_THREAD", bool("perf_record_thread") ? "1" : "0");
        if (!bool("perf_dma")) env.put("BB_DIRECT_MEMORY_ACCESS", "0");

        boolean light = str("vram_profile").equals("light");
        String vram = str("vram_use");
        String automatic = autoMemoryLevel(ctx);
        if (vram.equals("auto")) {
            vram = automatic;
        } else if (ramGb(ctx) > 0 && ramGb(ctx) < 9 && levelRank(vram) > levelRank(automatic)) {
            // A device with less than 9 GB does not hold the bigger budgets: the system kills the
            // game (and the emulator with it) before the game complains.
            vram = automatic;
        }
        // A small device cannot hold the textures of a big one: the light profile (the lower LOD
        // and no staging kept in VRAM) goes with the economical level.
        if (vram.equals("low")) light = true;
        switch (vram) {
            case "low":
                env.put("SOTC_VRAM_GC_PERCENT", "35");
                env.put("SOTC_ARENA_EVICT_MB", "512");
                env.put("SOTC_ARENA_EVICT_IDLE_S", "15");
                env.put("SOTC_ARENA_EVICT_STEP_MB", "32");
                break;
            case "medium":
                env.put("SOTC_VRAM_GC_PERCENT", "45");
                env.put("SOTC_ARENA_EVICT_MB", "1024");
                env.put("SOTC_ARENA_EVICT_IDLE_S", "20");
                env.put("SOTC_ARENA_EVICT_STEP_MB", "64");
                break;
            case "high":
                env.put("SOTC_VRAM_GC_PERCENT", "75");
                env.put("SOTC_ARENA_EVICT_MB", "4096");
                env.put("SOTC_ARENA_EVICT_IDLE_S", "30");
                env.put("SOTC_ARENA_EVICT_STEP_MB", "64");
                break;
            default:
                // sotc-android: the economical numbers (01/12, attract demo 15 min each on the Odin 3,
                // 12 GB): 60%/1536 MB left 0.45-0.6 GB free and the low memory killer closed the game
                // 1 run in 3; 45%/1024 MB closed it at 13.5 min; 35%/512 MB kept 0.6-0.9 GB free,
                // no closing, 29-30 FPS, textures as sharp.
                env.put("SOTC_VRAM_GC_PERCENT", "35");
                env.put("SOTC_ARENA_EVICT_MB", "512");
                env.put("SOTC_ARENA_EVICT_IDLE_S", "15");
                env.put("SOTC_ARENA_EVICT_STEP_MB", "32");
                break;
        }
        if (light) env.put("SOTC_STAGING_KEEP_VRAM_MB", "0");
        env.put("SOTC_VOLUME", str("volume"));
        env.put("SOTC_AUDIO_CHANNELS", str("audio_channels"));
        env.put("SOTC_SHADOW_REUSE", bool("shadow_reuse") ? "1" : "0");
        env.put("SOTC_OUTPUT_RES", str("output_res"));
        env.put("SOTC_NEO", "0");  // sotc-android: no PS4 Pro mode on Android
        env.put("SOTC_FRAMEGEN", "off");

        String textures = str("textures");
        if (!textures.equals("off")) {
            env.put("SOTC_LOD_LINGER", "1");
            env.put("SOTC_LOD_FEEDBACK", "1");
            env.put("SOTC_LOD_LEVEL", light ? (textures.equals("max") ? "1" : "2") : (textures.equals("max") ? "0" : "1"));
        }
        env.put("SOTC_POOL_FREEZE", "1");
        env.put("SOTC_RELEASE_DEFER", "1");
        env.put("SOTC_IMAGE_DEDICATED", "1");
        env.put("SOTC_UI_LANG", L.code());
        // Chinese and Korean in the in-game menu: a TrueType font with the menu's characters (the
        // system's Noto CJK is a CFF2 font the menu's font loader cannot read).
        if (L.code().equals("zh") || L.code().equals("ko")) {
            String font = copyAsset(ctx, "fonts/sotc_menu_" + L.code() + ".ttf");
            if (font != null) env.put("SOTC_CJK_FONT", font);
        }
        env.put("BB_FSR1", str("upscaler").equals("fsr1") ? "1" : "0");
        if (str("sharpness").equals("off")) {
            env.put("BB_RCAS", "0");
        } else {
            env.put("BB_RCAS", "1");
            env.put("BB_RCAS_ATTENUATION", str("sharpness"));
        }
        env.put("SOTC_MOUSE", "0");
        env.put("SOTC_RB_HOT", bool("rb_hot") ? "1" : "0");
        // Enable the in-game quick drawer (left sidebar, Eden-style) and the FPS performance bar by default.
        env.put("SOTC_DRAWER", "1");
        env.put("SOTC_PERF_BAR", "1");
        if (bool("debug_menu")) env.put("SOTC_DEBUG_MENU", "1");
        if (!bool("rumble")) env.put("SOTC_RUMBLE", "0");

        // The file the in-game menu (the quick drawer) writes its choices to, so they become the
        // launcher's choices too (the launcher reads it back when the game closes).
        env.put("SOTC_LAUNCHER_SETTINGS", menuSettingsFile(ctx).getAbsolutePath());

        // Android
        // GPU waits on the Adreno: the GPU writes a marker the CPU polls (no kernel wake-up per
        // readback), and recorded commands go to the GPU every 250 us so it runs the frame while
        // the game records it (the periodic submit is on only for NVIDIA/AMD otherwise).
        // Field near the Sanctuary: 10 -> 13 FPS. extra_env overrides both.
        env.put("SOTC_WAIT_MARKER", "1");
        env.put("SOTC_FLUSH_US", "250");
        // sotc-android: no spin on contended game mutexes: same FPS at the 30 cap, ~14% less CPU
        // (5.60 -> 4.82 cores at the Shrine, 01/12), so less heat; 6/6 loads reached gameplay.
        env.put("SOTC_MUTEX_SPIN_US", "0");
        // Frees the frames of finished nested command buffer tasks (PR #219, ~60 MB a minute leaked
        // otherwise): off on the PC since 0.60.6, blamed for garbage that SOTC_RB_HOT caused (T31).
        // Without it the low memory killer closed the game twice in 15 min of the attract demo.
        env.put("SOTC_CP_FREE_TASKS", "1");
        // The rest of ShadowOfTheColossus-Android-Aot's run-sotc-bionic.sh that our renderer has:
        // readback streaming, no texture upload budget (no zero-filled placeholders), shaders
        // translated on the command processor. With 720p: 13 -> 16 FPS.
        env.put("SOTC_RB_STREAM", "1");
        env.put("SOTC_RB_STREAM_MAX_KB", "1024");
        env.put("SOTC_UPLOAD_BUDGET_MB", "0");
        env.put("SOTC_ASYNC_TRANSLATE", "0");
        env.put("SOTC_ASYNC_PRELOAD", "0");
        if (!str("render_res").equals("1920x1080")) env.put("SOTC_RENDER", str("render_res"));
        StringBuilder bachata = new StringBuilder();
        for (String[] e : PERF_EFFECTS) {
            if (bool(e[0])) continue;
            if (e[2].isEmpty()) env.put("SOTC_TAA_OFF", "1");
            else bachata.append(bachata.length() > 0 ? "," : "").append(e[2]);
        }
        if (bachata.length() > 0) env.put("SOTC_BACHATA_PERF", bachata.toString());
        // nomultipos: the Turnip geometry workaround of the verified Adreno path (same port).
        String tu = str("tu_debug").trim();
        env.put("TU_DEBUG", tu.isEmpty() ? "nomultipos" : tu.contains("nomultipos") ? tu : tu + ",nomultipos");
        env.put("SOTC_FEX_TSO", bool("fex_tso") ? "1" : "0");
        if (bool("selftest")) env.put("SOTC_SELFTEST", "1");

        // The game's own memory imported for the GPU in place (Turnip + KGSL user-address import):
        // the buffer cache's arenas are backed by it instead of mirroring ~3 GB of video memory
        // and RAM (the FPS drop past 5 minutes and the kernel killing the process). Only on a
        // driver with VK_EXT_external_memory_host (the bundled patched Turnip); elsewhere the
        // import simply stays off. extra_env overrides this.
        env.put("SOTC_PC_MEMORY", "1");

        for (String item : str("extra_env").split("\\s+")) {
            item = item.trim();
            while (item.startsWith("=")) item = item.substring(1);
            int eq = item.indexOf('=');
            if (eq > 0) env.put(item.substring(0, eq), item.substring(eq + 1));
        }
        return env;
    }

    /**
     * The file the in-game menu writes its choices to (SOTC_LAUNCHER_SETTINGS): the launcher writes
     * it before the game starts and the menu changes it while the game runs.
     */
    static File menuSettingsFile(Context ctx) {
        return new File(ctx.getFilesDir(), "launcher_settings.json");
    }

    /** The choices the launcher gives to the game, as the JSON the in-game menu reads and writes. */
    private String menuSettingsJson() {
        StringBuilder json = new StringBuilder("{\n");
        json.append("  \"play_mode\": \"").append(str("play_mode")).append("\",\n");
        json.append("  \"fps_mode\": \"").append(str("fps_mode")).append("\",\n");
        json.append("  \"textures\": \"").append(str("textures")).append("\",\n");
        json.append("  \"upscaler\": \"").append(str("upscaler")).append("\",\n");
        json.append("  \"sharpness\": \"").append(str("sharpness")).append("\",\n");
        for (String k : GRASS_KEYS) json.append("  \"").append(k).append("\": \"").append(str(k)).append("\",\n");
        json.append("  \"show_fps\": ").append(bool("show_fps")).append(",\n");
        json.append("  \"shadow_reuse\": ").append(bool("shadow_reuse")).append("\n");
        json.append("}\n");
        return json.toString();
    }

    /** Writes the launcher's choices to the file the game reads (the in-game menu changes it). */
    void exportMenuSettings(Context ctx) {
        try {
            File file = menuSettingsFile(ctx);
            //noinspection ResultOfMethodCallIgnored
            file.getParentFile().mkdirs();
            try (java.io.FileWriter out = new java.io.FileWriter(file)) {
                out.write(menuSettingsJson());
            }
        } catch (Exception e) {
            android.util.Log.w(GameActivity.TAG, "cannot write the menu settings file", e);
        }
    }

    /** Takes the choices the in-game menu made (the file it writes) back into the launcher. */
    void importMenuSettings(Context ctx) {
        File file = menuSettingsFile(ctx);
        if (!file.isFile()) return;
        String text;
        try {
            byte[] data = new byte[(int) file.length()];
            try (java.io.FileInputStream in = new java.io.FileInputStream(file)) {
                int read = 0;
                while (read < data.length) {
                    int n = in.read(data, read, data.length - read);
                    if (n <= 0) break;
                    read += n;
                }
            }
            text = new String(data, java.nio.charset.StandardCharsets.UTF_8);
        } catch (Exception e) {
            return;
        }
        try {
            JSONObject json = new JSONObject(text);
            // The play mode keys first: changing one by hand makes the mode Custom (put).
            for (String key : new String[]{"fps_mode", "textures", "upscaler", "sharpness"}) {
                if (!json.has(key)) continue;
                String value = json.optString(key, str(key));
                if (!value.equals(str(key))) put(key, value);
            }
            for (String key : GRASS_KEYS) {
                if (!json.has(key)) continue;
                String value = json.optString(key, str(key));
                if (!value.equals(str(key))) put(key, value);
            }
            if (json.has("show_fps")) {
                boolean value = json.optBoolean("show_fps", bool("show_fps"));
                if (value != bool("show_fps")) put("show_fps", value);
            }
            if (json.has("shadow_reuse")) {
                boolean value = json.optBoolean("shadow_reuse", bool("shadow_reuse"));
                if (value != bool("shadow_reuse")) put("shadow_reuse", value);
            }
            // The menu sets the mode to Custom when it changes one of its values.
            String mode = json.optString("play_mode", "");
            if (!mode.isEmpty() && !mode.equals(str("play_mode"))) put("play_mode", mode);
        } catch (Exception e) {
            android.util.Log.w(GameActivity.TAG, "cannot read the menu settings file", e);
        }
    }

    static float displayHz(Context ctx) {
        try {
            android.view.Display d = ctx.getDisplay();
            return d != null ? d.getRefreshRate() : 60f;
        } catch (Exception e) {
            return 60f;
        }
    }

    private static String versionName(Context ctx) {
        try {
            return ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), 0).versionName;
        } catch (Exception e) {
            return "?";
        }
    }

    /** The RAM of the device, in bytes (0 when the system does not tell). */
    static long totalRam(Context ctx) {
        try {
            android.app.ActivityManager am =
                    (android.app.ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
            android.app.ActivityManager.MemoryInfo info = new android.app.ActivityManager.MemoryInfo();
            am.getMemoryInfo(info);
            return info.totalMem;
        } catch (Exception e) {
            return 0;
        }
    }

    /**
     * The memory level that fits the device: the game, the Android and the emulator share the RAM.
     * The automatic level never goes above the standard one (the Odin 3 keeps what it has today).
     */
    static String autoMemoryLevel(Context ctx) {
        long ram = totalRam(ctx);
        if (ram <= 0) return "normal";
        long gb = ram / (1024L * 1024 * 1024);
        if (gb < 6) return "low";
        if (gb < 9) return "medium";
        return "normal";
    }

    /** The RAM of the device, in whole GB (0 when the system does not tell). */
    static long ramGb(Context ctx) {
        return totalRam(ctx) / (1024L * 1024 * 1024);
    }

    /** The levels in order, from the smallest budget to the biggest. */
    private static int levelRank(String level) {
        switch (level) {
            case "low":
                return 0;
            case "medium":
                return 1;
            case "normal":
                return 2;
            case "high":
                return 3;
            default:
                return 2;
        }
    }

    /** SotC-PC dynamic_fps_step: refresh / smallest whole divisor that brings it to 50 or less. */
    static String dynamicFpsStep(float hz) {
        if (hz < 30) hz = 60;
        int divisor = 2;
        while (hz / divisor > 50) divisor++;
        String s = String.format(java.util.Locale.ROOT, "%.2f", hz / divisor);
        s = s.replaceAll("0+$", "").replaceAll("\\.$", "");
        return s;
    }
}
