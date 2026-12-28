#!/usr/bin/env bash
# Builds the Android app's native library and puts it where Gradle looks:
# apps/android/app/build/native/<abi>/. Run it before Gradle, and again after
# changing C++ code (ADR 0031).
#
# Usage: scripts/android-native-libs.sh [host|arm64-v8a|x86_64]...   (default: all)
#   host       this computer, for the JVM tests
#   arm64-v8a  phones
#   x86_64     CI's emulator, debug builds only
# The Android targets need ANDROID_NDK_HOME. BAZEL_FLAGS adds flags to each build.
set -euo pipefail

cd "$(dirname "$0")/.."

target=//apps/android/jni:fastecu_jni
[[ $# -gt 0 ]] || set -- host arm64-v8a x86_64

for abi in "$@"; do
    flags=(--config=release)
    name=libfastecu_jni.so
    case "$abi" in
    host) [[ "$(uname)" != Darwin ]] || name=libfastecu_jni.dylib ;;
    arm64-v8a) flags+=(--config=android) ;;
    x86_64) flags+=(--config=android_x86_64) ;;
    *)
        echo "unknown target: $abi (expected host, arm64-v8a or x86_64)" >&2
        exit 2
        ;;
    esac
    if [[ "$abi" != host ]]; then
        : "${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME to NDK 29.0.14206865}"
    fi
    # shellcheck disable=SC2206 # BAZEL_FLAGS is a list of flags
    flags+=(${BAZEL_FLAGS:-})
    bazel build "${flags[@]}" "$target"
    built="$(bazel cquery "${flags[@]}" --output=files "$target" 2>/dev/null | tail -1)"
    out="apps/android/app/build/native/$abi"
    mkdir -p "$out"
    install -m 755 "$(bazel info execution_root 2>/dev/null)/$built" "$out/$name"
    echo "$out/$name"
done
