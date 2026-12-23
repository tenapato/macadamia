// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.graphics.drawable.RippleDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** The look the app's screens share. Everything that can be pressed can get the focus, for controllers. */
abstract class BaseActivity extends Activity {
    Palette colors;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        loadPalette();
    }

    final void loadPalette() {
        colors = Palette.read(this);
        getWindow().setBackgroundDrawable(new ColorDrawable(colors.background));
    }

    /** Shows a page that scrolls, clear of the system bars. */
    final void show(View page) {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(colors.background);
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

    final AlertDialog.Builder dialog() {
        return new AlertDialog.Builder(this, colors == Palette.MINT ? R.style.MintDialog : R.style.AmberDialog);
    }

    /** Keep the text side dark, even with white cover art. */
    final ImageView backdrop(FrameLayout root) {
        root.setBackgroundColor(colors.background);
        ImageView image = new ImageView(this);
        image.setScaleType(ImageView.ScaleType.CENTER_CROP);
        root.addView(image);
        int clear = colors.background & 0xffffff;
        View shade = new View(this);
        shade.setBackground(new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT,
                new int[] {colors.background, clear | 0xf0000000, clear | 0xd5000000, clear | 0x18000000, clear}));
        root.addView(shade);
        View fade = new View(this);
        fade.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[] {colors.background, clear, clear, colors.background}));
        root.addView(fade);
        return image;
    }

    final void showText(String title, String body) {
        ScrollView scroll = new ScrollView(this);
        TextView view = text(body, 13, colors.text, false);
        view.setPadding(dp(24), dp(8), dp(24), dp(8));
        scroll.addView(view);
        dialog().setTitle(title).setView(scroll).setPositiveButton("Close", null).show();
    }

    final LinearLayout column() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    final LinearLayout card(LinearLayout page, String title) {
        LinearLayout l = column();
        l.setPadding(dp(20), dp(16), dp(20), dp(16));
        l.setBackground(rounded(colors.surface));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(16);
        page.addView(l, p);
        l.addView(text(title, 19, colors.accent, true));
        return l;
    }

    final GradientDrawable rounded(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(8));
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

    /** The inset keeps the focus ring visible at scrolling edges. */
    final void focusRing(View view) {
        view.setDefaultFocusHighlightEnabled(false);
        StateListDrawable outline = new StateListDrawable();
        GradientDrawable ring = rounded(0);
        ring.setStroke(dp(3), colors.accent);
        GradientDrawable gap = rounded(0);
        gap.setStroke(dp(6), colors.background);
        outline.addState(new int[] {android.R.attr.state_focused, android.R.attr.state_enabled},
                new LayerDrawable(new Drawable[] {gap, ring}));
        view.setForeground(outline);
    }

    final Button button(String label, View.OnClickListener action) {
        return button(label, true, action);
    }

    final Button button(String label, boolean primary, View.OnClickListener action) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setSingleLine(false);
        b.setTextSize(16);
        b.setMinHeight(dp(48));
        b.setMinimumHeight(dp(48));
        b.setTextColor(new ColorStateList(new int[][] {{-android.R.attr.state_enabled}, {}},
                new int[] {colors.secondary, primary ? colors.onAccent : colors.text}));
        b.setPadding(dp(18), dp(12), dp(18), dp(12));
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {-android.R.attr.state_enabled}, rounded(colors.surface));
        states.addState(new int[] {}, rounded(primary ? colors.accent : colors.surface));
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x40000000), states, null));
        focusRing(b);
        b.setOnClickListener(action);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(12);
        p.rightMargin = dp(12);
        b.setLayoutParams(p);
        return b;
    }

    /** Stack actions when the available width or font scale makes a single row too tight. */
    final LinearLayout actions(int minimumWidth) {
        LinearLayout row = new LinearLayout(this);
        row.setBaselineAligned(false);
        android.content.res.Configuration c = getResources().getConfiguration();
        if (c.screenWidthDp < minimumWidth * c.fontScale) row.setOrientation(LinearLayout.VERTICAL);
        return row;
    }

    final int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
