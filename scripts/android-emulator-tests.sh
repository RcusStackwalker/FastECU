#!/usr/bin/env bash
# Installs the debug app and its tests on the running emulator and runs them.
# `am instrument` exits 0 even when tests fail, so its report decides.
#
# Usage: scripts/android-emulator-tests.sh [output-directory]
# Needs ANDROID_HOME, and ANDROID_SERIAL when several devices are connected.
set -euo pipefail

cd "$(dirname "$0")/.."
: "${ANDROID_HOME:?set ANDROID_HOME to an Android SDK}"

out="${1:-apps/android/app/build/emulator-tests}"
apks=apps/android/app/build/outputs/apk
app=io.github.rcusstackwalker.fastecu
adb() { "$ANDROID_HOME/platform-tools/adb" "$@"; }

mkdir -p "$out"
adb install -r -t "$apks/debug/app-debug.apk"
adb install -r -t "$apks/androidTest/debug/app-debug-androidTest.apk"
adb logcat -c
adb shell am instrument -w -r "$app.test/androidx.test.runner.AndroidJUnitRunner" | tee "$out/report.txt"
adb logcat -d >"$out/logcat.txt"
adb exec-out screencap -p >"$out/screen.png"
grep -qE '^OK \([1-9][0-9]* tests?\)' "$out/report.txt"
