// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.content.Context;

/**
 * How a finger on the tablet's glass reaches macOS (ikernel's --touch-mode):
 *
 * - trackpad (the default, as upstream): the glass is a laptop's trackpad. One finger moves
 *   the pointer from where it is, a tap clicks, tap then hold drags, two fingers scroll, a
 *   two-finger tap is a right click.
 * - direct (experimental): the pointer goes where the finger is, as on a touchscreen. A touch
 *   presses the left button there, a move drags, lifting releases; two fingers scroll, and a
 *   two-finger tap is a right click. ikernel sends these as an absolute pointing device's
 *   events (a digitizer "puck", as a tablet or a virtual machine's absolute mouse reports).
 *   Not yet seen on a device: where macOS does not take them, switch back to trackpad.
 *
 * Read when macOS boots: a change takes effect at the next boot.
 */
final class MacTouch {
    private static final String PREFS = "panel";
    private static final String KEY = "mac_touch_direct";

    private MacTouch() { }

    static boolean direct(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY, false);
    }

    static void setDirect(Context c, boolean on) {
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY, on).apply();
    }
}
