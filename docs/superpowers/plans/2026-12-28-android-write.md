# Android Write Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The Android app writes a Colt ROM to a spare ECU, and leads the operator back to a working ECU when a write is interrupted.

**Architecture:** The core and `fastecu_core.h` already write, correct the checksum and ask before erasing; they do not change. This plan opens that path through the JNI shim, `RunController` and the screens. The ROM being written is kept in the app's storage from the moment the erase is accepted until the write succeeds, so that recovery does not depend on the original file or on the app staying alive.

**Tech Stack:** as in the [read plan](2026-12-28-android-read-app.md); no new dependencies.

**Spec:** `docs/superpowers/specs/2026-12-28-android-colt-flasher-design.md`

## Global Constraints

- The Global Constraints of the read plan apply, except the one that forbids a write path.
- Files of exactly 384 KiB use `mitsu_ecu_m32r_can`, exactly 512 KiB `mitsu_ecu_m32r_can_512kb`. Any other size is refused before a run starts. Whether the content is a Colt ROM is the core's decision (`FE_ERROR_INVALID_CONFIG`).
- No checksum, address or ECU rule in Kotlin. The erase prompt's arguments are shown, not interpreted, except `checksum_corrected`.
- Both prompts are shown for a write, `FE_PROMPT_BEGIN` and then `FE_PROMPT_COLT_ERASE`. Neither is ever answered without the operator. Unknown kinds are declined.
- "Erased" means that the app accepted `FE_PROMPT_COLT_ERASE`. From then on every outcome but success is shown as "the ECU needs another write".
- ECU writes in tests go to the simulator only. No test or script in this plan opens a serial device.
- Each write to the real ECU needs the maintainer's go-ahead at that time. `hardware_status` stays `experimental`.

## Review Focus

1. Android ends the app after the erase: the next launch says that the ECU needs a write and offers the same ROM (Tasks 3 and 4).
2. The operator taps Cancel, in the app or the notification, without knowing that the ECU is erased: the app explains and asks first (Task 4).
3. The wrong file is picked: its name, size and SHA-256 are on the erase question, and a corrected checksum is explained as a warning sign for an unmodified ROM (Task 4).
4. The phone's storage is full: the write must not start if the ROM cannot be kept for recovery (Task 3).
5. A read ROM is not saved yet when a write is started: the write is refused, as a new read is (Task 3).

## File Structure

`…` is `apps/android/app/src/main/kotlin/io/github/rcusstackwalker/fastecu`.

| Path | Change |
| --- | --- |
| `apps/wire_server/` | the simulated ECU can keep its flash between connections |
| `apps/android/jni/fastecu_jni.cpp` | `write` beside `read` |
| `…/core/` | `ReadHost` and `ReadResult` become `RunHost` and `RunResult`; `CoreRun.write` |
| `…/run/PendingWrite.kt` | new: the ROM of an unfinished write |
| `…/run/{RunController,RunState}.kt` | jobs, the erase question, unfinished writes |
| `…/run/ReadService.kt` | becomes `RunService.kt` |
| `apps/android/app/src/sharedTest/` | new: made-up ROMs for the JVM and emulator tests |
| `…/ui/` | write flow and wording; `ReadScreen.kt` becomes `RunScreen.kt` |

---

### Task 1: A simulated ECU that remembers a write

**Files:**
- Modify: `apps/wire_server/{simulated_pipe.h,simulated_pipe.cpp,colt_simulator.cpp}`
- Test: `apps/wire_server/simulated_pipe_test.cpp`

**Interfaces:**
- Produces: `colt_simulator --keep-flash 1` (each connection starts with the flash the last one left) and `--disconnect-after-erase REQUESTS` (once per process, this many requests after the first erase).
- Produces: `struct SimulatedEcu { std::vector<std::uint8_t> flash; bool disconnected_after_erase = false; }` with a default constructor making the synthetic ROM; `SimulatedPipe(SimulatedEcu& ecu, const SimulationOptions& options)`, which writes the flash back when it is destroyed.

- [ ] **Step 1: Write the failing tests:** `AnotherConnectionSeesTheFlashOfTheLastOne`, `DisconnectsOnceAfterTheErase` (the second connection completes a full write), `WithoutKeepFlashEveryConnectionStartsFresh`.
- [ ] **Step 2: Run** `bazel test //apps/wire_server/...`. Expected: FAIL.
- [ ] **Step 3: Implement.** `colt_simulator` owns one `SimulatedEcu`, and resets it before each client unless `--keep-flash 1`.
- [ ] **Step 4: Run** again, with `--config=asan` and `bazel run //:clang_tidy -- //apps/wire_server/...`. Expected: PASS, 0 findings.
- [ ] **Step 5: Commit** `test(wire_server): keep the simulated ECU's flash between connections`

