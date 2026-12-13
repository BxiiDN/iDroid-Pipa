// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.content.Context;

/**
 * Whether ikernel logs what it does not implement (--log missing: unanswered traps, sysctls,
 * MIG routines, IOKit calls) to ikernel.log, which Share logs carries. On by default while
 * macOS is being brought up on the Xiaomi Pad 6: a boot that stops without a fault says no
 * more than that otherwise. Read when the system boots.
 */
final class DetailedLog {
    private static final String PREFS = "panel";
    private static final String KEY = "detailed_log";

    private DetailedLog() { }

    static boolean on(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY, true);
    }

    static void set(Context c, boolean on) {
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY, on).apply();
    }
}
