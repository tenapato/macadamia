// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.tenapato.macadamia;

import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

/**
 * The launcher's language, as SotC-PC's launcher: "ui_language" is "" (automatic: the device's
 * language) or pt, en, es, zh, ko, ru. Any other device language is English. The same code goes to the
 * game as SOTC_UI_LANG (the in-game menu and messages).
 */
final class L {
    static final String[][] UI_LANGUAGES = {{"", "Automático / Automatic"}, {"pt", "Português"}, {"en", "English"},
            {"es", "Español"}, {"zh", "简体中文"}, {"ko", "한국어"}, {"ru", "Русский"}};
    private static final String[] OTHER = {"es", "zh", "ko", "ru"};

    private static String lang = "en";

    private L() {}

    /** Sets the language from the setting ("" = the device's). */
    static void set(String setting) {
        if (setting == null || setting.isEmpty()) setting = Locale.getDefault().getLanguage();
        lang = "en";
        if (setting.equals("pt")) lang = "pt";
        for (String c : OTHER) if (setting.equals(c)) lang = c;
    }

    static String code() {
        return lang;
    }

    static boolean pt() {
        return lang.equals("pt");
    }

    /** The text in the launcher's language. */
    static String t(String pt, String en) {
        if (pt()) return pt;
        String o = other(pt);
        return o != null ? o : en;
    }

    /** The es/zh/ko/ru text (LT), or null in Portuguese and English. */
    private static String other(String pt) {
        for (int i = 0; i < OTHER.length; ++i) {
            if (OTHER[i].equals(lang)) {
                String[] v = LT.MAP.get(pt);
                return v != null ? v[i] : null;
            }
        }
        return null;
    }

    /** The labels of the option tables (Settings), written in Portuguese. */
    static String tr(String pt) {
        if (pt()) return pt;
        String o = other(pt);
        if (o != null) return o;
        String en = EN.get(pt);
        return en != null ? en : pt;
    }

    private static final Map<String, String> EN = new HashMap<>();

    static {
        String[][] t = {
                {"Normal (PS4 puro)", "Normal (plain PS4)"}, {"Pro (PS4 Pro + qualidade)", "Pro (PS4 Pro + quality)"},
                {"Extremo (tudo no máximo)", "Extreme (everything maxed)"}, {"Personalizado", "Custom"},
                {"30 FPS (como no PS4)", "30 FPS (as on PS4)"}, {"60 FPS (modo 60 do jogo)", "60 FPS (the game's 60 mode)"},
                {"Ilimitado (acima de 60)", "Unlimited (above 60)"},
                {"Desligada", "Off"}, {"Alta (estável)", "High (stable)"},
                {"Máxima (nítida, experimental no modo Pro)", "Max (sharp, experimental in Pro mode)"},
                {"FSR 1 (nítido)", "FSR 1 (sharp)"}, {"Bilinear (simples)", "Bilinear (simple)"},
                {"Alta", "High"}, {"Média (padrão)", "Medium (default)"}, {"Baixa", "Low"},
                {"1080p (como no PS4)", "1080p (as on PS4)"}, {"720p (recomendado)", "720p (recommended)"},
                {"540p (mais rápido)", "540p (fastest)"},
                {"1920 × 1080 (1080p, tela do Odin 3)", "1920 × 1080 (1080p, Odin 3 screen)"},
                {"Automático (pela RAM do aparelho)", "Automatic (by the device's RAM)"}, {"Econômico (4-6 GB)", "Economy (4-6 GB)"},
                {"Médio (6-9 GB)", "Medium (6-9 GB)"}, {"Padrão (9-12 GB)", "Default (9-12 GB)"}, {"Alto (12 GB+)", "High (12 GB+)"},
                {"Leve (recomendado no Android)", "Light (recommended on Android)"}, {"Completo", "Full"},
                {"FIFO (VSync, padrão)", "FIFO (VSync, default)"}, {"Mailbox (baixa latência)", "Mailbox (low latency)"},
                {"Immediate (pode cortar)", "Immediate (may tear)"},
                {"Automático (o do jogo)", "Automatic (the game's)"}, {"Português", "Portuguese"},
                {"Português (Portugal)", "Portuguese (Portugal)"}, {"Inglês", "English"}, {"Espanhol", "Spanish"},
                {"Francês", "French"}, {"Alemão", "German"}, {"Italiano", "Italian"}, {"Japonês", "Japanese"},
                {"Estéreo (2)", "Stereo (2)"},
                {"Precisas (padrão; o jogo precisa)", "Precise (default; the game needs them)"},
                {"Relaxadas (pode travar)", "Relaxed (may hang)"},
                {"Vinheta (cantos escurecidos)", "Vignette (darkened corners)"}, {"Névoa atmosférica", "Atmospheric fog"},
                {"Oclusão ambiente (SSAO)", "Ambient occlusion (SSAO)"},
                {"Bloom (brilho em volta da luz)", "Bloom (glow around lights)"}, {"Desfoque de profundidade", "Depth of field blur"},
                {"Antisserrilhado temporal (TAA)", "Temporal anti-aliasing (TAA)"},
                {"Driver do sistema (Qualcomm)", "System driver (Qualcomm)"},
                {"o driver Adreno que vem no aparelho", "the Adreno driver that comes with the device"},
        };
        for (String[] p : t) EN.put(p[0], p[1]);
    }
}
