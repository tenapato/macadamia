// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import android.content.Context;
import android.os.SystemClock;
import android.widget.LinearLayout;

/** On a game's page: "Save a report", with the reason when the game stopped by itself. */
final class ReportOffer {
    private static final String PREFS = "report", SEEN = "seen";

    private ReportOffer() {}

    /** The logs are those of the last run, so only the game that was played last gets the offer. */
    static void show(BaseActivity page, LinearLayout holder, String id, String about) {
        holder.removeAllViews();
        long started = Library.started(page, id);
        if (started == 0 || !id.equals(Library.lastPlayed(page))) return;
        offer(page, holder, about, started);
    }

    static void offer(BaseActivity page, LinearLayout holder, String about, long started) {
        holder.addView(page.button("Save a report", false, v -> page.startActivity(ReportActivity.intent(page, about, started, "No crash was recorded. The player reports a problem."))));
        new Thread(() -> {
            // Android writes down the end of a process a moment after this page is back.
            for (int wait : new int[] {0, 500, 1500, 3000}) {
                SystemClock.sleep(wait);
                Report.Stop stop = Report.stop(page, started);
                if (stop == null) continue;
                if (stop.when > page.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getLong(SEEN, 0)) page.runOnUiThread(() -> stopped(page, holder, about, started, stop));
                return;
            }
        }, "why it stopped").start();
    }

    private static void stopped(BaseActivity page, LinearLayout holder, String about, long started, Report.Stop stop) {
        if (page.isFinishing()) return;
        holder.removeAllViews();
        LinearLayout card = page.card(holder, "The game stopped");
        card.addView(page.text(stop.why + " A report helps to find out why.", 15, page.colors.text, false));
        LinearLayout row = page.actions(400);
        row.addView(page.button("Save a report", v -> page.startActivity(ReportActivity.intent(page, about, started, "The game stopped. " + stop.why))));
        row.addView(page.button("Not now", false, v -> {
            page.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putLong(SEEN, stop.when).apply();
            holder.removeAllViews();
        }));
        card.addView(row);
    }
}
