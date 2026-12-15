// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * The device the app is. This fork (iDroid-Pipa) is built for the Xiaomi Pad 6 (pipa,
 * Snapdragon 870, Adreno 650) and runs only macOS on a MacBook Air: upstream's iPhone 14,
 * iPad mini and Apple Watch firmware are removed. The Mac keeps its firmware, root and logs
 * in files/mac/, as upstream lays it out, so a Mac system prepared by upstream's app moves
 * over unchanged.
 */
enum Device {
    /** MacBook Air (M1, J313AP). Universal macOS 27.2.1 (26B131) IPSW with OS cryptex. */
    MAC("MacBookAir10,1", "MacBook Air", "Mac", "macOS", "27.2.1", "26B131", "mac",
            "https://updates.cdn-apple.com/2026FallFCS/c202a724-db7e-4d56-917b-110aa0226507/"
                    + "UniversalMac_27.2.1_26B131_Restore.ipsw",
            25595954706L,
            new String[] {"Firmware/all_flash/DeviceTree.j313ap.im4p", "141-12293-176.dmg.aea", "141-12228-174.dmg.aea"},
            // The tree inflates to 43208 bytes, the size fwprep checks.
            new long[] {43125L, 2415919104L, 11274289152L},
            new long[] {18_000_000_000L, 6_388_701_698L, 10_000_000L, 10_000_000L, 300_000_000L},
            65_000_000_000L, 16f / 9f, 1920);

    /** The model, as fwprep's `-device` takes it, and what the guide calls the device and its system. */
    final String model, name, kind, system, version, build;
    private final String subdirectory;  // of files/, or null for files/ itself
    final String ipswUrl;
    final long ipswSize;
    /** The IPSW's members the app downloads, the device tree first, with their sizes in the archive. */
    final String[] members;
    final long[] sizes;
    /**
     * FirmwareInstall's weights in step order (system, cryptex, cache, registry, data).
     * The cryptex estimate uses the phone's bytes written, excluding dyld symbols and atlas.
     * Unpacking now includes rebasing. Only the final patches remain in the cache step.
     */
    final long[] installWeights;
    /** Free storage the whole installation needs (Setup.storageNeededWhole). */
    final long storageNeeded;
    /** The panel's shape until the first frame says. */
    final float aspect;
    /** The panel's width in its own pixels, likewise. */
    final int panelWidth;

    Device(String model, String name, String kind, String system, String version, String build, String subdirectory, String ipswUrl,
           long ipswSize, String[] members, long[] sizes, long[] installWeights, long storageNeeded, float aspect, int panelWidth) {
        this.model = model;
        this.name = name;
        this.kind = kind;
        this.system = system;
        this.version = version;
        this.build = build;
        this.subdirectory = subdirectory;
        this.ipswUrl = ipswUrl;
        this.ipswSize = ipswSize;
        this.members = members;
        this.sizes = sizes;
        this.installWeights = installWeights;
        this.storageNeeded = storageNeeded;
        this.aspect = aspect;
        this.panelWidth = panelWidth;
    }

    /** What is downloaded, in all. */
    long downloadTotal() {
        long n = 0;
        for (long s : sizes) n += s;
        return n;
    }

    /**
     * Whether the device's system is iOS, a phone's or an iPad's: with SpringBoard, the apps
     * of the App Store's kind, and room for iDroid's own daemons, which are built for it.
     */
    boolean ios() {
        return false;  // macOS only: no SpringBoard, and iDroid's iOS daemons are not installed
    }

    /** The device tree's file name (the download keeps the base name). */
    String deviceTree() {
        return members[0].substring(members[0].lastIndexOf('/') + 1);
    }

    /** Where this device's root, firmware and logs are. */
    File home(Context c) {
        if (subdirectory == null) return c.getFilesDir();
        File d = new File(c.getFilesDir(), subdirectory);
        d.mkdirs();
        return d;
    }

    /**
     * The devices in the order the guide and Settings list them: the phone, then the others
     * from the nearest to it to the furthest.
     */
    static Device[] listed() {
        return new Device[] {MAC};
    }

    /** Whether this device's firmware is installed (Kernel.hasFirmware, for any device; makes no directory). */
    boolean installed(Context c) {
        File home = subdirectory == null ? c.getFilesDir() : new File(c.getFilesDir(), subdirectory);
        return new File(home, "root/sbin/launchd").exists();
    }

    /** The widest macOS panel: the Xiaomi Pad 6's 2880 pixels. */
    static final int MAC_MAX_WIDTH = 2880;

    /** The MacBook Air's own panel width (upstream's cap). */
    static final int MAC_AIR_WIDTH = 2560;

