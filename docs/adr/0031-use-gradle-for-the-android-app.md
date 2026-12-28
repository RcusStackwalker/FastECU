# ADR 0031: Gradle Builds the Android App

## Status

Accepted. An exception to [ADR 0001](0001-adopt-bazel-as-target-graph.md) and
[ADR 0007](0007-use-bazel-as-ci-source-of-truth.md), limited to `apps/android`.

## Context

The Android app is Kotlin and Jetpack Compose over the C interface in
`src/core_api`. The Android plugin, the Compose compiler, lint, resources and
Android Studio are developed together, for Gradle. All C++ already builds with
Bazel, also for Android.

## Decision

- Bazel builds one library holding the core and the JNI shim,
  `//apps/android/jni:fastecu_jni`.
  [`scripts/android-native-libs.sh`](../../scripts/android-native-libs.sh) builds
  it per target and copies it to where Gradle looks.
- Gradle builds everything else under `apps/android`. It compiles no C++ and never
  starts Bazel. When the library is missing, it fails and names the script.
- The library target is `manual`. `bazel build //...` and desktop builds need no
  JDK, Android SDK, NDK or Gradle.
- Tool and library versions are exact, in `gradle/libs.versions.toml` and
  `app/build.gradle.kts`. The Gradle distribution is pinned by checksum.
- CI's emulator is x86_64, so debug builds carry that library too. Release builds
  are `arm64-v8a` only, checked by
  [`scripts/android-apk-check.sh`](../../scripts/android-apk-check.sh).

## Alternatives

- `rules_android` with `rules_kotlin`: one build graph, but this project would
  maintain the Compose, lint and resource setup that Gradle provides, and Android
  Studio support would be weaker.
- Gradle calling Bazel: one command, but Gradle would have to track Bazel's inputs,
  and a stale library could go unnoticed.
- Gradle's CMake support: a second build of all C++ code.

## Consequences

After changing C++ code, run the script before Gradle. CI always does both. Kotlin
code is checked by its compiler and Android lint, not by clang-tidy, and reports no
coverage to SonarCloud.
