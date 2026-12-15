#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds the guest audio driver (guest/audio: a CoreAudio server plug-in, arm64e, iOS SDK)
# into build/guest-audio/iDroidAudio.driver, the bundle as it goes into the root's
# /Library/Audio/Plug-Ins/HAL (scripts/install-audio.sh puts it there).
set -e
cd "$(dirname "$0")/.."
O=build/guest-audio/iDroidAudio.driver
rm -rf "$O" && mkdir -p "$O"
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -g -Wall -Wno-unused-parameter -bundle \
  -framework CoreFoundation -framework CoreAudio -lobjc guest/audio/idroid_audio.c -o "$O/iDroidAudio"
rm -rf "$O/iDroidAudio.dSYM"
# dyld loads nothing unsigned; any signature does (ad hoc, in the binary).
codesign -f -s - "$O/iDroidAudio" 2>/dev/null
cp guest/audio/Info.plist "$O/Info.plist"
ls -l "$O"

# The same driver for macOS (macDroid): a bundle as macOS has them (Contents/MacOS), for
# /Library/Audio/Plug-Ins/HAL, where coreaudiod finds third-party drivers. Not fatal: without
# it macOS has no sound device, and nothing else changes.
M=build/guest-audio-mac/iDroidAudio.driver
rm -rf "$M" && mkdir -p "$M/Contents/MacOS"
if xcrun -sdk macosx clang -arch arm64e -mmacosx-version-min=26.0 -O1 -g -Wall -Wno-unused-parameter -bundle \
    -framework CoreFoundation -framework CoreAudio -lobjc guest/audio/idroid_audio.c -o "$M/Contents/MacOS/iDroidAudio"; then
  rm -rf "$M/Contents/MacOS/iDroidAudio.dSYM"
  codesign -f -s - "$M/Contents/MacOS/iDroidAudio" 2>/dev/null || true
  sed -e 's|<string>iPhoneOS</string>|<string>MacOSX</string>|' \
      -e 's|<key>MinimumOSVersion</key>|<key>LSMinimumSystemVersion</key>|' \
      -e 's|<string>27.0</string>|<string>26.0</string>|' guest/audio/Info.plist > "$M/Contents/Info.plist"
  ls -lR "$M"
else
  echo "build-audio.sh: the macOS driver did not build: macOS will have no sound device"
  rm -rf "$M"
fi