---

### Task 2: Writing through the shim

**Files:**
- Modify: `apps/android/jni/fastecu_jni.cpp`, `…/core/{FlashCore,NativeCore,NativeFlashCore}.kt`, callers of the renamed types
- Test: `app/src/testDebug/…/core/NativeWriteTest.kt` (new), `NativeReadTest.kt` (renames)

**Interfaces:**
- Consumes: `--keep-flash`, `--disconnect-after-erase` from Task 1.
- Produces:

```kotlin
sealed interface RunResult {
    class Read(val rom: ByteArray) : RunResult
    data object Written : RunResult
    data object Cancelled : RunResult
    data class Failed(val error: Int, val detail: String) : RunResult
}
interface CoreRun : Closeable {
    fun read(rom: ColtRom): RunResult
    /** [file] is the whole ROM file; the core corrects a copy of it. */
    fun write(rom: ColtRom, file: ByteArray): RunResult
    fun cancel()
    override fun close()
}
// NativeCore
@JvmStatic external fun write(session: Long, protocolId: String, rom: ByteArray): Int
```

- [ ] **Step 1: Write the failing tests** against a simulator with `--keep-flash 1`. `TestRom` makes a 512 KiB ROM that differs from the simulator's in every byte, with `0xC2` at `0x3FFCB`, and can return it with the balance word at `0x3FFC0` set as the ECU needs it (the rule is `Balanced` in `fastecu_core_test.cpp`).
  - `WritesTheRomWithItsChecksumCorrected`: the result is `Written`; a read afterwards returns the simulator's old bytes below `0x8000` and the balanced ROM from there on. The array passed in is unchanged.
  - `TheErasePromptCarriesItsArguments`: `capacity_kib` `512`, `writable_start_hex` `0x8000`, `rom_end_hex` `0x80000`, `checksum_corrected` `yes`, and `no` for the balanced ROM.
  - `DecliningTheEraseLeavesTheFlashAlone`: `Cancelled`, and a read returns the old ROM.
  - `ALostConnectionAfterTheEraseFailsAndASecondWriteSucceeds`: `DISCONNECTED`, then `Written`, then the read matches.
  - `ACancelAfterTheEraseIsCancelled`.
  - `AFileThatIsNoColtRomIsRefused`: `INVALID_CONFIG` with no prompt, for `0x00` at `0x3FFCB`.
  - `AHostThatThrowsDuringAWriteIsRethrown`.
- [ ] **Step 2: Run** `./gradlew testDebugUnitTest`. Expected: FAIL.
- [ ] **Step 3: Implement.** `read` and `write` in the shim share one function that takes an `fe_request`. `write` copies the Java array with `GetByteArrayRegion`, so nothing is pinned for the length of a run. Out of memory throws `OutOfMemoryError` and runs nothing. The shim's comment that no function can start a write goes away.
- [ ] **Step 4: Run** again, with `scripts/android-cross-compile.sh`, `bazel run //:clang_tidy -- //apps/android/jni:fastecu_jni` and `-Xcheck:jni` as before. Expected: PASS, no JNI warning.
- [ ] **Step 5: Commit** `feat(android): let the shim write a ROM`

---

### Task 3: Runs that write, and unfinished writes

**Files:**
- Create: `…/run/PendingWrite.kt`
- Modify: `…/run/{RunController,RunState}.kt`
- Test: `app/src/test/…/run/{PendingWriteTest,RunControllerTest}.kt`

**Interfaces:**
- Consumes: `CoreRun.write`, `RunResult` from Task 2.
- Produces:

