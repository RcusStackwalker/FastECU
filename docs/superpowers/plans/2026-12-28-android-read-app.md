# Android Read-Only App Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** An Android app that reads a Colt ROM through `fastecu_core.h`, tested in CI from the screens down to a simulated ECU.

**Architecture:** Bazel builds one JNI library (core plus a type-converting shim); Gradle builds the Kotlin app around it. The app sees an adapter as a `BytePipe`: USB on a phone, TCP in debug builds. One small server puts either the simulated Colt or, through the existing serial pipe, a real OpenPort behind that TCP port, so CI and the developer's emulator run the same app code.

**Tech Stack:** Kotlin 2.5.0, Jetpack Compose (BOM 2026.12.00), AGP 9.5.3, Gradle 9.6.0, JDK 21, NDK 29.0.14206865, C++23, Bazel, JUnit 4.13.2, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-28-android-colt-flasher-design.md`

## Global Constraints

- `minSdk 29`, `compileSdk 37.2`, `targetSdk 37`, application id `io.github.rcusstackwalker.fastecu`.
- The app contains no write path: the shim passes only `FE_OPERATION_READ`, and every prompt kind except `FE_PROMPT_BEGIN` is declined.
- Only `mitsu_ecu_m32r_can` (384 KiB) and `mitsu_ecu_m32r_can_512kb` (512 KiB) are offered.
- No flashing rule or adapter command in Kotlin. The shim converts types only.
- Release APK: `arm64-v8a` only, no `INTERNET` permission, no TCP code.
- `bazel test //...` and desktop builds need no JDK, Android SDK, NDK or Gradle; Android targets are tagged `manual`.
- TCP servers bind `127.0.0.1` only. The emulator reaches them through `adb reverse`, on its own loopback address.
- ROM data in tests is synthetic. ROMs are never logged, shared with the log or backed up (`allowBackup="false"`).
- Kotlin and lint warnings are errors, without suppressions. Tool versions are exact, in one version catalog. GitHub Actions are pinned by commit.
- Hardware runs (Task 7) need the maintainer's go-ahead at that time. `hardware_status` stays `experimental`.

## Review Focus

1. Android kills the app after a read while the file picker is open: the ROM is still there to save on the next launch (Task 4 and Task 5).
2. A 512 KiB read makes thousands of callbacks: the shim must not run out of JNI local references (Task 3).
3. A Kotlin callback throws: the run stops and the exception surfaces, without unwinding through C++ (Task 3).
4. The adapter is unplugged: this must read as a disconnect at once, not as silence. `bulkTransfer` returns -1 for both, so it is not used for reading (Task 6).
5. Saving fails or the picker is dismissed: the ROM is kept and can be saved again (Task 5).

## File Structure

| Path | Responsibility |
| --- | --- |
| `apps/android/jni/fastecu_jni.cpp` | shim: JNI types to `fastecu_core.h` and back |
| `apps/android/app/src/main/kotlin/…/core/` | `FlashCore` interface, `NativeCore` |
| `apps/android/app/src/main/kotlin/…/adapter/` | `BytePipe`, `AdapterSource`, `UsbPipe`, `UsbLink` |
| `apps/android/app/src/main/kotlin/…/run/` | `RunController`, `RunState`, `LastRead`, `ReadService` |
| `apps/android/app/src/main/kotlin/…/ui/` | screens and wording |
| `apps/android/app/src/debug/` | `TcpPipe`, its `AdapterSource`, `INTERNET` permission |
| `apps/wire_server/` | loopback server, `colt_simulator`, `openport_bridge` |
| `scripts/android-native-libs.sh` | builds and copies the JNI libraries for Gradle |
| `scripts/android-apk-check.sh` | release APK rules |

`…` is `io/github/rcusstackwalker/fastecu`.

---

### Task 1: An app that loads the core, tested in CI at every layer

