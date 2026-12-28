#!/usr/bin/env bash
# Installs the debug app and its tests on the running emulator and runs them.
# `am instrument` exits 0 even when tests fail, so its report decides.
# The app reads from simulated Colts on this computer: `adb reverse` makes their
# ports local to the emulator. Build them first, with
# `scripts/android-native-libs.sh host`.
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
simulators=()
trap 'kill "${simulators[@]}" 2>/dev/null || true' EXIT
simulate() { # port, options...
    apps/android/app/build/native/host/colt_simulator --port "$@" >"$out/simulator-$1.txt" 2>&1 &
    simulators+=($!)
    adb reverse "tcp:$1" "tcp:$1"
}
# The ports ReadFlowTest and WriteFlowTest expect.
simulate 29100
simulate 29101 --delay-ms 5
simulate 29102 --disconnect-after 200
simulate 29103 --keep-flash 1
simulate 29104 --keep-flash 1 --disconnect-after-erase 100
simulate 29105 --keep-flash 1 --delay-ms 5

# -g grants the notification permission, whose dialog would cover the app.
adb install -r -t -g "$apks/debug/app-debug.apk"
adb install -r -t "$apks/androidTest/debug/app-debug-androidTest.apk"
adb logcat -c
adb shell am instrument -w -r "$app.test/androidx.test.runner.AndroidJUnitRunner" | tee "$out/report.txt"
adb logcat -d >"$out/logcat.txt"
adb exec-out screencap -p >"$out/screen.png"
grep -qE '^OK \([1-9][0-9]* tests?\)' "$out/report.txt"