```kotlin
class RomFile private constructor(val name: String, val bytes: ByteArray, val rom: ColtRom, val sha256: String) {
    companion object { fun of(name: String, bytes: ByteArray): RomFile? } // null for any other size
}
sealed interface Job {
    data class Read(val rom: ColtRom) : Job
    data class Write(val file: RomFile) : Job
}
/** Files in the app's storage, like LastRead. */
class PendingWrite(directory: File) {
    fun prepare(file: RomFile)   // stores and syncs; throws IOException
    fun begin()                  // from now on load() returns it; throws IOException
    fun load(): RomFile?
    fun clear()
}
// RunState
data class ConfirmStart(val job: Job)
data class ConfirmErase(val file: RomFile, val checksumCorrected: Boolean)
data class Running(val job: Job, val progress: Progress?, val cancelling: Boolean, val erased: Boolean)
data class WriteDone(val file: RomFile)
data class Cancelled(val job: Job)
data class Failed(val job: Job, val error: Int, val detail: String)
/** The ECU needs a write. [reason] is null when the app was ended. */
data class NeedsWrite(val file: RomFile, val reason: Failed?)
// RunController
fun start(job: Job, openPipe: () -> BytePipe): Boolean
fun answer(accept: Boolean)      // replaces answerStart; answers whichever question is open
```

- [ ] **Step 1: Write the failing tests.**
  - `AWriteAsksTwice`: `ConfirmStart`, then `ConfirmErase` with the core's `checksum_corrected`. Declining either gives `Cancelled`, and `PendingWrite.load()` is null.
  - `AfterTheEraseEveryOtherOutcomeNeedsAWrite`: failure, cancel and a throwing pipe each give `NeedsWrite`; success gives `WriteDone` and clears the stored ROM.
  - `BeforeTheEraseAFailureIsJustAFailure`.
  - `AnUnfinishedWriteIsRestored`: a new controller over the same folder starts in `NeedsWrite` with the same bytes and name. An unsaved read and an unfinished write can both exist: `NeedsWrite` is shown first, and the read afterwards.
  - `NothingIsWrittenWhenTheRomCannotBeKept`: with an unusable folder, `Failed` before the adapter is opened. If `begin()` fails, the erase is declined and the result is `Failed`, not `NeedsWrite`.
  - `NeedsWriteAllowsAnotherWriteButNoRead`; `AnUnsavedReadBlocksAWrite`.
  - `ACancelThatArrivesWithTheEraseAnswer` ends in `Cancelled` or `NeedsWrite` in line with what `load()` returns.
  - `RomFile.of` accepts 393216 and 524288 bytes and refuses one more or less.
- [ ] **Step 2: Run** `./gradlew testDebugUnitTest --tests '*.run.*'`. Expected: FAIL.
- [ ] **Step 3: Implement.** `prepare` runs on the worker before the adapter is opened. `begin` renames the prepared file and runs after the operator accepts the erase and before the core hears it. The file name is stored next to the ROM. `dismiss()` in `NeedsWrite` clears the stored ROM; the screen asks first.
- [ ] **Step 4: Run** all JVM tests and lint. Expected: PASS.
- [ ] **Step 5: Commit** `feat(android): keep the ROM of an unfinished write`

---

### Task 4: The write flow on screen

**Files:**
- Rename: `run/ReadService.kt` to `RunService.kt`, `ui/ReadScreen.kt` to `RunScreen.kt`
- Modify: `MainActivity.kt`, `ui/Wording.kt`, `strings.xml`, `AndroidManifest.xml`, `scripts/android-emulator-tests.sh`
- Test: `app/src/androidTest/…/WriteFlowTest.kt` (new), `ReadFlowTest.kt`, `app/src/test/…/ui/WordingTest.kt`

**Interfaces:**
- Consumes: everything Task 3 produces.
- Produces: simulators on 29103 (`--keep-flash 1`), 29104 (`--keep-flash 1 --disconnect-after-erase 100`) and 29105 (`--keep-flash 1 --delay-ms 5`).

Screen copy:

| State | Text |
| --- | --- |
| Start screen | second button "Write ROM…", which opens the system file picker |
| Wrong size | "This file cannot be a Colt ROM. A Colt ROM is exactly 384 or 512 KiB." |
| `ConfirmStart`, write | "Turn the ignition on. Keep the phone, adapter and battery connected until the write ends. Use only a bench or spare ECU that you can recover another way." |
| `ConfirmErase` | "Erase the ECU and write this ROM?", the file's name, size and SHA-256, "Bytes 0x8000 to 0x80000 are erased and written. The bootloader below 0x8000 stays." and "Once this starts, the ECU does not work until a write has finished." |
| `ConfirmErase`, corrected | adds "The checksum of this file was wrong and will be corrected. That is normal for an edited ROM. For an original ROM it means that the file is damaged or is not a Colt ROM." |
| `ConfirmErase` buttons | "Erase and write", "Cancel". Tapping outside does nothing. |
| `Running`, erased, Cancel | "The ECU is erased. If you stop now, it does not work until you write a ROM again." with "Keep writing" and "Stop" |
| `WriteDone` | "The ROM was written. Turn the ignition off and on to start it. The app has not read it back." |
| `NeedsWrite` | "The write did not finish. The ECU does not work until a ROM is written. Its bootloader is intact. Turn the ignition off, wait 10 seconds, turn it on, then write again." plus the reason and detail |
| `NeedsWrite` buttons | "Write again", "Write another ROM…", "Share log", "Close" |
| `NeedsWrite`, Close | "Close only if this ECU was already recovered another way." with "Go back" and "Close" |
| `Failed` before the erase | "The write failed before anything was erased. The ECU was not changed." plus the detail |