**Files:**
- Create: `docs/adr/0031-use-gradle-for-the-android-app.md` (and its row in `docs/adr/README.md`), `apps/android/jni/{fastecu_jni.cpp,BUILD.bazel}`, `scripts/android-native-libs.sh`, `scripts/android-apk-check.sh`, the Gradle project under `apps/android/` (`settings.gradle.kts`, `build.gradle.kts`, `gradle.properties`, `gradle/libs.versions.toml`, wrapper, `app/build.gradle.kts`, manifest, `MainActivity.kt`, `core/NativeCore.kt`)
- Modify: `MODULE.bazel` (`rules_java`), `bazel/android.bazelrc`, `bazel/platforms/BUILD.bazel` (`android_x86_64`), `scripts/android-cross-compile.sh`, `.github/workflows/pr.yml`, `.bazelignore`, `.gitignore`, `sonar-project.properties`, `docs/tooling.md`
- Test: `app/src/test/…/core/NativeCoreTest.kt`, `app/src/androidTest/…/LaunchTest.kt`

**Interfaces:**
- Produces: library `libfastecu_jni.{so,dylib}`; `NativeCore.apiVersion(): Int`; `NativeCore.API_VERSION = 1`; `scripts/android-native-libs.sh [host|arm64-v8a|x86_64]...` writing to `apps/android/app/build/native/<abi>/`.

- [ ] **Step 1: Write ADR 0031.** Decision: Gradle builds only `apps/android`, never invokes Bazel and never compiles C++; Bazel builds the library first. Alternative rejected: `rules_android`, which would add a second Kotlin and Compose toolchain to maintain in Bazel. Consequence: an explicit script step, and a clear Gradle error naming that script when the library is missing.
- [ ] **Step 2: Write the failing tests**

```kotlin
class NativeCoreTest {
    @Test fun loadsTheCoreItWasBuiltFor() = assertEquals(NativeCore.API_VERSION, NativeCore.apiVersion())
}
```

```kotlin
class LaunchTest {
    @get:Rule val app = createAndroidComposeRule<MainActivity>()
    @Test fun showsTheCoreVersion() { app.onNodeWithText("Core interface 1").assertIsDisplayed() }
}
```

- [ ] **Step 3: Install the missing tools, after asking the maintainer:** command-line tools and NDK 29.0.14206865 into `~/Library/Android/sdk`.
- [ ] **Step 4: Create the Gradle project** with the pinned versions, `distributionSha256Sum` from gradle.org, and `-Xcheck:jni` plus `java.library.path` set to the host library for unit tests. Run `./gradlew testDebugUnitTest`. Expected: `loadsTheCoreItWasBuiltFor` FAILS with `UnsatisfiedLinkError`.
- [ ] **Step 5: Implement the shim** `jint Java_…_NativeCore_apiVersion(JNIEnv *, jclass)` in a `cc_binary` with `linkshared`, tagged `manual`, depending on `//src/core_api:entry_points`. It uses the NDK's `jni.h` for Android and `rules_java`'s for the host. Only `Java_*` is exported, and the Android libraries are aligned for 16 KiB pages. Add `--config=android_x86_64` and set the NDK API level to 29.
- [ ] **Step 6: Run** `scripts/android-native-libs.sh host arm64-v8a x86_64 && (cd apps/android && ./gradlew lint testDebugUnitTest assembleDebug assembleRelease)`. Expected: BUILD SUCCESSFUL. Then `bazel build //...` without `ANDROID_NDK_HOME`. Expected: success, no JDK download.
- [ ] **Step 7: Write `scripts/android-apk-check.sh APK`:** fails if the APK holds a native library outside `lib/arm64-v8a` or one not aligned for 16 KiB pages, requests `INTERNET`, or contains a class named `TcpPipe`. Expected: passes on the release APK and fails on the debug APK.
- [ ] **Step 8: Add two CI jobs.** Both start with a `git diff --name-only` check against the base branch and finish early unless `apps/android`, `apps/wire_server`, `src/core_api`, `src/backend`, `src/algorithms`, `bazel`, `MODULE.bazel` or the Android scripts changed.
  - `Android app (build, unit and JNI tests)`: Step 6's commands plus the APK check. Blocks a merge.
  - `Android app (emulator, advisory)`: enables `/dev/kvm`, then runs the APKs of the first job on an API 36 `x86_64` image through `scripts/android-emulator-tests.sh`. A failure is a workflow warning and a job-summary line, not a failed job, and uploads screenshots and logcat.
