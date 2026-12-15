// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.content.Context;

/**
 * Whether ikernel logs what it does not implement (--log missing: unanswered traps, sysctls,
 * MIG routines, IOKit calls) to ikernel.log, which Share logs carries. Off by default: on the
 * desktop it writes a line for nearly every IOKit call (tens of thousands a minute), which costs
 * the processes that make them. Turn it on to see where a boot stops. Read when the system boots.
 * (A new key: the earlier one was on by default.)
 */
final class DetailedLog {
    private static final String PREFS = "panel";
    private static final String KEY = "detailed_log_v2";

    private DetailedLog() { }

    static boolean on(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY, false);
    }

    static void set(Context c, boolean on) {
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY, on).apply();
    }
}
