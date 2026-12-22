// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** The look the app's screens share. Everything that can be pressed can get the focus, for controllers. */
abstract class BaseActivity extends Activity {
    static final int BACK = 0xff1c1512, CARD = 0xff2a201b, TEXT = 0xfff4e9dc, DIM = 0xffb9a797, ACCENT = 0xffe8a854, GOOD = 0xff8fce8b, BAD = 0xffff8a75;

    /** Shows a page that scrolls, clear of the system bars. */
    final void show(View page) {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(BACK);
        scroll.setFillViewport(true);
        scroll.addView(page);
        keepClear(scroll);
        setContentView(scroll);
    }

    static void keepClear(View view) {
        view.setOnApplyWindowInsetsListener((v, insets) -> {
            android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom);
            return WindowInsets.CONSUMED;
        });
    }

    final void showText(String title, String body) {
        ScrollView scroll = new ScrollView(this);
        TextView view = text(body, 13, TEXT, false);
        view.setPadding(dp(24), dp(8), dp(24), dp(8));
        scroll.addView(view);
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle(title).setView(scroll).setPositiveButton("Close", null).show();
    }

    final LinearLayout column() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    final LinearLayout card(LinearLayout page, String title) {
        LinearLayout l = column();
        l.setPadding(dp(20), dp(16), dp(20), dp(16));
        l.setBackground(rounded(CARD));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(16);
        page.addView(l, p);
        l.addView(text(title, 19, ACCENT, true));
        return l;
    }

    final GradientDrawable rounded(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(12));
        return d;
    }

    final TextView text(String s, int sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setLineSpacing(0, 1.15f);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    final Button button(String label, View.OnClickListener action) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(16);
        b.setTextColor(BACK);
        b.setPadding(dp(20), dp(10), dp(20), dp(10));
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {-android.R.attr.state_enabled}, rounded(DIM));
        states.addState(new int[] {android.R.attr.state_focused}, rounded(Color.WHITE));   // seen from a controller
        states.addState(new int[] {}, rounded(ACCENT));
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x40000000), states, null));
        b.setOnClickListener(action);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(12);
        p.rightMargin = dp(12);
        b.setLayoutParams(p);
        return b;
    }

    final int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