- [ ] **Step 9: Pin the same NDK in the existing cross-compile job**, so all Android builds use one version.
- [ ] **Step 10: Exclude `apps/android/**` from Sonar coverage**, because its tests report none to Sonar, and extend `scripts/tests/sonar_scope_test.py` if it checks that list.
- [ ] **Step 11: Commit** `feat(android): build an app that loads the core, tested in CI`, then, with the maintainer's agreement, push and open a draft pull request. Expected: both jobs pass. If the emulator cannot run there, stop and report before Task 2.

---

### Task 2: One server for the simulator and the bridge

**Files:**
- Create: `apps/wire_server/{loopback.h,loopback.cpp,simulated_pipe.h,simulated_pipe.cpp,options.h,colt_simulator.cpp,BUILD.bazel}`, `apps/wire_server/bridge/{openport_bridge.cpp,BUILD.bazel}`
- Modify: `src/core_api/testing/BUILD.bazel` (visibility), `bazel/layers/BUILD.bazel`
- Test: `apps/wire_server/{loopback_test.cpp,simulated_pipe_test.cpp}`

**Interfaces:**
- Consumes: `fastecu::IBytePipe`, `core_api_testing::SimulatedColt`, `QtSerialBytePipe::Open`.
- Produces:
  - `class LoopbackListener { static Result<LoopbackListener> Open(std::uint16_t port); std::uint16_t Port() const; }`, port 0 picks a free one.
  - `Result<Socket> LoopbackListener::Accept()` and `Status Relay(Socket client, IBytePipe&)`: copies both ways until either side closes, on the calling thread. The pipe is read with a 2 ms timeout so a client's request is not held up.
  - `colt_simulator --port N [--delay-ms N] [--disconnect-after N]`: prints `listening on 127.0.0.1:<port>`; each client gets a fresh simulator. `--disconnect-after` counts ECU requests.
  - `openport_bridge --device <port> --listen N`: a client at a time; opens the device per client.
  - Synthetic ROM: byte at address `a` is `(a * 31 + (a >> 8)) & 0xFF`, 512 KiB.

- [ ] **Step 1: Write the failing tests** `CopiesBytesBothWays`, `ClosesTheClientWhenThePipeDisconnects`, `ReturnsWhenTheClientLeaves`, `AcceptsASecondClientAfterTheFirst`, and `ListensOnLoopbackOnly` (`getsockname` gives `127.0.0.1`), using a real socket and `ScriptedBytePipe`.
- [ ] **Step 2: Run** `bazel test //apps/wire_server/...`. Expected: build failure, then each test fails for its own reason against a stub.
- [ ] **Step 3: Implement** with POSIX sockets; targets are incompatible with Windows. Only `openport_bridge.cpp` may include Qt.
- [ ] **Step 4: Run** the tests again. Expected: PASS, also with `--config=asan` for the Qt-free targets.
- [ ] **Step 5: Commit** `feat(tools): serve a simulated Colt or an OpenPort over loopback`

---

### Task 3: Read a ROM from Kotlin

**Files:**
- Create: `core/FlashCore.kt`, `adapter/BytePipe.kt`, `app/src/debug/…/adapter/TcpPipe.kt`
- Modify: `apps/android/jni/fastecu_jni.cpp`, `core/NativeCore.kt`, `app/build.gradle.kts` (simulator path as a system property), `scripts/android-native-libs.sh` (also builds the simulator for `host`)
- Test: `app/src/test/…/core/NativeReadTest.kt`, `app/src/test/…/adapter/TcpPipeTest.kt`

**Interfaces:**
- Consumes: `colt_simulator` from Task 2.
- Produces:

```kotlin
interface BytePipe : Closeable {
    /** Bytes read, 0 on timeout, -1 when disconnected. */
    fun read(buffer: ByteArray, timeoutMs: Int): Int
    /** False unless every byte was accepted. */
    fun write(data: ByteArray, timeoutMs: Int): Boolean
}
enum class ColtRom(val protocolId: String, val sizeKib: Int) {
    KIB_384("mitsu_ecu_m32r_can", 384), KIB_512("mitsu_ecu_m32r_can_512kb", 512) }
data class Progress(val phase: String, val index: Int, val count: Int, val done: Int, val total: Int)
interface ReadHost {
    fun onLog(level: Int, text: String)
    fun onProgress(progress: Progress)
    /** Blocks until answered; true accepts. */
    fun onPrompt(kind: Int, arguments: Map<String, String>): Boolean
}
sealed interface ReadResult {
    class Success(val rom: ByteArray) : ReadResult
    data object Cancelled : ReadResult
    data class Failed(val error: Int, val detail: String) : ReadResult
}
interface FlashCore {
    fun openRun(pipe: BytePipe, host: ReadHost): CoreRun
}
interface CoreRun : Closeable {
    fun read(rom: ColtRom): ReadResult  // blocks
    fun cancel()                        // any thread; harmless after close
}
```