- [ ] **Step 1: Write the failing tests.** `WordingTest` checks that no text for a state after the erase says "not changed". `WriteFlowTest` replaces the picker with Espresso Intents and reads the ECU back through the app:
  - `WritesAPickedRom`: the later read equals the balanced ROM above `0x8000`.
  - `AnUnplugAfterTheEraseIsRecovered` on 29104: "Write again" with no picker, then the read matches.
  - `StoppingAWriteAsksFirst` on 29105: "Keep writing" lets it finish; "Stop" leads to `NeedsWrite`.
  - `DecliningTheEraseChangesNothing`; `AFileOfTheWrongSizeIsRefused`.
  - `TheNotificationCannotStopAnErasedEcu`: its Cancel action is gone after the erase is accepted.
  - `AnUnfinishedWriteIsShownAfterARestart`: a new `RunController` over the app's folder.
- [ ] **Step 2: Run** `scripts/android-emulator-tests.sh`. Expected: FAIL.
- [ ] **Step 3: Implement.**
  - The picked file is read on a background thread, at most 512 KiB plus one byte, so that a huge file cannot exhaust memory. A provider that throws gives "The file could not be read."
  - `RunService` gets its job from the application object, not from the intent, because a ROM is too large for one.
  - The wake lock starts when the first question is accepted, not when the service starts. An unanswered question must not use up its 30 minutes.
  - The hex addresses and the capacity come from the prompt's arguments; the table shows the 512 KiB values.
  - When the service is refused (`SecurityException`), nothing was erased, so the result is `Failed`.
- [ ] **Step 4: Run** lint, all JVM tests, the emulator tests twice, and `scripts/android-apk-check.sh` on the release APK. Expected: PASS.
- [ ] **Step 5: Commit** `feat(android): write a ROM from the app`

---

### Task 5: Real writes, evidence and documentation

**Files:**
- Create: `docs/checklists/android-colt-write-checklist.md`
- Modify: `docs/checklists/android-colt-read-checklist.md` ("The app can only read" is no longer true), the spec (step 4 status), `docs/README.md`, `docs/tooling.md`

The test image is stock with 24 erased bytes changed, 12 at `0x4FD00` and 12 at `0x70000`, as in the Colt checklist. "Desktop read" is `fastecu-bench --driver desktop dump 0x0 0x80000`, run on the Mac. It is the only proof of a write, because the app does not read back. Before the first write: a verified stock file on the Mac, `boot-talk` at hand, and a stable supply.

- [ ] **Step 1: Run every gate before touching hardware:** `bazel test --config=release //...`, ASan and clang-tidy on the changed C++ targets, `scripts/android-cross-compile.sh`, all app tests, `prek run --all-files`. Expected: all pass. Then the final independent review and its fixes.
- [ ] **Step 2: Emulator and bridge, with the maintainer's go-ahead for each write.** Write the test image, power-cycle, desktop read: identical to the image. Write stock, power-cycle, desktop read: SHA-256 `c52e83d1…315b`.
- [ ] **Step 3: Phone, run by the maintainer.** Each row must pass:
  - test image with the release APK, signed locally, screen locked during the write; desktop read identical;
  - unplug about 20 seconds into a write; the app says that the ECU needs a write; ignition off and on; "Write again" with the same file; desktop read identical;
  - Android ends the app during a write (`adb` cannot be attached, so "Force stop" in Settings); on the next launch the app offers the write; it succeeds;
  - stock written back; desktop read `c52e83d1…315b`; the ROM runs after a power cycle.
- [ ] **Step 4: Record the runs.** Step 4 of the spec becomes "Passed" only when every row has evidence. Not covered by any of them: 384 KiB writes from the app, other phones, a vehicle.
- [ ] **Step 5: Commit** `docs(android): record the first writes from the app`
