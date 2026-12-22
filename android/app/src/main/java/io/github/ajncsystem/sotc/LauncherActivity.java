// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.ajncsystem.sotc;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings.Secure;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;

/**
 * The launcher: the Android counterpart of SotC-PC's launcher (pages Jogar, Jogo e saves, Imagem
 * e FPS, Controles e som, Driver de vídeo, Avançado). Settings go to the game process as its
 * environment (Settings.gameEnvironment), as sotc.ini / the PC launcher do. Made for a gamepad:
 * D-pad moves the focus, A confirms, B goes back.
 */
public class LauncherActivity extends Activity {
    private static final int REQ_GAME_DIR = 1, REQ_PREPARED_DIR = 2, REQ_DRIVER = 3, REQ_SYS_MODULES = 5;
    private static final int REQ_PREPARE = 4;

    // Native preparation (link_modules.cpp) — standalone library, no GPU/runtime deps
    static {
        System.loadLibrary("sotc_prepare");
    }
    private static native int prepareGame(String gameDir, String outputDir, String[] sysModules, StringBuilder error);

    // Theme (dark, as SotC-PC's sotc_theme).
    private static final int BG = 0xFF101418, PANEL = 0xFF171C22, ITEM = 0xFF1F262E, FOCUS = 0xFF3A5A7A;
    private static final int TEXT = 0xFFE8E4DA, DIM = 0xFF9AA4AE, ACCENT = 0xFFD9B26A, OK = 0xFF7CC08A, BAD = 0xFFE07A6A;

    private Settings settings;
    private LinearLayout nav, content;
    private ScrollView contentScroll;
    private String page = "play";
    private boolean wizardDone = false;
    private boolean preparing = false; // an on-device preparation is running

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        settings = new Settings(this);
        // First start: check if we need the setup wizard (game_dir not configured).
        wizardDone = !settings.str("game_dir").isEmpty();
        buildFrame();
        showPage(wizardDone ? page : "wizard");
        // Scripted tests (adb): "am start -n .../.LauncherActivity --ez autostart true" opens the
        // game with the saved settings, without a tap on JOGAR that another window could catch.
        if (getIntent() != null && getIntent().getBooleanExtra("autostart", false)) {
            getIntent().removeExtra("autostart");
            startGame();
        }
        // Scripted tests: "am start -n .../.LauncherActivity --ez autoprepare true" triggers the
        // on-device preparation flow (PREPARAR AGORA) automatically without UI interaction.
        if (getIntent() != null && getIntent().getBooleanExtra("autoprepare", false)) {
            getIntent().removeExtra("autoprepare");
            File prepared = settings.preparedDir(this);
            startPreparation(prepared.getAbsolutePath());
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Back from the game: the in-game menu may have changed the settings (the quick drawer).
        settings.importMenuSettings(this);
        reportGameExit();
        if (content != null) showPage(page);  // back from the game or the permission screen
        hideSystemBars();
    }

    private boolean updateChecked = false;
    private boolean permissionAsked = false;
    private AlertDialog permissionDialog;