- [ ] **Step 1: Write the failing tests** in `NativeReadTest`, each starting its own simulator on port 0:
  - `ReadsBothSizes`: the ROM equals the synthetic pattern, 512 KiB and 384 KiB.
  - `ReportsProgressAndLog`: progress never falls within a phase; the log names the adapter firmware.
  - `DecliningTheStartSendsNothing`: result is `Cancelled`, as the core reports it.
  - `CancelFromAnotherThreadStopsTheRead`: with `--delay-ms 5`, returns `Cancelled` within 5 s.
  - `CancelBeforeTheReadStopsIt` and `CancelAfterCloseIsHarmless`.
  - `ALostConnectionIsReported`: `--disconnect-after 20` gives `Failed` with `FE_ERROR_DISCONNECTED`.
  - `AnExceptionInACallbackStopsTheRunAndSurfaces`: one test per callback; the same exception object leaves `read`.
  - `RefusesAnotherInterfaceVersion`: `openRun` throws when the versions differ.

  and in `TcpPipeTest`: timeout returns 0, a closed peer returns -1, a write after close returns false.
- [ ] **Step 2: Run** `./gradlew testDebugUnitTest`. Expected: the new tests FAIL.
- [ ] **Step 3: Implement the shim.** `fe_session_create` gets a context holding the `JNIEnv` of the current `read` call. Every callback deletes its local references before returning. After each Java call it checks for an exception: it keeps the first, clears it, calls `fe_cancel`, and rethrows after `fe_run` returns. No C++ exception may leave a `Java_*` function. A lock in Kotlin keeps `cancel` from overlapping `close`.
- [ ] **Step 4: Run** again. Expected: PASS with no `WARNING in native method` or `FATAL ERROR` from `-Xcheck:jni`; the Gradle task fails if either appears.
- [ ] **Step 5: Commit** `feat(android): read a ROM through the C interface`

---

### Task 4: What the screens show, without Android

**Files:**
- Create: `run/{RunState.kt,RunController.kt,LastRead.kt}`
- Test: `app/src/test/…/run/{RunControllerTest.kt,LastReadTest.kt}`

**Interfaces:**
- Consumes: `FlashCore`, `BytePipe` from Task 3.
- Produces:

```kotlin
sealed interface RunState {
    data object Idle : RunState
    data class ConfirmStart(val rom: ColtRom) : RunState
    data class Running(val progress: Progress?, val cancelling: Boolean) : RunState
    data class ReadDone(val sizeKib: Int, val sha256: String, val saved: Boolean) : RunState
    data object Cancelled : RunState
    data class Failed(val error: Int, val detail: String) : RunState
}
class RunController(core: FlashCore, lastRead: LastRead, worker: Executor) {
    val state: StateFlow<RunState>
    val log: StateFlow<List<String>>
    fun start(rom: ColtRom, openPipe: () -> BytePipe): Boolean  // false while a run is active
    fun answerStart(accept: Boolean)
    fun cancel()
    fun rom(): ByteArray?  // behind ReadDone
    fun markSaved()
    fun dismiss()  // back to Idle; ignored while a run is active
}
class LastRead(directory: File) { fun store(rom: ByteArray); fun load(): ByteArray?; fun clear() }
```

