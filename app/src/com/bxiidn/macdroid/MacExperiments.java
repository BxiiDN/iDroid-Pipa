// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.content.Context;

/**
 * macOS features that are not yet proven on the Xiaomi Pad 6, each off until turned on in
 * Settings, so that a boot that works stays as it is:
 *
 * - sound: the speaker's driver (guest/audio, built for macOS) in /Library/Audio/Plug-Ins/HAL,
 *   readable by macOS's audio server (GuestFiles). Off: the driver is taken out again.
 * - fast code: ikernel --rewrite-pauth, an arm64e pointer-authentication instruction outside
 *   the shared cache rewritten to its plain form after its first trap, instead of being done in
 *   software every time. With it the boot once looped (the logo, a cursor on black, again).
 *
 * Read when macOS boots: a change takes effect at the next boot.
 */
final class MacExperiments {
    private static final String PREFS = "panel";
    static final String SOUND = "mac_sound";
    static final String FAST_CODE = "mac_rewrite_pauth";

    private MacExperiments() { }

    static boolean on(Context c, String key) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(key, false);
    }

    static void set(Context c, String key, boolean on) {
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(key, on).apply();
    }
}
