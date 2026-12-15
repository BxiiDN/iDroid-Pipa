// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.content.Context;

/**
 * macOS features that are not yet proven on the Xiaomi Pad 6, each off until turned on in
 * Settings, so that a boot that works stays as it is:
 *
 * - sound: the speaker's driver (guest/audio, built for macOS) in /Library/Audio/Plug-Ins/HAL,
 *   readable by macOS's audio server (GuestFiles). Off: the driver is taken out again.
 * - fast code: ikernel --plain-load, the arm64e pointer-authentication instructions of dyld,
 *   the programs and the libraries and bundles mapped from files made plain as they are loaded,
 *   before they run, instead of being done in software every time. (The earlier way, rewriting
 *   them while they ran, looped the boot; its setting had its own key, so it is off again.)
 * - fast CoreFoundation: ikernel --plain-pacga, CoreFoundation's object checks (PACGA, the
 *   most done in software: millions in WindowServer) run as plain instructions, with a hash of
 *   both of PACGA's inputs in place of the keyed one. (A first version, part of fast code,
 *   left the modifier out and had a Settings extension spin in libobjc: now on its own.)
 * - Spotlight: fwprep job -spotlight, Spotlight's indexer and services left in the job cache
 *   (search, and the Storage pane in System Settings). Its first indexing is heavy.
 * - profile: ikernel --profile, where each program spends its CPU time, sampled and written to
 *   the log, for finding what makes macOS slow. Costs a little.
 * - fast messages: ikernel --ipc-spin, the IPC lock and message waits look a few tens of
 *   microseconds before they sleep (a reply, a release often comes that soon).
 * - battery: fwprep registry -battery, the battery service in macOS's registry with the
 *   tablet's level and charger, for the battery in the menu bar.
 *
 * Read when macOS boots: a change takes effect at the next boot.
 */
final class MacExperiments {
    private static final String PREFS = "panel";
    static final String SOUND = "mac_sound";
    static final String FAST_CODE = "mac_plain_load";
    static final String FAST_CF = "mac_plain_pacga";
    static final String SPOTLIGHT = "mac_spotlight";
    static final String PROFILE = "mac_profile";
    static final String FAST_IPC = "mac_ipc_spin";
    static final String BATTERY = "mac_battery";

    private MacExperiments() { }

    static boolean on(Context c, String key) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(key, false);
    }

    static void set(Context c, String key, boolean on) {
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(key, on).apply();
    }
}
