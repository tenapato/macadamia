// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;

import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;

import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 33, qualifiers = "w864dp-h486dp-land")
public class AppearanceTest {
    private Button find(View view, String label) {
        if (view instanceof Button && label.equals(view.getContentDescription())) return (Button) view;
        if (view instanceof ViewGroup group) {
            for (int i = 0; i < group.getChildCount(); i++) {
                Button found = find(group.getChildAt(i), label);
                if (found != null) return found;
            }
        }
        return null;
    }

    @Test
    public void mintByDefaultAndSelectionSurvivesReopeningSettings() {
        Palette[] sequence = {Palette.MINT, Palette.AMBER, Palette.MINT};
        for (int i = 0; i < sequence.length; i++) {
            Palette expected = sequence[i];
            try (var controller = Robolectric.buildActivity(SettingsActivity.class).setup()) {
                SettingsActivity activity = controller.get();
                assertEquals(expected, activity.colors);
                View root = activity.getWindow().getDecorView();
                Button mint = find(root, "Mint"), amber = find(root, "Amber");
                assertNotNull(mint);
                assertNotNull(amber);
                assertEquals(expected == Palette.MINT, mint.isSelected());
                assertEquals(expected == Palette.AMBER, amber.isSelected());
                for (Button choice : new Button[] {mint, amber}) {
                    assertTrue(choice.getWidth() >= activity.dp(48));
                    assertTrue(choice.getHeight() >= activity.dp(48));
                }
                if (i == sequence.length - 1) break;
                Button other = expected == Palette.MINT ? amber : mint;
                other.performClick();
                Shadows.shadowOf(Looper.getMainLooper()).idle();
                assertNotEquals(expected, controller.get().colors);
                assertEquals(controller.get().colors, Palette.read(activity));
            }
        }
    }
}
