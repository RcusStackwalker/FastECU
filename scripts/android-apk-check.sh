#!/usr/bin/env bash
# What a release APK may contain: 64-bit ARM code only, aligned for 16 KiB pages,
# and no way to reach a network. Debug builds break these rules on purpose, to
# reach an adapter over TCP from an emulator (ADR 0031).
#
# Usage: scripts/android-apk-check.sh <apk>     Needs ANDROID_HOME.
set -euo pipefail

apk="${1:?usage: $0 <apk>}"
: "${ANDROID_HOME:?set ANDROID_HOME to an Android SDK}"

tools="$(find "$ANDROID_HOME/build-tools" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -1)"
analyzer="$ANDROID_HOME/cmdline-tools/latest/bin/apkanalyzer"
status=0
fail() {
    echo "FAIL: $*" >&2
    status=1
}

files="$(unzip -Z1 "$apk")"
libraries="$(grep -E '^lib/' <<<"$files" || true)"
[[ "$libraries" == *"lib/arm64-v8a/libfastecu_jni.so"* ]] || fail "no arm64-v8a core library"
other="$(grep -v '^lib/arm64-v8a/' <<<"$libraries" || true)"
[[ -z "$other" ]] || fail "native code for other processors: $other"

"$tools/zipalign" -c -P 16 4 "$apk" >/dev/null || fail "libraries are not aligned to 16 KiB in the APK"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
unzip -q "$apk" 'lib/*' -d "$work"
python3 - "$work" <<'EOF' || fail "a library has segments aligned below 16 KiB"
import pathlib, struct, sys

bad = 0
for path in sorted(pathlib.Path(sys.argv[1]).glob("lib/arm64-v8a/*.so")):
    elf = path.read_bytes()
    start, = struct.unpack_from("<Q", elf, 32)
    size, count = struct.unpack_from("<HH", elf, 54)
    for at in range(start, start + size * count, size):
        kind, = struct.unpack_from("<I", elf, at)
        align, = struct.unpack_from("<Q", elf, at + 48)
        if kind == 1 and align < 16384:
            print(f"{path.name}: load segment aligned to {align}", file=sys.stderr)
            bad = 1
sys.exit(bad)
EOF

permissions="$("$analyzer" manifest permissions "$apk")"
grep -qx 'android.permission.INTERNET' <<<"$permissions" && fail "requests INTERNET"
packages="$("$analyzer" dex packages --defined-only "$apk")"
grep -q 'TcpPipe' <<<"$packages" && fail "contains TcpPipe"

[[ $status -ne 0 ]] || echo "OK: $apk"
exit $status