- [ ] **Step 1: Write the failing tests** with a fake `FlashCore`:
  - `AReadGoesFromConfirmToDone`, with the SHA-256 of the returned bytes.
  - `DecliningReturnsToIdle`, `CancelAnswersAnOpenPrompt`, `CancelShowsCancellingUntilTheCoreReturns`.
  - `AnUnknownPromptIsDeclined` and `TheErasePromptIsDeclined`.
  - `ASecondStartIsRefused`, and `AnUnsavedReadIsNotReplacedByStarting`.
  - `ThePipeIsClosedAfterEveryOutcome`, including an exception and a pipe that fails to open.
  - `AnExceptionBecomesAFailure`.
  - `AnUnsavedReadIsRestored`: a new controller over the same `LastRead` starts in `ReadDone(saved = false)`.
  - `TheLogKeepsTheLastThousandLines`.
  - `LastReadTest.AHalfWrittenFileIsIgnored`: `store` writes a temporary file, then renames it.
- [ ] **Step 2: Run** `./gradlew testDebugUnitTest`. Expected: FAIL.
- [ ] **Step 3: Implement.** The ROM is stored before `ReadDone` is published. `dismiss` on an unsaved read clears it, so the screen must ask first (Task 5).
- [ ] **Step 4: Run** again. Expected: PASS.
- [ ] **Step 5: Commit** `feat(android): track a read from start to saved file`

---

### Task 5: Service, screens and saving

**Files:**
- Create: `run/ReadService.kt`, `adapter/AdapterSource.kt`, `ui/{ReadScreen.kt,Wording.kt}`, `app/src/debug/…/adapter/DebugAdapters.kt`, `app/src/release/…/adapter/DebugAdapters.kt` (empty list)
- Modify: `MainActivity.kt`, `AndroidManifest.xml`
- Test: `app/src/androidTest/…/ReadFlowTest.kt`, `app/src/test/…/ui/WordingTest.kt`

**Interfaces:**
- Consumes: `RunController` from Task 4, `TcpPipe` from Task 3.
- Produces: `interface AdapterSource { val label: String; val ready: StateFlow<Boolean>; fun requestAccess(); fun open(): BytePipe }` and `fun debugAdapters(): List<AdapterSource>`. The debug source's address defaults to `127.0.0.1:29100` and can be edited.

Screen copy:

| State | Text |
| --- | --- |
| `ConfirmStart` | "Turn the ignition on. Keep the phone, adapter and battery connected until the read ends. Reading does not change the ECU." |
| `Failed`, disconnected | "The adapter was disconnected. The ECU was not changed. Reconnect it and read again." |
| `Failed`, other | "The read failed. The ECU was not changed." plus the detail |
| unsaved result closed | "This ROM has not been saved. Discard it?" |

- [ ] **Step 1: Write the failing tests.** `WordingTest` covers every `FE_ERROR_*` value and an unknown one. `ReadFlowTest` drives the screens; the system picker is replaced with Espresso Intents. CI starts three simulators: 29100 normal, 29101 with `--delay-ms 5`, 29102 with `--disconnect-after 200`.
  - `SavesTheRomThatWasRead`: the saved file equals the synthetic pattern.
  - `CancelStopsTheRead`.
  - `ALostConnectionSaysTheEcuWasNotChanged`.
  - `RecreatingTheScreenKeepsTheRun` and `LeavingTheAppKeepsTheRun`.
  - `DismissingThePickerKeepsTheRom` and `AFailedSaveKeepsTheRom`.
- [ ] **Step 2: Run** `./gradlew connectedDebugAndroidTest`. Expected: FAIL.
- [ ] **Step 3: Implement.**
  - `ReadService` is a foreground service of type `connectedDevice` that starts the read on the `RunController` the application holds, shows progress and Cancel in its notification, and holds a partial wake lock for the length of a run. Denied notification permission does not stop a read.
  - Android 14 and newer allow that service type only after a USB permission request or with a listed manifest permission. The debug manifest adds `CHANGE_NETWORK_STATE` for the TCP adapter; release relies on USB.
  - Saving writes through `ACTION_CREATE_DOCUMENT` with mode `wt`, reads the file back and compares it before `markSaved`. The suggested name is `colt-<384|512>k-<yyyyMMdd-HHmm>.bin`.
  - The result screen shows size and SHA-256. "Share log" sends text only.
- [ ] **Step 4: Run** the unit and emulator tests locally and in CI. Expected: PASS, and the APK check still passes on release.
- [ ] **Step 5: Commit** `feat(android): read and save a ROM from the app`

---

### Task 6: OpenPort over USB