    /** Opens Android's "All files access" page for this app. */
    private void openFilePermission() {
        try {
            startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {
            startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    /** sotc: the file permission is missing: a message that says why, with the way to grant it. */
    private void askFilePermission() {
        if (permissionDialog != null && permissionDialog.isShowing()) return;
        permissionDialog = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(L.t("Permissão de arquivos", "File access"))
                .setMessage(L.t("O jogo é lido de onde está (por exemplo \"PlayStation 4\" no cartão SD). "
                                + "Para isso o Android pede \"Acesso a todos os arquivos\": toque em Liberar "
                                + "e ligue a opção para este app.",
                        "The game is read where it is (for example \"PlayStation 4\" on the SD card). "
                                + "Android asks for \"All files access\" for that: tap Allow and turn it on "
                                + "for this app."))
                .setPositiveButton(L.t("Liberar", "Allow"), (d, w) -> openFilePermission())
                .setNegativeButton(L.t("Agora não", "Not now"), null)
                .show();
    }

    @Override
    protected void onPostResume() {
        super.onPostResume();
        // sotc: ask for the file permission once per start when it is missing (a new install, or
        // after reinstalling), instead of only marking it in the list.
        if (!permissionAsked && !Environment.isExternalStorageManager() && !"wizard".equals(page)) {
            permissionAsked = true;
            content.postDelayed(this::askFilePermission, 600);
        }
        // sotc: one look for a newer release per launcher start, as SotC-PC (Updater).
        if (!updateChecked && settings.bool("check_updates")) {
            updateChecked = true;
            content.postDelayed(() -> checkUpdates(false), 2000);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
    }

    private void hideSystemBars() {
        android.view.WindowInsetsController c = getWindow().getInsetsController();
        if (c == null) return;
        c.hide(android.view.WindowInsets.Type.systemBars());
        c.setSystemBarsBehavior(android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
    }

    // ---- gamepad ------------------------------------------------------------------------------

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int code = e.getKeyCode();
        if (code == KeyEvent.KEYCODE_BUTTON_A) {
            return super.dispatchKeyEvent(new KeyEvent(e.getDownTime(), e.getEventTime(), e.getAction(),
                    KeyEvent.KEYCODE_DPAD_CENTER, e.getRepeatCount(), e.getMetaState()));
        }
        if (code == KeyEvent.KEYCODE_BUTTON_B) {
            if (e.getAction() == KeyEvent.ACTION_UP) onBackPressed();
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    // ---- frame --------------------------------------------------------------------------------

    private void buildFrame() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.HORIZONTAL);
        root.setBackgroundColor(0x00000000);

        LinearLayout side = new LinearLayout(this);
        side.setOrientation(LinearLayout.VERTICAL);
        side.setBackgroundColor(0x00000000);
        side.setPadding(dp(16), dp(20), dp(16), dp(16));
        // sotc: the title art (chosen by the player who runs the project), full width of the
        // side panel, rounded corners; the title is in the art, so no title text.
        android.widget.ImageView art = new android.widget.ImageView(this);
        art.setImageResource(R.drawable.launcher_title);
        art.setAdjustViewBounds(true);
        art.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
        art.setClipToOutline(true);
        art.setOutlineProvider(new android.view.ViewOutlineProvider() {
            @Override
            public void getOutline(View view, android.graphics.Outline outline) {
                outline.setRoundRect(0, 0, view.getWidth(), view.getHeight(), dp(12));
            }
        });
        LinearLayout.LayoutParams artLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        artLp.bottomMargin = dp(4);
        side.addView(art, artLp);
        TextView sub = text("Android · v" + BuildConfigLite.VERSION, 13, DIM);
        sub.setPadding(0, dp(4), 0, dp(18));
        side.addView(sub);
        nav = new LinearLayout(this);
        nav.setOrientation(LinearLayout.VERTICAL);
        side.addView(nav);
        String[][] pages = {{"play", L.t("Jogar", "Play")}, {"game", L.t("Jogo e saves", "Game and saves")}, {"image", L.t("Imagem e FPS", "Image and FPS")},
                {"controls", L.t("Controles e som", "Controls and sound")}, {"driver", L.t("Driver de vídeo", "Video driver")}, {"advanced", L.t("Avançado", "Advanced")}, {"help", L.t("Ajuda", "Help")}};
        for (String[] p : pages) {
            Button b = button(p[1], false);
            b.setOnClickListener(v -> showPage(p[0]));
            b.setTag(p[0]);
            nav.addView(b, matchWrap(0, dp(6)));
        }
        ScrollView sideScroll = new ScrollView(this);
        sideScroll.setBackgroundColor(0x80171C22);  // the panel, a little see-through
        sideScroll.setFillViewport(true);
        sideScroll.addView(side);
        root.addView(sideScroll, new LinearLayout.LayoutParams(dp(260), ViewGroup.LayoutParams.MATCH_PARENT));

        contentScroll = new ScrollView(this);
        contentScroll.setFillViewport(true);
        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(28), dp(22), dp(28), dp(28));
        contentScroll.addView(content);
        root.addView(contentScroll, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        // sotc: the artwork (chosen by the player who runs the project) behind everything, darkened
        // so the cards read; the Play page also shows it clear, as a banner (playBanner).
        android.widget.FrameLayout frame = new android.widget.FrameLayout(this);
        frame.setBackgroundColor(BG);
        android.widget.ImageView bg = new android.widget.ImageView(this);
        bg.setImageResource(R.drawable.launcher_bg);
        bg.setScaleType(android.widget.ImageView.ScaleType.CENTER_CROP);
        frame.addView(bg, new android.widget.FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        View dim = new View(this);
        dim.setBackgroundColor(0x80101418);  // the artwork shows through
        frame.addView(dim, new android.widget.FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        frame.addView(root, new android.widget.FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(frame);
    }

    private void showPage(String name) {
        page = name;
        for (int i = 0; i < nav.getChildCount(); ++i) {
            View b = nav.getChildAt(i);
            b.setSelected(name.equals(b.getTag()));
        }
        content.removeAllViews();
        switch (name) {
            case "wizard": pageWizard(); break;
            case "game": pageGame(); break;
            case "image": pageImage(); break;
            case "controls": pageControls(); break;
            case "driver": pageDriver(); break;
            case "advanced": pageAdvanced(); break;
            case "help": pageHelp(); break;
            default: pagePlay(); break;
        }
        contentScroll.scrollTo(0, 0);
    }

    // ---- pages --------------------------------------------------------------------------------

    private void pagePlay() {
        heading(L.t("Jogar", "Play"));
        File game = gameDir();
        File prepared = settings.preparedDir(this);
        boolean perm = Environment.isExternalStorageManager();
        boolean gameOk = game != null && new File(game, "eboot.bin").isFile();
        boolean prepOk = new File(prepared, "boot-linked.bin").isFile();

        // sotc: PLAY at the top of the page, above the checks (asked by the user)
        Button play = button(L.t("JOGAR", "PLAY"), true);
        play.setTextSize(TypedValue.COMPLEX_UNIT_SP, 26);
        play.setEnabled(gameOk);
        play.setOnClickListener(v -> {
            if (!Environment.isExternalStorageManager()) {
                askFilePermission();  // sotc: say why and open the setting, instead of a dead button
                return;
            }
            autoPrepare(this::startGame);
        });
        LinearLayout.LayoutParams lp = matchWrap(dp(8), dp(14));
        lp.height = dp(84);
        content.addView(play, lp);
        if (prepOk || !gameOk) play.requestFocus();

        status(L.t("Permissão de arquivos", "File access"), perm, perm ? L.t("acesso a todos os arquivos liberado", "access to all files granted") : L.t("toque em Jogo e saves para liberar", "tap Game and saves to grant it"));
        status(L.t("Jogo", "Game"), gameOk, gameOk ? gameDescription(game) : L.t("escolha a pasta do jogo (CUSA08809 ou CUSA08034)", "pick the game folder (CUSA08809 or CUSA08034)"));
        status(L.t("Imagem preparada", "Prepared image"), prepOk, prepOk ? prepared.getAbsolutePath()
                : L.t("é gerada sozinha ao tocar em JOGAR (30-60 s, só na primeira vez)", "built automatically when you tap PLAY (30-60 s, first time only)"));
        status(L.t("Driver de vídeo", "Video driver"), true, driverTitle());

        choice(L.t("Modo de jogo", "Game mode"), Settings.PLAY_MODES, settings.str("play_mode"), v -> {
            settings.applyPlayMode(v);
            showPage("play");
        });
        hint(playModeHint(settings.str("play_mode")));


        Button log = button(L.t("Ver o relatório da última sessão", "View the last session report"), false);
        log.setOnClickListener(v -> showLastLog());
        content.addView(log, matchWrap(dp(12), 0));
    }

    private void pageGame() {
        heading(L.t("Jogo e saves", "Game and saves"));
        if (!Environment.isExternalStorageManager()) {
            hint(L.t("O jogo é lido de onde está (por exemplo \"PlayStation 4\" no cartão SD). O Android pede ", "The game is read where it is (for example \"PlayStation 4\" on the SD card). Android asks for ")
                    + L.t("\"Acesso a todos os arquivos\" para isso.", "\"All files access\" for that."));
            action(L.t("Liberar acesso a todos os arquivos", "Grant access to all files"), () -> {
                try {
                    startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                            Uri.parse("package:" + getPackageName())));
                } catch (Exception e) {
                    startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                }
            });
        }
        File game = gameDir();
        label(L.t("Pasta do jogo", "Game folder"));
        value(game != null ? game.getAbsolutePath() + "\n" + gameDescription(game) : L.t("nenhuma", "none"));
        row(new String[]{L.t("Escolher pasta…", "Choose folder…"), L.t("Procurar no aparelho", "Search the device")}, new Runnable[]{
                () -> pickFolder(REQ_GAME_DIR),
                () -> {
                    File g = GameLocator.find(this);
                    if (g != null) {
                        settings.put("game_dir", g.getAbsolutePath());
                        toast(L.t("Jogo encontrado: ", "Game found: ") + g.getAbsolutePath());
                    } else {
                        toast(L.t("Nenhum CUSA08809/CUSA08034 com eboot.bin em \"PlayStation 4\"", "No CUSA08809/CUSA08034 with eboot.bin in \"PlayStation 4\""));
                    }
                    showPage("game");
                    autoPrepare(null);
                }});
        hint(L.t("A atualização (pasta CUSA08809-patch ao lado) é aplicada por cima automaticamente.", "The update (the CUSA08809-patch folder next to it) is applied on top automatically."));

        File prepared = settings.preparedDir(this);
        label(L.t("Imagem preparada", "Prepared image"));
        boolean prepOk = new File(prepared, "boot-linked.bin").isFile();
        value(prepared.getAbsolutePath() + "\n" + (prepOk ? L.t("boot-linked.bin encontrado", "boot-linked.bin found")
                + (new File(prepared, "content.bin").isFile() ? L.t(" · content.bin encontrado", " · content.bin found") : "") : L.t("boot-linked.bin não encontrado", "boot-linked.bin not found")));

        if (!prepOk && game != null && new File(game, "eboot.bin").isFile()) {
            Button prepare = button(L.t("PREPARAR AGORA (gera boot-linked.bin + content.bin)", "PREPARE NOW (builds boot-linked.bin + content.bin)"), true);
            prepare.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
            prepare.setOnClickListener(v -> startPreparation(prepared.getAbsolutePath()));
            LinearLayout.LayoutParams lp = matchWrap(dp(8), 0);
            lp.height = dp(72);
            add(prepare, lp);
            hint(L.t("Gera a imagem no próprio aparelho — não precisa de PC. Leva 30-60 segundos.", "Builds the image on the device itself, no PC needed. Takes 30-60 seconds."));
        }

        row(new String[]{L.t("Escolher pasta out…", "Choose out folder…"), L.t("Usar a pasta do app", "Use the app folder")}, new Runnable[]{
                () -> pickFolder(REQ_PREPARED_DIR),
                () -> { settings.put("prepared_dir", ""); showPage("game"); }});
        hint(L.t("Se você já tem a pasta out do SotC-PC (boot-linked.bin, content.bin) no PC, copie-a para ", "If you already have SotC-PC's out folder (boot-linked.bin, content.bin) on a PC, copy it to ")
                + L.t("o aparelho e escolha-a aqui. Sem PC, use o botão PREPARAR AGORA acima.", "the device and pick it here. Without a PC, use the PREPARE NOW button above."));

        // Módulos do sistema (áudio): os arquivos do próprio console do usuário (nunca inclusos no app).
        label(L.t("Módulos do sistema (áudio)", "System modules (audio)"));
        String sysDir = settings.str("sys_modules_dir");
        String[] sysNames = {"libSceUlt.sprx", "libSceNgs2.sprx"};
        StringBuilder sysState = new StringBuilder(sysDir.isEmpty() ? L.t("nenhuma", "none") : sysDir);
        if (!sysDir.isEmpty()) {
            for (String n : sysNames) {
                sysState.append("\n").append(new File(sysDir, n).isFile() ? "✔ " : "✘ ").append(n);
            }
        }
        value(sysState.toString());
        row(new String[]{L.t("Escolher pasta dos .sprx…", "Choose the .sprx folder…"), L.t("Limpar", "Clear")}, new Runnable[]{
                () -> pickFolder(REQ_SYS_MODULES),
                () -> { settings.put("sys_modules_dir", ""); showPage("game"); }});
        hint(L.t("O som do PS4 usa dois módulos de firmware do seu próprio console: libSceUlt.sprx e ", "PS4 sound uses two firmware modules from your own console: libSceUlt.sprx and ")
                + L.t("libSceNgs2.sprx (em /system/exe no PS4). Copie os dois para uma pasta no aparelho e ", "libSceNgs2.sprx (in /system/exe on the PS4). Copy both to a folder on the device and ")
                + L.t("escolha essa pasta aqui — o app os liga à imagem na próxima preparação. ", "pick that folder here; the app links them into the image on the next preparation. ")
                + L.t("Sem eles o jogo roda, mas o áudio fica mudo.", "Without them the game runs, but silent."));

        choice(L.t("Idioma do launcher", "Launcher language"), L.UI_LANGUAGES, settings.str("ui_language"), v -> {
            settings.put("ui_language", v);
            L.set(v);
            buildFrame();
        });
        text(L.t("Nome do jogador", "Player name"), "player_name", false);
        choice(L.t("Idioma do jogo", "Game language"), Settings.LANGUAGES, settings.str("language"), v -> settings.put("language", v));
        File ext = getExternalFilesDir(null);
        hint("Saves: " + new File(ext, "user/savedata").getAbsolutePath());
    }

    private void pageImage() {
        heading(L.t("Imagem e FPS", "Image and FPS"));
        label(L.t("Resolução e quadros", "Resolution and frame rate"));
        choice(L.t("Resolução interna", "Internal resolution"), Settings.RENDER_SIZES, settings.str("render_res"), v -> settings.put("render_res", v));
        choice(L.t("Saída", "Output"), Settings.OUTPUTS, settings.str("output_res"), v -> settings.put("output_res", v));
        choice(L.t("Taxa de quadros", "Frame rate"), Settings.FPS_MODES, settings.str("fps_mode"), v -> { settings.put("fps_mode", v); showPage("image"); });
        if (settings.str("fps_mode").equals("60"))
            toggle(L.t("FPS dinâmico (cai para um passo estável quando 60 não dá)", "Dynamic FPS (drops to a stable step when 60 is out of reach)"), "fps_dynamic");
        label(L.t("Qualidade", "Quality"));
        choice(L.t("Qualidade das texturas", "Texture quality"), Settings.TEXTURES, settings.str("textures"), v -> settings.put("textures", v));
        toggle(L.t("Texturas nítidas (filtro anisotrópico 16x)", "Sharp textures (16x anisotropic filtering)"), "af16");
        choice(L.t("Ampliação", "Upscaling"), Settings.UPSCALERS, settings.str("upscaler"), v -> settings.put("upscaler", v));
        choice(L.t("Nitidez (RCAS)", "Sharpness (RCAS)"), Settings.SHARPNESS, settings.str("sharpness"), v -> settings.put("sharpness", v));
        label(L.t("Memória de vídeo", "Video memory"));
        choice(L.t("Uso de memória de vídeo", "Video memory use"), Settings.VRAM_USE, settings.str("vram_use"), v -> settings.put("vram_use", v));
        long ram = Settings.totalRam(this);
        if (ram > 0) {
            hint(L.t("Este aparelho tem ", "This device has ") + Settings.ramGb(this) + L.t(" GB de RAM; o automático usa o nível ", " GB of RAM; automatic uses the level ")
                    + Settings.label(Settings.VRAM_USE, Settings.autoMemoryLevel(this))
                    + L.t(". Em aparelhos com menos de 9 GB o nível escolhido é limitado ao automático.", ". On devices with less than 9 GB the chosen level is capped at the automatic one."));
        }
        choice(L.t("Perfil de memória", "Memory profile"), Settings.VRAM_PROFILES, settings.str("vram_profile"), v -> settings.put("vram_profile", v));
        label(L.t("Tela e desempenho", "Display and performance"));
        choice(L.t("Apresentação", "Presentation"), Settings.PRESENT_MODES, settings.str("present_mode"), v -> settings.put("present_mode", v));
        toggle(L.t("Barra de desempenho no topo (FPS, CPU, GPU, RAM, VRAM, bateria)", "Performance bar at the top (FPS, CPU, GPU, RAM, VRAM, battery)"), "show_fps");
        toggle(L.t("Sombras distantes reaproveitadas (mais FPS; as sombras piscam)", "Reused distant shadows (more FPS; shadows flicker)"), "shadow_reuse");
        hint(L.t("O menu rápido do jogo (L3 + R3, ou a borda esquerda da tela) muda estas opções durante ", "The in-game quick menu (L3 + R3, or the left edge of the screen) changes these options while ")
                + L.t("a jogatina; o launcher guarda a última escolha.", "you play; the launcher keeps the last choice."));
        label(L.t("Efeitos", "Effects"));
        for (String[] e : Settings.EFFECTS) toggle(L.tr(e[1]), e[0]);
        for (String[] e : Settings.PERF_EFFECTS) toggle(L.tr(e[1]) + L.t(" (pesa no FPS)", " (costs FPS)"), e[0]);
        label(L.t("Abertura", "Intro"));
        toggle(L.t("Pular os logos de abertura", "Skip the opening logos"), "skip_logos");
        toggle(L.t("Pular o filme de abertura e a tela de título", "Skip the intro movie and the title screen"), "skip_film");
    }

    private void pageControls() {
        heading(L.t("Controles e som", "Controls and sound"));
        label(L.t("Controle", "Controller"));
        hint(L.t("O controle do Odin 3 é o controle do PS4: A = ✕, B = ○, X = □, Y = △, L1/R1, L2/R2, ", "The Odin 3 controls are the PS4 pad: A = ✕, B = ○, X = □, Y = △, L1/R1, L2/R2, ")
                + L.t("Start = Options, Select = touchpad. Os analógicos são os do PS4.", "Start = Options, Select = touchpad. The sticks are the PS4's."));
        toggle(L.t("Vibração", "Vibration"), "rumble");
        String[][] vol = new String[11][2];
        for (int i = 0; i <= 10; ++i) { vol[i][0] = String.valueOf(i * 10); vol[i][1] = (i * 10) + "%"; }
        label(L.t("Som", "Sound"));
        choice("Volume", vol, settings.str("volume"), v -> settings.put("volume", v));
        choice(L.t("Canais de som", "Sound channels"), Settings.AUDIO_CHANNELS, settings.str("audio_channels"), v -> settings.put("audio_channels", v));
    }

    private void pageDriver() {
        heading(L.t("Driver de vídeo", "Video driver"));
        hint(L.t("Pacotes adrenotools (.zip com meta.json), os mesmos do Eden e do Bachata S4. Se o jogo fechar ", "adrenotools packages (.zip with meta.json), the same as Eden's and Bachata S4's. If the game closes ")
                + L.t("com \"Vulkan device lost\", experimente outro Turnip.", "with \"Vulkan device lost\", try another Turnip."));
        String current = settings.str("driver");
        List<DriverInstaller.Entry> list = DriverInstaller.discover(this);
        for (DriverInstaller.Entry d : list) {
            boolean sel = d.value.equals(current);
            Button b = button((sel ? "● " : "○ ") + d.title + "\n" + d.detail, sel);
            b.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            b.setAllCaps(false);
            b.setOnClickListener(v -> { settings.put("driver", d.value); showPage("driver"); });
            add(b, matchWrap(dp(6), 0));
        }
        row(new String[]{L.t("Importar driver (.zip)…", "Import driver (.zip)…"), L.t("Procurar de novo", "Search again")}, new Runnable[]{
                () -> {
                    Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType("application/zip");
                    startActivityForResult(i, REQ_DRIVER);
                },
                () -> showPage("driver")});
        text(L.t("Opções do Turnip (TU_DEBUG, ex.: sysmem,nolrz)", "Turnip options (TU_DEBUG, e.g. sysmem,nolrz)"), "tu_debug", false);
    }

    private void pageAdvanced() {
        heading(L.t("Avançado", "Advanced"));
        text(L.t("Variáveis do motor (cvars NOME=valor, separadas por espaço)", "Engine variables (cvars NAME=value, space separated)"), "engine_cvars", true);
        text(L.t("Variáveis de ambiente extras (NOME=valor)", "Extra environment variables (NAME=value)"), "extra_env", true);
        choice(L.t("Leituras da GPU", "GPU readbacks"), Settings.READBACKS, settings.str("readbacks"), v -> settings.put("readbacks", v));
        label(L.t("Desempenho", "Performance"));
        toggle(L.t("Sem culling de índices na GPU (Pink-shadPS4)", "No index culling on the GPU (Pink-shadPS4)"), "perf_culling");
        toggle(L.t("Gravação de comandos Vulkan em thread própria", "Vulkan command recording on its own thread"), "perf_record_thread");
        toggle(L.t("Acesso direto à memória (DMA)", "Direct memory access (DMA)"), "perf_dma");
        toggle(L.t("Leituras da GPU antecipadas (hot readbacks)", "Early GPU readbacks (hot readbacks)"), "rb_hot");
        label("Android");
        toggle(L.t("Ordem de memória do x86 (TSO) no FEX — desligar é mais rápido e pode travar", "x86 memory ordering (TSO) in FEX: off is faster and may hang"), "fex_tso");
        toggle(L.t("Autoteste do FEX ao abrir", "FEX self-test at start"), "selftest");
        toggle(L.t("Menu de depuração da Bluepoint", "Bluepoint debug menu"), "debug_menu");
        action(L.t("Limpar o cache de shaders", "Clear the shader cache"), () -> {
            File dir = new File(getExternalFilesDir(null), "user/gpu");
            deleteTree(dir);
            //noinspection ResultOfMethodCallIgnored
            dir.mkdirs();
            toast(L.t("Cache de shaders apagado; ele é refeito na próxima abertura.", "Shader cache cleared; it is rebuilt on the next start."));
        });
        action(L.t("Ver o relatório da última sessão", "View the last session report"), this::showLastLog);
    }

    // ---- help ---------------------------------------------------------------------------------

    private void pageHelp() {
        heading(L.t("Ajuda", "Help"));
        hint(L.t("Links úteis para acompanhar o projeto, ver mudanças e reportar problemas.", "Links to follow the project, see changes and report problems."));

        action(L.t("Abrir GitHub do Porte", "Open the port's GitHub"), () -> {
            Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/AjncSystem/ShadowOfTheColossus-Android"));
            startActivity(i);
        });
        action(L.t("Ver Changelog (Releases)", "View the changelog (Releases)"), () -> {
            Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/AjncSystem/ShadowOfTheColossus-Android/releases"));
            startActivity(i);
        });
        action(L.t("Reportar Problema / Compatibilidade", "Report a problem / compatibility"), () -> {
            Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/AjncSystem/ShadowOfTheColossus-Android/issues/new/choose"));
            startActivity(i);
        });

        add(new View(this), matchWrap(dp(16), 0)); // spacer

        label(L.t("Atualizações", "Updates"));
        hint(L.t("Versão instalada: v", "Installed version: v") + BuildConfigLite.VERSION);
        action(L.t("Procurar atualização", "Check for updates"), () -> checkUpdates(true));
        toggle(L.t("Procurar atualizações ao abrir", "Check for updates at startup"), "check_updates");

        label(L.t("Atalhos no jogo (menu rápido: swipe borda esquerda / L3+R3)", "In game (quick menu: swipe from the left edge / L3+R3)"));
        hint(L.t("• FPS: 30 / 60 / Ilimitado\n", "• FPS: 30 / 60 / Unlimited\n")
                + L.t("• Monitor de FPS: Escondido / Mostrado\n", "• FPS monitor: Hidden / Shown\n")
                + L.t("• Ampliação: FSR 1 / Bilinear\n", "• Upscaling: FSR 1 / Bilinear\n")
                + L.t("• Nitidez (RCAS): Alta / Média / Baixa / Desligada\n", "• Sharpness (RCAS): High / Medium / Low / Off\n")
                + L.t("• Texturas: Desligada / Alta / Máxima\n", "• Textures: Off / High / Max\n")
                + L.t("• Ritmo dos quadros: Vblank / Suave\n", "• Frame pacing: Vblank / Smooth\n")
                + L.t("• Sombras distantes: Desligado / Ligado\n", "• Distant shadows: Off / On\n")
                + L.t("• Menu completo: abre todas as configurações (abas no topo, incluindo Ajuda)", "• Full menu: opens every setting (tabs at the top, Help included)"));

        add(new View(this), matchWrap(dp(16), 0)); // spacer

        label(L.t("Variáveis de ambiente úteis (defina em \"Avançado\" → Variáveis extras)", "Useful environment variables (set them in \"Advanced\" → Extra variables)"));
        hint(L.t("• SOTC_PC_MEMORY=1 — importa memória do jogo via Turnip (reiniciar jogo)\n", "• SOTC_PC_MEMORY=1 — imports the game's memory through Turnip (restart the game)\n")
                + L.t("• SOTC_PC_MEMORY_CHUNK_MB=64 — tamanho do chunk (1–128)\n", "• SOTC_PC_MEMORY_CHUNK_MB=64 — chunk size (1–128)\n")
                + L.t("• SOTC_RENDER=960x540 — resolução interna\n", "• SOTC_RENDER=960x540 — internal resolution\n")
                + L.t("• TU_DEBUG=nomultipos — flags do Turnip\n", "• TU_DEBUG=nomultipos — Turnip flags\n")
                + L.t("• SOTC_GPU_TIMES=1 — imprime tempos de GPU no logcat\n", "• SOTC_GPU_TIMES=1 — prints GPU times to logcat\n")
                + L.t("• SOTC_FPS_CAP=30 — limite de FPS (30, 60, 0=ilimitado)", "• SOTC_FPS_CAP=30 — FPS cap (30, 60, 0=unlimited)"));

        add(new View(this), matchWrap(dp(16), 0)); // spacer

        label(L.t("Versão do porte", "Port version"));
        value("Shadow of the Colossus Android · v" + BuildConfigLite.VERSION);
        hint(L.t("Baseado no SotC-PC, shadPS4, FEXCore e Turnip (Mesa freedreno). GPL-2.0.", "Based on SotC-PC, shadPS4, FEXCore and Turnip (Mesa freedreno). GPL-2.0."));
    }

    // ---- wizard -------------------------------------------------------------------------------

    /**
     * First-run setup wizard: guides the user to select the game folder (CUSA08809/CUSA08034 with
     * eboot.bin) and prepares the game automatically (generates boot-linked.bin + content.bin on-device).
     * Shows on first launch when game_dir is not configured.
     */
    private void pageWizard() {
        heading(L.t("Bem-vindo ao Shadow of the Colossus", "Welcome to Shadow of the Colossus"));
        choice(L.t("Idioma do launcher", "Launcher language"), L.UI_LANGUAGES, settings.str("ui_language"), v -> {
            settings.put("ui_language", v);
            L.set(v);
            buildFrame();
        });
        TextView subtitle = text(L.t("Configure o jogo para começar a jogar.", "Set up the game to start playing."), 16, DIM);
        subtitle.setPadding(0, 0, 0, dp(24));
        add(subtitle);

        // Step 1: Game folder
        label(L.t("Passo 1: Pasta do jogo (dump do PS4)", "Step 1: Game folder (PS4 dump)"));
        hint(L.t("Procure a pasta CUSA08809 (Europa 1.01) ou CUSA08034 (EUA 1.00) que contenha eboot.bin e sce_sys/param.sfo. ", "Look for the CUSA08809 (Europe 1.01) or CUSA08034 (USA 1.00) folder with eboot.bin and sce_sys/param.sfo. ")
                + L.t("Costuma estar em \"PlayStation 4\" no armazenamento interno ou no cartão SD.", "It is usually in \"PlayStation 4\" on the internal storage or the SD card."));

        File autoGame = GameLocator.find(this);
        if (autoGame != null) {
            status(L.t("Jogo encontrado automaticamente", "Game found automatically"), true, autoGame.getAbsolutePath() + "\n" + gameDescription(autoGame));
            Button useAuto = button(L.t("Usar esta pasta", "Use this folder"), false);
            useAuto.setOnClickListener(v -> {
                settings.put("game_dir", autoGame.getAbsolutePath());
                wizardDone = true;
                showPage("wizard");
                autoPrepare(null);
            });
            add(useAuto, matchWrap(dp(12), dp(6)));
        } else {
            status(L.t("Jogo não encontrado automaticamente", "Game not found automatically"), false, L.t("escolha a pasta manualmente", "pick the folder by hand"));
        }

        row(new String[]{L.t("Escolher pasta do jogo…", "Choose game folder…"), L.t("Procurar novamente", "Search again")}, new Runnable[]{
                () -> pickFolder(REQ_GAME_DIR),
                () -> showPage("wizard")});

        hint(L.t("A atualização (pasta CUSA08809-patch ao lado) é aplicada por cima automaticamente.", "The update (the CUSA08809-patch folder next to it) is applied on top automatically."));

        // Step 2: Automatic preparation (only show if game_dir is set)
        if (!settings.str("game_dir").isEmpty()) {
            add(new View(this), matchWrap(dp(24), 0)); // spacer
            label(L.t("Passo 2: Preparar o jogo (gera boot-linked.bin + content.bin no aparelho)", "Step 2: Prepare the game (builds boot-linked.bin + content.bin on the device)"));
            hint(L.t("O app gera os arquivos necessários automaticamente a partir do seu dump — sem precisar de PC! ", "The app builds the files it needs from your dump by itself, no PC needed. ")
                    + L.t("Os arquivos ficam na pasta do app: Android/data/io.github.ajncsystem.sotc/files/game/", "The files go to the app folder: Android/data/io.github.ajncsystem.sotc/files/game/"));

            File prepared = settings.preparedDir(this);
            boolean prepOk = new File(prepared, "boot-linked.bin").isFile();
            status(L.t("Imagem preparada", "Prepared image"), prepOk, prepOk ? prepared.getAbsolutePath() + L.t("\nboot-linked.bin encontrado", "\nboot-linked.bin found")
                            + (new File(prepared, "content.bin").isFile() ? L.t(" · content.bin encontrado", " · content.bin found") : "")
                            : L.t("ainda não preparada", "not prepared yet"));

            if (!prepOk) {
                Button prepare = button(L.t("PREPARAR AGORA (gera boot-linked.bin + content.bin)", "PREPARE NOW (builds boot-linked.bin + content.bin)"), true);
                prepare.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
                prepare.setOnClickListener(v -> startPreparation(prepared.getAbsolutePath()));
                LinearLayout.LayoutParams lp = matchWrap(dp(12), 0);
                lp.height = dp(72);
                add(prepare, lp);
                prepare.requestFocus();

                hint(L.t("A preparação leva 30-60 segundos. O app lê o eboot.bin e os módulos PRX (sce_module/), ", "Preparing takes 30-60 seconds. The app reads eboot.bin and the PRX modules (sce_module/), ")
                        + L.t("resolve imports e aplica ~700.000 relocações para criar a imagem BBPROBE5 que o jogo usa.", "resolves imports and applies ~700,000 relocations to build the BBPROBE5 image the game uses."));

                // Fallback: manual copy option
                add(new View(this), matchWrap(dp(12), 0)); // spacer
                label(L.t("Ou, se preferir copiar do PC:", "Or, if you prefer to copy from a PC:"));
                hint(L.t("▶ No PC: abra o SotC-PC com seu dump do jogo → ele cria a pasta out/ com boot-linked.bin e content.bin\n", "▶ On the PC: open SotC-PC with your game dump → it creates the out/ folder with boot-linked.bin and content.bin\n")
                        + L.t("▶ Copie esses 2 arquivos para:\n  ", "▶ Copy those 2 files to:\n  ") + prepared.getAbsolutePath() + "\n"
                        + L.t("  (use cabo USB, FTP, ou gerenciador de arquivos)", "  (USB cable, FTP or a file manager)"));

                row(new String[]{L.t("Abrir pasta do app", "Open the app folder"), L.t("Já copiei, verificar", "Copied, check again")}, new Runnable[]{
                        () -> {
                            // Open folder with system file manager (Android 11+)
                            Intent i = new Intent(Intent.ACTION_VIEW);
                            Uri uri = Uri.parse("content://com.android.externalstorage.documents/tree/" +
                                    getPackageName() + "%3Afiles%2Fgame");
                            i.setData(uri);
                            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                            try { startActivity(i); } catch (Exception e) {
                                toast(L.t("Use um gerenciador de arquivos para abrir:\n", "Use a file manager to open:\n") + prepared.getAbsolutePath());
                            }
                        },
                        () -> showPage("wizard")});
            } else {
                Button next = button(L.t("PRÓXIMO: Ajustar opções", "NEXT: Adjust options"), true);
                next.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
                next.setOnClickListener(v -> {
                    wizardDone = true;
                    page = "play";
                    showPage(page);
                });
                LinearLayout.LayoutParams lp = matchWrap(dp(18), 0);
                lp.height = dp(72);
                add(next, lp);
                next.requestFocus();
            }
        }
    }

    private void startPreparation(String outputDir) {
        startPreparation(outputDir, null);
    }

    /** Prepares the game on the device; runs afterSuccess (if any) once it worked. */
    private void startPreparation(String outputDir, Runnable afterSuccess) {
        if (preparing) return;
        String gameDir = settings.str("game_dir");
        if (gameDir.isEmpty()) {
            toast(L.t("Pasta do jogo não configurada", "Game folder not set"));
            return;
        }

        // Show progress dialog
        android.app.ProgressDialog progress = new android.app.ProgressDialog(this);
        progress.setTitle(L.t("Preparando o jogo", "Preparing the game"));
        progress.setMessage(L.t("Lendo eboot.bin e módulos PRX...", "Reading eboot.bin and PRX modules..."));
        progress.setProgressStyle(android.app.ProgressDialog.STYLE_HORIZONTAL);
        progress.setMax(100);
        progress.setCancelable(false);
        progress.show();
        preparing = true;

        // Run preparation in background
        new Thread(() -> {
            StringBuilder error = new StringBuilder();
            int result = prepareGame(gameDir, outputDir, sysModulePaths(), error);

            runOnUiThread(() -> {
                progress.dismiss();
                preparing = false;
                if (result == 0) {
                    toast(L.t("Preparação concluída com sucesso!", "Preparation finished!"));
                    showPage(page);  // refresh current page (play or game)
                    if (afterSuccess != null) afterSuccess.run();
                } else {
                    String msg = error.length() > 0 ? error.toString() : L.t("Erro desconhecido (código ", "Unknown error (code ") + result + ")";
                    new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                            .setTitle(L.t("Falha na preparação", "Preparation failed"))
                            .setMessage(msg)
                            .setPositiveButton("OK", null)
                            .show();
                }
            });
        }).start();
    }

    /**
     * Like the PC port, the player only picks the game folder: as soon as it is set and the
     * image is not prepared yet, the preparation starts by itself.
     */
    private void autoPrepare(Runnable afterSuccess) {
        if (settings.str("game_dir").isEmpty()) return;
        File prepared = settings.preparedDir(this);
        if (new File(prepared, "boot-linked.bin").isFile()) {
            if (afterSuccess != null) afterSuccess.run();
            return;
        }
        startPreparation(prepared.getAbsolutePath(), afterSuccess);
    }


    // ---- updates (Updater) --------------------------------------------------------------------

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleInstallStatus(intent);
    }

    /** The package installer's answer: ask the player to confirm, or say why it failed. */
    /**
     * Why the game's process ended last time, from Android itself (the game cannot log a kill by
     * the low memory killer: SIGKILL). Shown with the last line of the game's memory reader.
     */
    private void reportGameExit() {
        android.content.SharedPreferences seen = getSharedPreferences("sotc_exit", MODE_PRIVATE);
        long last = seen.getLong("last", 0);
        long newest = last;
        android.app.ActivityManager am = getSystemService(android.app.ActivityManager.class);
        if (am == null) return;
        android.app.ApplicationExitInfo found = null;
        for (android.app.ApplicationExitInfo e : am.getHistoricalProcessExitReasons(getPackageName(), 0, 10)) {
            if (e.getTimestamp() <= last || !e.getProcessName().endsWith(":game")) continue;
            newest = Math.max(newest, e.getTimestamp());
            android.util.Log.i(MemWatch.TAG, "game exit: reason " + e.getReason() + " status " + e.getStatus()
                    + " pss " + e.getPss() / 1024 + " MB rss " + e.getRss() / 1024 + " MB: " + e.getDescription());
            if (found == null || e.getTimestamp() > found.getTimestamp()) found = e;
        }
        seen.edit().putLong("last", newest).apply();
        if (found == null) return;
        int r = found.getReason();
        String what;
        if (r == android.app.ApplicationExitInfo.REASON_LOW_MEMORY
                || (r == android.app.ApplicationExitInfo.REASON_SIGNALED && found.getStatus() == 9
                    && found.getDescription() != null && found.getDescription().contains("min watermark"))) {
            what = L.t("O Android fechou o jogo por falta de memória (RAM do aparelho esgotada).",
                    "Android closed the game because the device ran out of memory (RAM).");
        } else if (r == android.app.ApplicationExitInfo.REASON_CRASH || r == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE) {
            what = L.t("O jogo fechou por um erro.", "The game closed because of an error.");
        } else if (r == android.app.ApplicationExitInfo.REASON_ANR) {
            what = L.t("O jogo parou de responder e o Android o fechou.", "The game stopped responding and Android closed it.");
        } else if (r == android.app.ApplicationExitInfo.REASON_SIGNALED) {
            what = L.t("O Android encerrou o jogo (sinal " + found.getStatus() + ").",
                    "Android ended the game (signal " + found.getStatus() + ").");
        } else {
            return;  // closed normally (exit, the user, an update)
        }
        String mem = MemWatch.lastLine(this, MemWatch.FILE);
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(L.t("O jogo fechou", "The game closed"))
                .setMessage(what + "\n\n" + L.t("Memória pouco antes:", "Memory just before:") + "\n"
                        + (mem.isEmpty() ? "?" : mem)
                        + (found.getDescription() != null ? "\n\n" + found.getDescription() : ""))
                .setPositiveButton("OK", null)
                .show();
    }

    private void handleInstallStatus(Intent intent) {
        if (intent == null || !Updater.ACTION_STATUS.equals(intent.getAction())) return;
        int status = intent.getIntExtra(android.content.pm.PackageInstaller.EXTRA_STATUS, -999);
        if (status == android.content.pm.PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent confirm = intent.getParcelableExtra(Intent.EXTRA_INTENT);
            if (confirm != null) startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } else if (status != android.content.pm.PackageInstaller.STATUS_SUCCESS) {
            String msg = intent.getStringExtra(android.content.pm.PackageInstaller.EXTRA_STATUS_MESSAGE);
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle(L.t("Falha na atualização", "Update failed"))
                    .setMessage(msg != null ? msg : String.valueOf(status))
                    .setPositiveButton("OK", null).show();
        }
    }

    private boolean checkingUpdate = false;

    /** Looks for a newer release on GitHub (at start, or manual from the Help page). */
    private void checkUpdates(boolean manual) {
        if (checkingUpdate) return;
        checkingUpdate = true;
        if (manual) toast(L.t("Procurando atualização…", "Checking for updates…"));
        new Thread(() -> {
            Updater.Release r = null;
            String error = null;
            try {
                r = Updater.latest();
            } catch (Exception e) {
                error = e.getMessage() != null ? e.getMessage() : e.toString();
            }
            final Updater.Release release = r;
            final String err = error;
            runOnUiThread(() -> {
                checkingUpdate = false;
                offerUpdate(release, err, manual);
            });
        }).start();
    }

    private void offerUpdate(Updater.Release r, String error, boolean manual) {
        if (isFinishing()) return;
        if (error != null || r == null || r.apkUrl.isEmpty()) {
            if (manual) toast(L.t("Não foi possível procurar atualização: ", "Could not check for updates: ")
                    + (error != null ? error : "?"));
            return;
        }
        if (!Updater.isNewer(r.version, BuildConfigLite.VERSION)) {
            if (manual) toast(String.format(L.t("Você já tem a versão mais recente (v%s).",
                    "You have the latest version (v%s)."), BuildConfigLite.VERSION));
            return;
        }
        if (!manual && r.version.equals(settings.str("skip_version"))) return;
        String notes = Updater.shortNotes(r.notes);
        String msg = String.format(L.t("Há uma versão nova: v%1$s (você tem v%2$s).",
                "A new version is available: v%1$s (you have v%2$s)."), r.version, BuildConfigLite.VERSION)
                + (notes.isEmpty() ? "" : "\n\n" + notes) + "\n\n"
                + L.t("Baixar e instalar agora? Seus saves e ajustes são mantidos.",
                "Download and install now? Your saves and settings are kept.");
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(L.t("Atualização disponível", "Update available"))
                .setMessage(msg)
                .setPositiveButton(L.t("Atualizar", "Update"), (d, w) -> installUpdate(r))
                .setNegativeButton(L.t("Agora não", "Not now"), (d, w) -> settings.put("skip_version", r.version))
                .show();
    }

    private void installUpdate(Updater.Release r) {
        if (!getPackageManager().canRequestPackageInstalls()) {
            toast(L.t("Permita que este app instale apps e toque em Atualizar de novo.",
                    "Allow this app to install apps, then tap Update again."));
            startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + getPackageName())));
            return;
        }
        android.app.ProgressDialog progress = new android.app.ProgressDialog(this);
        progress.setTitle(L.t("Baixando a atualização", "Downloading the update"));
        progress.setMessage("v" + r.version);
        progress.setProgressStyle(android.app.ProgressDialog.STYLE_HORIZONTAL);
        progress.setMax(100);
        progress.setCancelable(false);
        progress.show();
        File apk = new File(getExternalCacheDir() != null ? getExternalCacheDir() : getCacheDir(), "update.apk");
        new Thread(() -> {
            String error = null;
            try {
                Updater.download(r, apk, (done, total) -> {
                    if (total > 0) runOnUiThread(() -> progress.setProgress((int) (done * 100 / total)));
                });
            } catch (Exception e) {
                error = e.getMessage() != null ? e.getMessage() : e.toString();
            }
            final String err = error;
            runOnUiThread(() -> {
                progress.dismiss();
                String fail = err;
                if (fail == null) {
                    try {
                        Updater.install(this, apk);
                        return;
                    } catch (Exception e) {
                        fail = String.valueOf(e.getMessage());
                    }
                }
                new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                        .setTitle(L.t("Falha na atualização", "Update failed"))
                        .setMessage(fail).setPositiveButton("OK", null).show();
            });
        }).start();
    }

    // ---- game ---------------------------------------------------------------------------------

    private void startGame() {
        // The in-game menu (the quick drawer) changes this file while the game runs; the launcher
        // reads it back when the game closes.
        settings.importMenuSettings(this);  // a menu change not yet read (autostart)
        settings.exportMenuSettings(this);
        Intent i = new Intent(this, SotcActivity.class);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        startActivity(i);
    }

    private File gameDir() {
        String g = settings.str("game_dir");
        return g.isEmpty() ? null : new File(g);
    }

    /**
     * The user's own firmware modules (libSceUlt.sprx, libSceNgs2.sprx) for the audio stack,
     * copied from their own PS4. Never shipped: the app only links what the user provides.
     */
    private String[] sysModulePaths() {
        String dir = settings.str("sys_modules_dir");
        if (dir.isEmpty()) return new String[0];
        String[] names = {"libSceUlt.sprx", "libSceNgs2.sprx"};
        java.util.List<String> found = new java.util.ArrayList<>();
        for (String n : names) {
            File f = new File(dir, n);
            if (f.isFile()) found.add(f.getAbsolutePath());
        }
        return found.toArray(new String[0]);
    }

    private String gameDescription(File game) {
        String id = GameLocator.titleId(game);
        String region = "CUSA08809".equals(id) ? L.t("Europa 1.01", "Europe 1.01") : "CUSA08034".equals(id) ? L.t("EUA 1.00", "USA 1.00") : L.t("versão desconhecida", "unknown version");
        boolean patch = new File(game.getParentFile(), game.getName() + "-patch").isDirectory();
        return (id.isEmpty() ? "?" : id) + " · " + region + (patch ? L.t(" · com atualização", " · with update") : "");
    }

    private String driverTitle() {
        String d = settings.str("driver");
        if (d.equals("system")) return L.t("driver do sistema (Qualcomm)", "system driver (Qualcomm)");
        for (DriverInstaller.Entry e : DriverInstaller.discover(this)) if (e.value.equals(d)) return e.title;
        return d.replaceFirst("^(bundled|file):", "");
    }

    private static String playModeHint(String mode) {
        switch (mode) {
            case "normal": return L.t("Como no PS4: 30 FPS, texturas altas, grama e sombras do console, sem o modo Pro.", "As on PS4: 30 FPS, high textures, the console's grass and shadows, no Pro mode.");
            case "pro": return L.t("Modo PS4 Pro a 30 FPS com texturas altas e filtro 16x.", "PS4 Pro mode at 30 FPS with high textures and 16x filtering.");
            case "extreme": return L.t("Modo Pro a 60 FPS e texturas máximas. Pesado para o Odin 3.", "Pro mode at 60 FPS and max textures. Heavy for the Odin 3.");
            default: return L.t("Os ajustes das outras páginas ficam como você deixar.", "The settings on the other pages stay as you set them.");
        }
    }

    private void showLastLog() {
        File ext = getExternalFilesDir(null);
        StringBuilder s = new StringBuilder();
        for (String name : new String[]{"m3-report.txt", "user/last_run.log"}) {
            File f = new File(ext, name);
            if (!f.isFile()) continue;
            try {
                String t = new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
                if (t.length() > 12000) t = "…\n" + t.substring(t.length() - 12000);
                s.append("== ").append(name).append(" ==\n").append(t).append("\n\n");
            } catch (Exception ignored) {
            }
        }
        TextView tv = text(s.length() > 0 ? s.toString() : L.t("Nenhuma sessão ainda.", "No session yet."), 12, TEXT);
        tv.setTypeface(Typeface.MONOSPACE);
        tv.setTextIsSelectable(true);
        ScrollView sv = new ScrollView(this);
        sv.addView(tv);
        sv.setPadding(dp(16), dp(8), dp(16), dp(8));
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(L.t("Última sessão", "Last session")).setView(sv).setPositiveButton(L.t("Fechar", "Close"), null).show();
    }

    // ---- pickers ------------------------------------------------------------------------------

    private void pickFolder(int request) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        startActivityForResult(i, request);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if (request == REQ_DRIVER) {
            String name = uri.getLastPathSegment() != null ? new File(uri.getLastPathSegment()).getName() : "driver.zip";
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                String value = DriverInstaller.importPackage(this, in, name);
                settings.put("driver", value);
                toast(L.t("Driver importado", "Driver imported"));
            } catch (Exception e) {
                toast(L.t("Não deu para importar: ", "Could not import: ") + e.getMessage());
            }
            showPage("driver");
            return;
        }
        String path = treeUriToPath(uri);
        if (path == null) {
            toast(L.t("Escolha uma pasta do armazenamento interno ou do cartão SD", "Pick a folder on the internal storage or the SD card"));
            return;
        }
        if (request == REQ_GAME_DIR) {
            File f = new File(path);
            if (!new File(f, "eboot.bin").isFile()) {
                // The folder above the dump: take the CUSA folder inside it.
                File inside = GameLocator.findIn(f);
                if (inside != null) f = inside;
            }
            if (!new File(f, "eboot.bin").isFile()) toast(L.t("Essa pasta não tem eboot.bin", "That folder has no eboot.bin"));
            else {
                settings.put("game_dir", f.getAbsolutePath());
                wizardDone = true; // game_dir is now set, move to step 2
            }
            showPage(wizardDone ? "game" : "wizard");
            autoPrepare(null);
        } else if (request == REQ_PREPARED_DIR) {
            if (!new File(path, "boot-linked.bin").isFile()) toast(L.t("Essa pasta não tem boot-linked.bin", "That folder has no boot-linked.bin"));
            else {
                settings.put("prepared_dir", path);
                wizardDone = true; // both set, wizard complete
            }
            showPage(wizardDone ? "game" : "wizard");
        } else if (request == REQ_SYS_MODULES) {
            settings.put("sys_modules_dir", path);
            showPage("game");
        }
    }

    /** content://…/tree/primary:Folder or …/tree/4A21-0000:Folder → /storage/… path. */
    static String treeUriToPath(Uri tree) {
        try {
            String id = DocumentsContract.getTreeDocumentId(tree);
            int colon = id.indexOf(':');
            if (colon < 0) return null;
            String volume = id.substring(0, colon), rel = id.substring(colon + 1);
            String base = volume.equalsIgnoreCase("primary") ? Environment.getExternalStorageDirectory().getAbsolutePath()
                    : "/storage/" + volume;
            return rel.isEmpty() ? base : base + "/" + rel;
        } catch (Exception e) {
            return null;
        }
    }

    // ---- widgets ------------------------------------------------------------------------------

    private interface Pick { void on(String value); }

    /** The card the next widgets go into (null: a new untitled one is opened). */
    private LinearLayout card;
    private static final int CARD_LINE = 0xFF2A3440;

    /** Ends the current card: what follows goes straight on the page (or in a new card). */
    private void endCard() {
        card = null;
    }

    /** A rounded card with an optional gold uppercase title, as the Daedalus launcher. */
    private LinearLayout card(String title) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(18), dp(14), dp(18), dp(12));
        GradientDrawable bg = rounded(0x8C171C22, 0);  // see-through: the artwork shows behind
        bg.setCornerRadius(dp(14));
        bg.setStroke(dp(1), CARD_LINE);
        c.setBackground(bg);
        content.addView(c, matchWrap(dp(12), 0));
        if (title != null) {
            TextView t = text(title.toUpperCase(java.util.Locale.ROOT), 16, ACCENT);
            t.setTypeface(Typeface.DEFAULT_BOLD);
            t.setLetterSpacing(0.08f);
            t.setPadding(0, 0, 0, dp(6));
            c.addView(t);
        }
        card = c;
        return c;
    }

    private void add(View v) {
        add(v, matchWrap(0, 0));
    }

    private void add(View v, LinearLayout.LayoutParams lp) {
        if (card == null) card(null);
        card.addView(v, lp);
    }

    /** sotc: the Play page's banner: the artwork, full width, rounded corners (its title is in the art). */
    private void playBanner() {
        endCard();
        android.widget.ImageView banner = new android.widget.ImageView(this);
        banner.setImageResource(R.drawable.launcher_bg);
        // Fill the width, anchored at the top (the title is at the art's top).
        banner.setScaleType(android.widget.ImageView.ScaleType.MATRIX);
        banner.addOnLayoutChangeListener((v, l, t, r, bt, ol, ot, or2, ob) -> {
            android.graphics.drawable.Drawable d = banner.getDrawable();
            if (d == null || d.getIntrinsicWidth() <= 0) return;
            float k = Math.max((float) (r - l) / d.getIntrinsicWidth(), (float) (bt - t) / d.getIntrinsicHeight());
            android.graphics.Matrix m = new android.graphics.Matrix();
            m.setScale(k, k);
            m.postTranslate(((r - l) - d.getIntrinsicWidth() * k) / 2f, 0);
            banner.setImageMatrix(m);
        });
        banner.setClipToOutline(true);
        banner.setOutlineProvider(new android.view.ViewOutlineProvider() {
            @Override
            public void getOutline(View view, android.graphics.Outline outline) {
                outline.setRoundRect(0, 0, view.getWidth(), view.getHeight(), dp(14));
            }
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(230));
        lp.bottomMargin = dp(4);
        content.addView(banner, lp);
    }

    private void heading(String s) {
        endCard();
        TextView t = text(s, 28, ACCENT);
        t.setTypeface(Typeface.SERIF, Typeface.BOLD);
        t.setPadding(0, 0, 0, dp(4));
        content.addView(t);
    }

    private void label(String s) {
        card(s);
    }

    private void value(String s) {
        TextView t = text(s, 17, DIM);
        t.setPadding(0, dp(2), 0, dp(6));
        add(t);
    }

    private void hint(String s) {
        TextView t = text(s, 15, DIM);
        t.setLineSpacing(0, 1.15f);
        t.setPadding(0, dp(2), 0, dp(6));
        add(t);
    }

    private void status(String what, boolean ok, String detail) {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.HORIZONTAL);
        l.setPadding(0, dp(5), 0, dp(5));
        TextView mark = text(ok ? "✔" : "✘", 18, ok ? OK : BAD);
        mark.setPadding(0, 0, dp(12), 0);
        l.addView(mark);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(text(what, 18, TEXT));
        col.addView(text(detail, 15, DIM));
        l.addView(col);
        add(l);
    }

    /** A settings row: the name on the left, the control on the right (Daedalus style). */
    private LinearLayout settingRow(String title) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(4), dp(8), dp(4), dp(8));
        r.setMinimumHeight(dp(56));
        r.setFocusable(true);
        r.setClickable(true);
        r.setBackground(rowBackground());
        TextView t = text(title, 18, TEXT);
        r.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return r;
    }

    private void choice(String title, String[][] options, String current, Pick pick) {
        LinearLayout r = settingRow(title);
        TextView pill = text(Settings.label(options, current) + "  ▾", 17, TEXT);
        pill.setPadding(dp(14), dp(9), dp(14), dp(9));
        GradientDrawable pb = rounded(0xB31F262E, 0);
        pb.setCornerRadius(dp(10));
        pill.setBackground(pb);
        pill.setMaxWidth(dp(330));
        LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        plp.leftMargin = dp(12);
        r.addView(pill, plp);
        r.setOnClickListener(v -> {
            String[] labels = new String[options.length];
            int sel = -1;
            for (int i = 0; i < options.length; ++i) {
                labels[i] = L.tr(options[i][1]);
                if (options[i][0].equals(current)) sel = i;
            }
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle(title)
                    .setSingleChoiceItems(labels, sel, (d, which) -> {
                        d.dismiss();
                        pick.on(options[which][0]);
                        showPage(page);
                    }).show();
        });
        add(r);
    }

    private void toggle(String title, String key) {
        LinearLayout r = settingRow(title);
        Switch s = new Switch(this);
        s.setChecked(settings.bool(key));
        s.setFocusable(false);
        s.setClickable(false);
        int[][] states = {{android.R.attr.state_checked}, {}};
        s.setThumbTintList(new android.content.res.ColorStateList(states, new int[]{ACCENT, 0xFF8A949E}));
        s.setTrackTintList(new android.content.res.ColorStateList(states, new int[]{0xFF6B5A33, 0xFF3A434D}));
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        slp.leftMargin = dp(12);
        r.addView(s, slp);
        r.setOnClickListener(v -> {
            s.setChecked(!s.isChecked());
            settings.put(key, s.isChecked());
        });
        add(r);
    }

    private void text(String title, String key, boolean multiline) {
        TextView t = text(title, 17, TEXT);
        t.setPadding(0, dp(8), 0, dp(6));
        add(t);
        EditText e = new EditText(this);
        e.setText(settings.str(key));
        e.setTextColor(TEXT);
        e.setHintTextColor(DIM);
        e.setBackground(itemBackground(false));
        e.setPadding(dp(12), dp(10), dp(12), dp(10));
        e.setInputType(InputType.TYPE_CLASS_TEXT | (multiline ? InputType.TYPE_TEXT_FLAG_MULTI_LINE : 0)
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        e.setOnFocusChangeListener((v, has) -> { if (!has) settings.put(key, e.getText().toString().trim()); });
        add(e, matchWrap(0, dp(6)));
    }

    private void action(String title, Runnable r) {
        Button b = button(title, false);
        b.setOnClickListener(v -> r.run());
        add(b, matchWrap(dp(6), dp(4)));
    }

    private void row(String[] titles, Runnable[] actions) {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < titles.length; ++i) {
            Button b = button(titles[i], false);
            final Runnable r = actions[i];
            b.setOnClickListener(v -> r.run());
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            if (i > 0) lp.leftMargin = dp(8);
            l.addView(b, lp);
        }
        add(l, matchWrap(dp(6), dp(4)));
    }

    /** A row's background: clear, highlighted when focused (gamepad) or pressed. */
    private StateListDrawable rowBackground() {
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[]{android.R.attr.state_focused}, rounded(FOCUS, ACCENT));
        s.addState(new int[]{android.R.attr.state_pressed}, rounded(FOCUS, 0));
        s.addState(new int[]{}, rounded(0x00000000, 0));
        return s;
    }

    private TextView text(String s, int sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private Button button(String s, boolean primary) {
        Button b = new Button(this);
        b.setText(s);
        b.setTextColor(primary ? 0xFF101418 : TEXT);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        b.setAllCaps(primary);
        b.setPadding(dp(16), dp(12), dp(16), dp(12));
        b.setBackground(itemBackground(primary));
        b.setFocusable(true);
        return b;
    }

    private StateListDrawable itemBackground(boolean primary) {
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[]{android.R.attr.state_focused}, rounded(FOCUS, ACCENT));
        s.addState(new int[]{android.R.attr.state_pressed}, rounded(FOCUS, ACCENT));
        s.addState(new int[]{android.R.attr.state_selected}, rounded(primary ? ACCENT : 0xFF2C3E50, ACCENT));
        s.addState(new int[]{-android.R.attr.state_enabled}, rounded(0xFF2A2F36, 0));
        s.addState(new int[]{}, rounded(primary ? ACCENT : 0xA61F262E, 0));
        return s;
    }

    private GradientDrawable rounded(int fill, int stroke) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(dp(8));
        if (stroke != 0) g.setStroke(dp(2), stroke);
        return g;
    }

    private LinearLayout.LayoutParams matchWrap(int top, int bottom) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = top;
        lp.bottomMargin = bottom;
        return lp;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_LONG).show();
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }
}
