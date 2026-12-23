// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Context;

/** Appearance belongs to the launcher, separate from the exported game settings. */
enum Palette {
    MINT(0xff091719, 0xff172c30, 0xffedfafa, 0xffa8c3c5, 0xff62f1ce, 0xff062723, 0xffffa28f),
    AMBER(0xff1c1512, 0xff30241f, 0xfffff3e2, 0xffc6b3a3, 0xffffb861, 0xff281704, 0xffff9886);

    final int background, surface, text, secondary, accent, onAccent, error;

    Palette(int background, int surface, int text, int secondary, int accent, int onAccent, int error) {
        this.background = background;
        this.surface = surface;
        this.text = text;
        this.secondary = secondary;
        this.accent = accent;
        this.onAccent = onAccent;
        this.error = error;
    }

    static Palette read(Context context) {
        return context.getSharedPreferences("appearance", Context.MODE_PRIVATE).getBoolean("amber", false) ? AMBER : MINT;
    }

    void save(Context context) {
        context.getSharedPreferences("appearance", Context.MODE_PRIVATE).edit().putBoolean("amber", this == AMBER).apply();
    }
}
