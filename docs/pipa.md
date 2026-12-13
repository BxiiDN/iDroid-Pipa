# macDroid (iDroid-Pipa): macOS on the Xiaomi Pad 6

macDroid, this fork of [iDroid](https://github.com/tiann/iDroid) is set up for one device, the Xiaomi
Pad 6 (`pipa`: Snapdragon 870, Kryo 585 = Cortex-A77 + A55, Adreno 650, 8 GB LPDDR5,
256 GB UFS 3.1, 2880×1800 panel), and runs one system on it: macOS on a MacBook Air.

## What differs from upstream

| Area | Upstream | This fork |
| --- | --- | --- |
| Systems | iPhone 14 (iOS 27.2.1), iPad mini, MacBook Air, Apple Watch | MacBook Air (macOS 27.2.1, 26B131) only: the iPhone 14, iPad and Apple Watch firmware entries are removed (`Device.java`) |
| macOS screen | the tablet's shape, at most 2560 pixels wide | the tablet's own panel, up to 2880 wide: 2880×1800 (16:10) on the Pad 6, pixel for pixel (`Device.macPanelGeometry`) |
| Touch on macOS | a trackpad | a trackpad (default), or **direct touch** (Settings → *Direct touch*, experimental): the pointer goes where the finger is (`kernel/iokit.cpp`, `--touch-mode direct`) |
| Kernel floor without PAuth | Linux 5.10 | Linux 4.19, the Pad 6's `msm-4.19` (`Setup.kernelNeeded`) |
| Fileports without `pidfd_getfd` (Linux < 5.6) | reopened through `/proc`: files only | handed over by the sender's own fileport server (SCM_RIGHTS over an abstract Unix socket): sockets too, and the same open file (`kernel/bsd_misc.cpp`) |
| Update check, source link | `tiann/iDroid` | `BxiiDN/iDroid-Pipa` |
| App name, package, icon | iDroid, `dev.idroid.panel`, the robot with the apple | macDroid, `com.bxiidn.macdroid`, macDroid's own icon (`app/res/mipmap-*`, `drawable-nodpi/macdroid_logo.png`); the boot picture is that icon (`BootAnimation.java`) |

## The Pad 6's hardware, as iDroid needs it

| Need | Pad 6 | Notes |
| --- | --- | --- |
| arm64 with LSE atomics | yes (Armv8.2: `atomics`, `lrcpc`) | macOS is compiled for the M1: what the A77 lacks is trapped and done in software (`isa_compat.cpp`): PAuth, JSCVT, RCpc2 (`LDAPUR`/`STLUR`), FlagM/FlagM2, SB, DIT, SHA3, FRINTTS, FHM (`FMLAL`/`FMLSL`) and FCMA (`FCMLA`/`FCADD`), checked against the real instructions under qemu (`tests/isa/run.sh`) |
| Linux kernel | 4.19 | the floor above |
| Memory | 8 GB | Android reports a little less than 8 GB; the guide wants 6 GiB |
| Storage | 256 GB | macOS's download is ~25.6 GB; the whole install wants 65 GB free |
| GPU | Adreno 650 | Qualcomm's driver on the Pad 6 is below metal2vulkan's floor (Vulkan below 1.3); Mesa's Turnip, which the APK carries, draws instead. Turnip gives `storageBuffer8BitAccess` (which the floor needs) only on the a7xx, whose hardware has 8-bit storage access: `gpu/patches/mesa/prepare.sh` emulates it on the a6xx (8-bit SSBO loads as aligned 32-bit loads and shifts, stores as pairs of 32-bit atomics) |
| Screen | 2880×1800, touch | macOS is drawn at 2880×1800, landscape, with the sensor choosing which way round |

## Not tested yet

Nothing of this fork has run on a Pad 6 yet. Upstream's macOS was shown working on a
Snapdragon 8 Elite (kernel 6.6, Adreno 830, its own Vulkan driver). On the Pad 6, these are
still open and need a device's logs (Settings → Share logs) to settle:

- whether macOS's shared cache uses instructions past what the A77 has that the ISA layer
  does not yet do (`fw/isa_census.py` lists them for a firmware);
- the fileport server on 4.19 (Android's seccomp and SELinux policy for the app);
- direct touch: whether macOS's event system takes the absolute (digitizer puck) events;
  if the pointer does not follow the finger, turn *Direct touch* off;
- Turnip on the Adreno 650 at 2880×1800, with the emulated 8-bit storage.

## Building

As upstream: `.github/workflows/apk.yml` builds the APK on GitHub's `xcode-27` runners. On a
fork, GitHub Actions must first be enabled (the repository's *Actions* tab). Without the
`ANDROID_KEYSTORE` secret each build is signed with a key made for the run, so one build does
not install over another; add a key of your own as that secret to keep updates installing.
This fork still uses upstream's package name (`com.bxiidn.macdroid`), app name and icon; before
publishing a release give it a name, icon and package of its own ([TRADEMARKS.md](../TRADEMARKS.md)).
