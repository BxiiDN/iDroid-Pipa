// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.app.Activity;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * The logs, for a problem's report: one ZIP archive, shared with what the user picks (the
 * settings' "share the logs", SettingsActivity), through LogProvider. In it: this device and
 * app (SettingsActivity.device), what files/ holds, ikernel's log and those of the GPU's host
 * and the firmware's preparation, the debugging files beside them, this app's logcat and iOS's
 * crash reports. A log is its last LOG_TAIL bytes: ikernel's grows for as long as iOS runs.
 */
final class LogShare {
    private static final long LOG_TAIL = 16L << 20, LOGCAT_TAIL = 4L << 20, CRASH_TAIL = 1L << 20;
    private static final int CRASH_REPORTS = 30;
    private static final String[] LOGS = {"ikernel.log", "gpu-host.log", "gpu-probe.log", "fwprep.log", "fwprep-job.log", "fwprep-registry.log"};
    private static final String[] SETTINGS = {"ikernel.args", "ikernel.run", "gpu-host.args"};
    private static final String[] CRASH_DIRS = {
        "root/private/var/mobile/Library/Logs/CrashReporter", "root/private/var/root/Library/Logs/CrashReporter",
    };

    private LogShare() {}

    /** Writes the archive (on a thread of the caller's: it reads megabytes) and returns it. */
    static File collect(Context c) throws IOException {
        File dir = LogProvider.dir(c);
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("no " + dir);
        File[] old = dir.listFiles();
        if (old != null) for (File f : old) f.delete();  // an archive is shared once

        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
        File zip = new File(dir, "idroid-logs-" + stamp + ".zip");
        File home = Kernel.home(c);
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(zip))) {
            text(out, "device.txt", "Collected " + new Date() + "\n\n" + SettingsActivity.device(c) + "\n" + listing(home));
            // Where each process of the system stands, before its log is read: the host's view
            // of every process of this app's, then each guest thread's call and stack, which
            // ikernel writes to its log on kDumpSignal (SIGPWR, signals.cpp).
            text(out, "processes.txt", processes());
            for (String name : LOGS) tail(out, name, new File(home, name), LOG_TAIL);
            for (String name : SETTINGS) tail(out, name, new File(home, name), LOG_TAIL);
            logcat(out);
            for (String d : CRASH_DIRS) crashReports(out, new File(home, d));
        }
        return zip;
    }

    static void shareSummary(Activity a, String text) {
        Intent send = new Intent(Intent.ACTION_SEND).setType("text/plain")
                .putExtra(Intent.EXTRA_TEXT, text);
        a.startActivity(Intent.createChooser(send, a.getString(R.string.exit_title)));
    }

    /** The share sheet, for an archive collect made. */
    static void share(Activity a, File zip) {
        android.net.Uri uri = LogProvider.uri(zip);
        Intent send = new Intent(Intent.ACTION_SEND)
                .setType("application/zip")
                .putExtra(Intent.EXTRA_STREAM, uri)
                .putExtra(Intent.EXTRA_SUBJECT, zip.getName())
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        send.setClipData(ClipData.newRawUri(zip.getName(), uri));  // the grant reaches the chooser's pick
        Intent chooser = Intent.createChooser(send, a.getString(R.string.settings_logs));
        // Not to iOS: InstallActivity takes ZIP files too.
        chooser.putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS,
                new android.content.ComponentName[] {new android.content.ComponentName(a, InstallActivity.class)});
        a.startActivity(chooser);
    }

    /**
     * What files/ holds, one level down: which debugging files are there, how big things are,
     * and when each file was last written. A log is not always this boot's: gpu-probe.log is
     * written by the first-run guide alone, so after an update it is still the older version's.
     */
    /**
     * This app's processes (the system shows an app only its own in /proc): each one's command
     * line, state and kernel wait, and its threads' too; then kDumpSignal to each of ikernel's,
     * whose threads write what they are in (the guest's call, its stack by image and offset)
     * to ikernel.log, which is read after this. A blocked system shows where it waits.
     */
    private static String processes() {
        StringBuilder s = new StringBuilder();
        int me = android.os.Process.myPid();
        java.util.List<Integer> guests = new java.util.ArrayList<>();
        int threads = 0;
        File[] all = new File("/proc").listFiles();
        if (all == null) return "no /proc\n";
        Arrays.sort(all, (a, b) -> Long.compare(number(a.getName()), number(b.getName())));
        for (File p : all) {
            long pid = number(p.getName());
            if (pid <= 0) continue;
            String cmd = proc(new File(p, "cmdline")).replace('\0', ' ').trim();
            if (cmd.isEmpty()) continue;
            s.append(pid).append(pid == me ? " (this app) " : " ").append(cmd).append('\n');
            String pstat = proc(new File(p, "stat"));
            s.append("  state ").append(field(pstat, 2)).append(" cpu ").append(cpu(pstat))
                    .append(" wchan ").append(proc(new File(p, "wchan"))).append('\n');
            File[] tasks = new File(p, "task").listFiles();
            if (tasks != null) {
                Arrays.sort(tasks, (a, b) -> Long.compare(number(a.getName()), number(b.getName())));
                for (File t : tasks) {
                    threads++;
                    String tstat = proc(new File(t, "stat"));
                    s.append("    ").append(t.getName()).append(' ').append(proc(new File(t, "comm")).trim())
                            .append(" state ").append(field(tstat, 2)).append(" cpu ").append(cpu(tstat))
                            .append(" wchan ").append(proc(new File(t, "wchan")).trim())
                            .append(" syscall ").append(proc(new File(t, "syscall")).trim()).append('\n');
                }
            }
            if (pid != me && cmd.contains("libikernel.so")) guests.add((int) pid);
        }
        for (int pid : guests) {
            try {
                android.system.Os.kill(pid, 30);  // kDumpSignal (SIGPWR)
            } catch (android.system.ErrnoException e) {
                s.append("kill ").append(pid).append(": ").append(e.getMessage()).append('\n');
            }
        }
        // Each process sends it on to its threads one at a time, 20 ms apart: wait for them.
        if (!guests.isEmpty()) android.os.SystemClock.sleep(Math.min(15000, 1000 + 25L * threads));
        s.append(guests.size()).append(" of ikernel's processes asked for their threads (ikernel.log)\n");
        return s.toString();
    }

    private static long number(String name) {
        try {
            return Long.parseLong(name);
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    /** A /proc file's text (its size says 0: read to its end), or "?" where it cannot be read. */
    private static String proc(File f) {
        try (InputStream in = new java.io.FileInputStream(f)) {
            java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            for (int n; (n = in.read(buf)) > 0 && b.size() < 65536; ) b.write(buf, 0, n);
            return b.toString("UTF-8");
        } catch (IOException | RuntimeException e) {
            return "?";
        }
    }

    /** Field `i` (from 0) of a /proc stat line, counted after the command's parentheses. */
    /** The CPU time a process or thread has used, user and system, in clock ticks (1/100 s). */
    private static String cpu(String stat) {
        try {
            return Long.toString(Long.parseLong(field(stat, 13)) + Long.parseLong(field(stat, 14)));
        } catch (NumberFormatException e) {
            return "?";
        }
    }

    private static String field(String stat, int i) {
        int close = stat.lastIndexOf(')');
        if (close < 0) return "?";
        String[] f = stat.substring(close + 1).trim().split(" ");
        return i - 2 >= 0 && i - 2 < f.length ? f[i - 2] : "?";
    }

    private static String listing(File home) {
        StringBuilder s = new StringBuilder("files/:\n");
        File[] files = home.listFiles();
        if (files == null) return s.append("  (cannot list)\n").toString();
        Arrays.sort(files);
        SimpleDateFormat time = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT);
        for (File f : files)
            s.append("  ").append(f.getName()).append(f.isDirectory() ? "/"
                    : "  " + f.length() + " bytes  " + time.format(new Date(f.lastModified()))).append('\n');
        return s.toString();
    }

    private static void text(ZipOutputStream out, String name, String text) throws IOException {
        out.putNextEntry(new ZipEntry(name));
        out.write(text.getBytes("UTF-8"));
        out.closeEntry();
    }

    /** A file's last bytes, with a line that says what was left out. */
    private static void tail(ZipOutputStream out, String name, File f, long max) throws IOException {
        if (!f.isFile()) return;
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            long len = r.length(), from = Math.max(0, len - max);
            out.putNextEntry(new ZipEntry(name));
            if (from > 0) out.write(("[the first " + from + " of " + len + " bytes are left out]\n").getBytes("UTF-8"));
            r.seek(from);
            if (from > 0) while (r.getFilePointer() < len && r.read() != '\n') { }  // from a line's start
            byte[] buf = new byte[64 << 10];
            for (int n; (n = r.read(buf)) > 0; ) out.write(buf, 0, n);
            out.closeEntry();
        } catch (IOException e) {
            out.closeEntry();  // (one unreadable file does not spoil the rest)
        }
    }

    /** This app's own log lines (an app reads no one else's), the last LOGCAT_TAIL bytes of them. */
    private static void logcat(ZipOutputStream out) throws IOException {
        Process p;
        try {
            p = new ProcessBuilder("logcat", "-d", "-v", "threadtime").redirectErrorStream(true).start();
        } catch (IOException e) {
            text(out, "logcat.txt", "logcat did not start: " + e + "\n");
            return;
        }
        // Read it all, keeping the end: a ring of LOGCAT_TAIL bytes.
        byte[] ring = new byte[(int) LOGCAT_TAIL];
        long total = 0;
        try (InputStream in = p.getInputStream()) {
            byte[] buf = new byte[64 << 10];
            for (int n; (n = in.read(buf)) > 0; total += n)
                for (int i = 0; i < n; ) {
                    int at = (int) ((total + i) % ring.length), k = Math.min(n - i, ring.length - at);
                    System.arraycopy(buf, i, ring, at, k);
                    i += k;
                }
        } finally {
            p.destroy();
        }
        out.putNextEntry(new ZipEntry("logcat.txt"));
        if (total <= ring.length) out.write(ring, 0, (int) total);
        else {
            int at = (int) (total % ring.length);
            out.write(ring, at, ring.length - at);
            out.write(ring, 0, at);
        }
        out.closeEntry();
    }

    /** The newest of iOS's crash reports in a directory. */
    private static void crashReports(ZipOutputStream out, File dir) throws IOException {
        File[] files = dir.listFiles(File::isFile);
        if (files == null || files.length == 0) return;
        Arrays.sort(files, (x, y) -> Long.compare(y.lastModified(), x.lastModified()));
        String prefix = "crash/" + dir.getParentFile().getParentFile().getParentFile().getName() + "/";  // mobile/, root/
        for (int i = 0; i < Math.min(files.length, CRASH_REPORTS); i++)
            tail(out, prefix + files[i].getName(), files[i], CRASH_TAIL);
    }
}