**Files:**
- Create: `adapter/{UsbLink.kt,UsbPipe.kt,UsbAdapterSource.kt}`
- Modify: `AndroidManifest.xml` (`android.hardware.usb.host`, required), `MainActivity.kt`
- Test: `app/src/test/…/adapter/{UsbPipeTest.kt,OpenPortInterfacesTest.kt}`

**Interfaces:**
- Consumes: `BytePipe`, `AdapterSource`.
- Produces:

```kotlin
interface UsbLink : Closeable {
    /** Blocks until data arrives; null once the device is gone or closed. */
    fun receive(): ByteArray?
    /** Bytes accepted, or -1. */
    fun send(data: ByteArray, offset: Int, length: Int, timeoutMs: Int): Int
}
class UsbPipe(link: UsbLink) : BytePipe
data class InterfaceInfo(val id: Int, val usbClass: Int, val bulkIn: Boolean, val bulkOut: Boolean)
/** Control and data interface ids, or null if this is not an OpenPort. */
fun openPortInterfaces(vendor: Int, product: Int, interfaces: List<InterfaceInfo>): Pair<Int, Int>?
```

- [ ] **Step 1: Write the failing tests** with a fake `UsbLink`:
  - `ReadWaitsNoLongerThanItsTimeout`; `ReadReturnsLeftoverBytesFirst` (a 512-byte packet into a 100-byte buffer loses nothing).
  - `UnpluggingEndsAWaitingRead`: -1 within 100 ms, after bytes already received are delivered.
  - `WriteContinuesAfterAPartialSend`, `WriteGivesUpAtItsDeadline`.
  - `CloseEndsTheReaderThread`.
  - `openPortInterfaces` finds 0 and 1 for `0x0403`/`0xCC4D` with classes 2 and 10, and returns null for another product or a missing bulk endpoint.
- [ ] **Step 2: Run** `./gradlew testDebugUnitTest`. Expected: FAIL.
- [ ] **Step 3: Implement.**
  - One reader thread keeps a `UsbRequest` queued and fills a queue that `read` drains. Short `bulkTransfer` reads can lose data and cannot tell a timeout from an unplug.
  - Opening claims both interfaces, then sends the CDC requests `SET_LINE_CODING` (115200 8N1) and `SET_CONTROL_LINE_STATE` (DTR and RTS). Whether the OpenPort needs them is confirmed in Task 7.
  - A detach broadcast closes the link. The permission `PendingIntent` is mutable and names this package, because Android adds the result to it.
- [ ] **Step 4: Run** again, with lint. Expected: PASS.
- [ ] **Step 5: Commit** `feat(android): connect to an OpenPort over USB`

---

### Task 7: Real reads, evidence and documentation

**Files:**
- Create: `docs/checklists/android-colt-read-checklist.md`
- Modify: `docs/checklists/colt_czt_47110032_can_bench_checklist.md`, the spec (USB findings, step 3 status), `docs/README.md`, `docs/tooling.md` (running the simulator, bridge and emulator)

- [ ] **Step 1: Write the checklist** with a result column: the runs below, phone model, Android version, app commit, SHA-256.
- [ ] **Step 2: Emulator and bridge, with the maintainer's go-ahead.** Read 512 KiB from the spare 47110032 ECU. Expected: the saved file's SHA-256 equals the stock dump already recorded in the Colt checklist (`c52e83d1…315b`). This passes no gate: it does not exercise USB.
- [ ] **Step 3: Phone, run by the maintainer.** Each row must pass:
  - permission denied, then granted;
  - 512 KiB read with the screen locked for at least 5 minutes, same SHA-256;
  - 384 KiB read equal to the first 384 KiB of that file;
  - unplug during a read, reconnect, read again;
  - cancel, then read again.
- [ ] **Step 4: Record the runs.** The spec's step 3 becomes "Passed" only when every row in Step 3 has evidence. Without a phone it stays "emulator only".
- [ ] **Step 5: Run every gate:** `bazel test --config=release //...`, ASan and clang-tidy on the changed C++ targets, `scripts/android-cross-compile.sh`, Step 6 of Task 1, `connectedDebugAndroidTest`, `prek run --all-files`. Expected: all pass.
- [ ] **Step 6: Commit** `docs(android): record the first reads from the app`
