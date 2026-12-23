// SPDX-License-Identifier: GPL-3.0-or-later
// When the on-screen buttons are shown (bbport_overlay.cpp draws and reads them). Without other
// includes, so that android/tests can test the rules on the computer.
//
// Automatic: using the controller hides them, touching the screen or losing the controller shows them.
// Time alone does neither: they stay away during a film.
//
// The game's thread reports the controller, the window's thread the touches, and both of them and
// the drawing thread ask Shown(). A report that crosses a touch is put right by the next report.
#pragma once

#include <atomic>

class TouchVisibility {
public:
    enum Mode { kAutomatic, kAlways, kNever };  // the numbers are in touch_controls.txt
    std::atomic<int> mode{kAutomatic};

    // Each time the game reads the controller. used: a button, stick or trigger is held now (pad_in_use.h).
    void Pad(bool connected, bool used) {
        held = connected && used;
        if (!connected) {
            hidden = false;
        } else if (used) {
            hidden = true;
        }
    }

    // A finger goes down. True when it may press a button: the touch that brings the buttons back
    // does not, because the player could not see them. While the controller is held they stay away:
    // a thumb that brushes the screen beside the stick must not bring them back.
    bool Touch() {
        const bool visible = Shown();
        if (!held) {
            hidden = false;
        }
        return visible;
    }

    bool Shown() const {
        return mode == kAlways || (mode == kAutomatic && !hidden);
    }

private:
    std::atomic<bool> held{false}, hidden{false};
};