    /** Preference (in "panel"), before the resolution choice: true full panel, false 2560. */
    static final String MAC_FULL_PANEL = "mac_full_panel";

    /**
     * Preference (in "panel"): the width macOS draws at (Settings → macOS resolution). The tablet
     * shows the picture scaled to its screen. Fewer pixels are less for WindowServer and the GPU
     * to draw on every frame: 1920 (the default) draws less than half of the full panel's 5.2
     * million pixels, 1440 a quarter of them.
     */
    static final String MAC_RESOLUTION = "mac_resolution";
    static final int[] MAC_WIDTHS = {2880, 2560, 1920, 1440};
    static final int MAC_DEFAULT_WIDTH = 1920;

    /** The width chosen for macOS (one of MAC_WIDTHS). */
    static int macWidth(Context c) {
        android.content.SharedPreferences p = c.getSharedPreferences("panel", Context.MODE_PRIVATE);
        int w = p.getInt(MAC_RESOLUTION, 0);
        for (int known : MAC_WIDTHS)
            if (w == known) return w;
        // The switch before it: off was 2560. Otherwise the default.
        if (p.contains(MAC_FULL_PANEL) && !p.getBoolean(MAC_FULL_PANEL, true)) return MAC_AIR_WIDTH;
        return MAC_DEFAULT_WIDTH;
    }

    static void setMacWidth(Context c, int w) {
        c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit().putInt(MAC_RESOLUTION, w).apply();
    }

    /** Landscape display geometry (w, h, ppi) for macOS matching this Android screen's aspect ratio. */
    static int[] macPanelGeometry(Context c) {
        android.util.DisplayMetrics dm = new android.util.DisplayMetrics();
        android.hardware.display.DisplayManager dman = c.getSystemService(android.hardware.display.DisplayManager.class);
        android.view.Display disp = dman != null ? dman.getDisplay(android.view.Display.DEFAULT_DISPLAY) : null;
        if (disp != null) disp.getRealMetrics(dm);
        else dm = c.getResources().getDisplayMetrics();
        int w = Math.max(dm.widthPixels, dm.heightPixels);
        int h = Math.min(dm.widthPixels, dm.heightPixels);
        if (w < 1280 || h < 720) { w = 1920; h = 1080; }
        final int screenW = w;
        // Keep the screen's aspect ratio at the width chosen (Settings → macOS resolution): the
        // Xiaomi Pad 6's own 2880x1800 (16:10) panel pixel for pixel, the MacBook Air's 2560, or
        // 1920 or 1440 for speed; a screen narrower than the choice is drawn at its own width.
        int max = Math.min(MAC_MAX_WIDTH, macWidth(c));
        if (w > max) {
            h = Math.round(h * ((float) max / w));
            w = max;
        }
        w &= ~1;
        h &= ~1;
        int ppi = dm.densityDpi >= 120 && dm.densityDpi <= 1000 ? dm.densityDpi : 416;
        // Below the MacBook Air's width, the same glass in fewer pixels: macOS is told the panel's
        // real size, at the density of the pixels it draws (the 2880 and 2560 widths as before).
        if (max < MAC_AIR_WIDTH && w < screenW) ppi = Math.max(72, Math.round(ppi * ((float) w / screenW)));
        return new int[] {w, h, ppi};
    }

    /**
     * The guide's words are about iOS on an iPhone; for another device they name its system
     * and it instead (styles kept).
     */
    CharSequence words(CharSequence text) {
        if (text == null) return text;
        android.text.SpannableStringBuilder b = new android.text.SpannableStringBuilder(text);
        // The strings name upstream's iPhone 14, iPhone and iOS (its device, kind and system).
        String[][] swaps = {{"iPhone 14", name}, {"iPhone", kind}, {"iOS", system}};
        for (String[] swap : swaps)
            for (int at = 0; (at = b.toString().indexOf(swap[0], at)) >= 0; at += swap[1].length())
                b.replace(at, at + swap[0].length(), swap[1]);
        return b;
    }

    private static volatile Device current;

    private static File choice(Context c) {
        return new File(c.getFilesDir(), "device");
    }

    /** The device the app is now. */
    static Device current(Context c) {
        Device d = current;
        if (d != null) return d;
        // Only the Mac: a choice an upstream build left (files/device) names nothing else here.
        d = MAC;
        current = d;
        return d;
    }

    /** Makes the app this device from now on; through Kernel.switchTo, which ends the one that runs. */
    static void select(Context c, Device d) {
        try {
            Files.write(choice(c).toPath(), d.model.getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            android.util.Log.w("iDroid", "cannot keep the choice of device", e);
            return;
        }
        current = d;
    }
}
