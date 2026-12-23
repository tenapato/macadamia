// SPDX-License-Identifier: GPL-3.0-or-later
// When the on-screen buttons show and hide, and what counts as using the controller.
#include "gpu/shim/touch_visibility.h"
#include "runtime/pad_in_use.h"
#include "testing.h"

namespace {

void Automatic() {
    sotc_test::BeginCase("touch controls: automatic");
    TouchVisibility v;
    CHECK(v.Shown());  // the default, before anything was used

    v.Pad(true, false);  // a controller that connects hides nothing by itself
    CHECK(v.Shown());
    CHECK(v.Touch());

    v.Pad(true, true);  // the first report with a button hides them
    CHECK(!v.Shown());
    for (int i = 0; i < 100000; ++i) v.Pad(true, false);  // a long film: time does not bring them back
    CHECK(!v.Shown());

    CHECK(!v.Touch());  // brings them back and presses nothing
    CHECK(v.Shown());
    CHECK(v.Touch());  // the next touch presses
    v.Pad(true, false);
    CHECK(v.Shown());

    v.Pad(true, true);
    CHECK(!v.Shown());
}

void TouchWhileHeld() {
    sotc_test::BeginCase("touch controls: a touch while the controller is held");
    TouchVisibility v;
    v.Pad(true, true);
    CHECK(!v.Touch());
    CHECK(!v.Shown());
    v.Pad(true, false);
    CHECK(!v.Shown());  // that touch is not remembered
    CHECK(!v.Touch());
    CHECK(v.Shown());
}

void Disconnected() {
    sotc_test::BeginCase("touch controls: the controller disconnects");
    TouchVisibility v;
    v.Pad(true, true);
    v.Pad(false, false);
    CHECK(v.Shown());
    CHECK(v.Touch());
    v.Pad(true, false);  // back again, not used yet
    CHECK(v.Shown());
    v.Pad(true, true);
    CHECK(!v.Shown());

    v.Pad(false, true);  // no controller: nothing is held
    CHECK(v.Shown());
    CHECK(v.Touch());
}

void AlwaysAndNever() {
    sotc_test::BeginCase("touch controls: always and never");
    TouchVisibility v;
    v.mode = TouchVisibility::kAlways;
    v.Pad(true, true);
    CHECK(v.Shown());
    CHECK(v.Touch());

    v.mode = TouchVisibility::kNever;
    CHECK(!v.Shown());
    v.Pad(false, false);
    CHECK(!v.Touch());  // the touch goes to the quick menu
    CHECK(!v.Shown());

    v.mode = TouchVisibility::kAutomatic;  // chosen while playing: applies at once
    CHECK(v.Shown());
}

void InUse() {
    sotc_test::BeginCase("touch controls: sticks and triggers in use");
    CHECK(!stick_in_use(0, 0));
    CHECK(!stick_in_use(-6500, 6500));  // a worn stick: 20 % off in both directions
    CHECK(!stick_in_use(STICK_IN_USE, 0));
    CHECK(stick_in_use(STICK_IN_USE + 1, 0));
    CHECK(stick_in_use(0, -STICK_IN_USE - 1));
    CHECK(stick_in_use(8000, -8000));  // diagonal
    CHECK(stick_in_use(-32768, -32768));  // the corner does not overflow

    CHECK(!trigger_in_use(0));
    CHECK(!trigger_in_use(30 * 128 + 127));  // the game does not see L2 yet
    CHECK(trigger_in_use(31 * 128));
    CHECK(trigger_in_use(32767));
}

}  // namespace

void RunTouchControlsTests() {
    Automatic();
    TouchWhileHeld();
    Disconnected();
    AlwaysAndNever();
    InUse();
}
