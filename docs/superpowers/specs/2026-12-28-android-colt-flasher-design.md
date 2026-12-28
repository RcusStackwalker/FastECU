# Android Colt flasher proof of concept

Status: approved 2026-12-28. Hardware-facing; nothing here changes a qualification status.

## Intent

Prove that a phone can read and reflash a Mitsubishi Colt ECU using the existing
portable backend, with a native UI and a strict boundary between app and core.

The boundary matters more than the app. The maintainer plans to:

- rewrite the core in Rust in about a year;
- add an iOS app; and
- add other adapters, such as the Vgate iCar Pro 2S.

Each of these should replace or add one side of a boundary without touching the
other side.

## Goals

1. An Android app reads a Colt ROM over a wired OpenPort 2.0, and the result
   matches a desktop read of the same ECU byte for byte.
2. The same app then writes a ROM to a spare ECU, confirmed by a separate read.
3. The app uses the core only through one C header.
4. Boundary tests replay adapter traffic and know nothing about the core's
   language, so they can later check a Rust core.

## Non-goals

- Logging, calibration editing, definitions, other ECU families and K-Line.
- BLE, the iCar Pro 2S and iOS. The design leaves room for them; the PoC does
  not build them.
- Store distribution. The project is GPLv3, whose compatibility with App Store
  terms needs a separate decision before iOS distribution.
- Replacing the desktop UI or its serial stack.
- Any Rust code.

## Anti-goals

The PoC has failed, even if it flashes an ECU, if:

- flashing rules or adapter protocol logic end up in Kotlin;
- C++ types, exceptions or Qt cross the boundary; or
- it weakens an address-window guard or skips a desktop safety prompt.

## Approaches

| Approach | Trade-off | Outcome |
| --- | --- | --- |
| Native UI per platform: Jetpack Compose, later SwiftUI | Screens are written twice. No shared UI framework, and the cleanest separation. | **Chosen by the maintainer** |
| Compose Multiplatform | One UI for both phones, but Kotlin and Gradle also become part of the iOS app. | Not chosen |
| Qt Quick | Stays in C++ and Qt. `rules_qt` has no Android support, and USB still needs Java code. | Not chosen |
| Desktop Qt Widgets UI on Android | Full parity, but the same `rules_qt` gap and a desktop UI on a phone. | Superseded October 2026 decision |

## Structure

```text
apps/android            Kotlin, Compose: screens, wording, files, USB, service
  JNI shim              type conversion only
---------------------- src/core_api/fastecu_core.h ----------------------
src/core_api            C++ implementation of the header
src/backend/adapters/openport
                        Qt-free OpenPort driver and CAN flash transport
src/backend, src/algorithms
                        existing Colt workflow, executor and checksum
```

New ports and packages follow the existing layer rules. `src/core_api` may
depend on backend and algorithms, never on platform or UI code.

## Boundary contract

The header is plain C: fixed-width integers, pointer-and-length buffers, UTF-8
strings and opaque handles. This sketch fixes the behaviour; the builder may
adjust names.

```c
uint32_t fe_api_version(void);

typedef struct {
    void *ctx;
    /* Bytes read, 0 on timeout, negative when disconnected. */
    int32_t (*pipe_read)(void *ctx, uint8_t *buf, uint32_t cap, uint32_t timeout_ms);
    /* 0 once every byte is accepted, negative on failure. */
    int32_t (*pipe_write)(void *ctx, const uint8_t *buf, uint32_t len, uint32_t timeout_ms);
    void (*on_log)(void *ctx, int32_t level, const char *text);
    /* Phase name, index and count, with done and total within the phase. */
    void (*on_progress)(void *ctx, const fe_progress *progress);
    /* Blocks until the operator answers. */
    int32_t (*on_prompt)(void *ctx, const fe_prompt *prompt);
    /* Bytes are valid only during the call. */
    void (*on_rom)(void *ctx, const uint8_t *rom, uint32_t len);
} fe_host;

fe_session *fe_session_create(const fe_host *host, int32_t adapter_kind);
int32_t fe_run(fe_session *, const fe_request *, fe_error *out);
void fe_cancel(fe_session *);
void fe_session_destroy(fe_session *);
```

- **Request:** operation (read or write), exact protocol id, and the ROM bytes
  for a write.
- **Threads:** the core creates none. `fe_run` blocks the caller's worker thread,
  and every callback arrives on that thread. Only `fe_cancel` may be called from
  another thread.
- **Lifetime:** the app opens the USB device before `fe_run` and closes it after
  `fe_run` returns. A session runs one operation at a time and must not be
  destroyed during a run.
- **Cancellation:** `fe_cancel` stops the run at the next permitted I/O, under
  [ADR 0025](../../adr/0025-enforce-cancellation-in-a-guarded-transport.md). An
  app waiting in `on_prompt` must answer "decline" when the user cancels. Pipe
  reads use short timeouts, so a cancel is noticed promptly.
- **Prompts:** codes plus key/value arguments, never display text. The app owns
  wording. An unknown code must be declined.
- **Errors:** a stable numeric kind mirroring `ErrorKind`, plus English detail for
  the log. The outcome distinguishes success, cancelled, discarded and failed.
- **Exceptions:** none leave the core. A callback must not throw into it either;
  the JNI shim turns a pending Java exception into a failure code.
- **Versioning:** the app refuses to start a run if `fe_api_version` is not the
  version it was built for.

### Checksum correction

On desktop, checksum correction runs in the calibration coordinator, before the
flash workflow. The mobile app has no such step, so `fe_run` must do it for
writes: call `ApplyChecksumCorrection` on a copy of the ROM, then start the
workflow with that copy. The erase prompt carries whether the ROM was changed,
so the operator sees it. If correction fails, the run stops before any ECU
traffic.

## OpenPort driver

Port the OpenPort protocol out of
[J2534_unix.cpp](../../../src/platform/desktop/unix/j2534/driver/J2534_unix.cpp)
to portable C++ over a new `IBytePipe` port, and implement `ICanFlashTransport`
on it.

- Port only what ISO-15765 flashing needs: open and version query, connect,
  configuration, filters, write, read and close.
- Channel flags, loopback setting, pass and flow-control filters, frame padding
  and transmit/start-of-message handling currently live in
  [SerialPortActionsDirect](../../../src/platform/desktop/common/serial/direct/common/serial_port_actions_direct.cpp).
  They must move with the driver.
- Keep the bytes sent to the adapter the same as the desktop driver sends. Record
  a desktop session as the reference before porting.
- Report adapter errors, failed opens and disconnects as `Error`. The current
  driver returns success from several failed exchanges; do not copy that.

`fastecu-bench` gains an option to use the new driver through a small desktop
byte pipe. This qualifies the driver on the Mac against the spare ECU before a
phone is involved. The desktop application keeps its current driver during the
PoC; switching it later removes the duplicate.

## Android app

- API 29 or newer, `arm64-v8a`, Kotlin and Jetpack Compose.
- The app requests USB permission, then exposes the adapter as a byte pipe. The
  OpenPort is vendor `0403`, product `CC4D`, a CDC-ACM serial device: control
  interface 0 (class 2) and data interface 1 (class 10), read from macOS on
  2026-12-28. That a phone can use it is still to be confirmed.
- Debug builds can also reach an adapter over TCP. Release builds contain neither
  that code nor the `INTERNET` permission.
- A foreground service owns the run and holds a wake lock, so rotating the
  screen, locking it or switching apps does not interrupt a write.
- ROMs are opened and saved through the system file picker.

One guided flow:

```text
Connect           OpenPort 2.0 ready
Vehicle           Colt CZT 47110032   [384 KiB | 512 KiB]
Action            [ Read ROM ]   [ Write ROM... ]
Confirm (write)   file, size, checksum changed or not, erase warning
Running           Writing  212 / 480 KiB      [ Cancel ]
Result            Success, or error with recovery advice   [ Share log ]
```

Only the factory-security protocols `mitsu_ecu_m32r_can` and
`mitsu_ecu_m32r_can_512kb` are offered. The two vendor-extension protocols have
no hardware write evidence.

Unplugging the adapter or cancelling after the erase leaves the ECU needing
another write. The app must say so before a write, on Cancel, and after any
failure past the erase. The ECU bootloader stays intact and accepts a repeat
write.

The app keeps the ROM being written in its own storage from the moment the erase is
accepted until the write succeeds. After an interrupted write, even one that ended
the app, it offers to write the same ROM again.

Any file of exactly 384 or 512 KiB that the core accepts may be written. The core
recognises a Colt ROM only by its size and one checksum byte, so the erase question
shows the file's name and SHA-256, and warns when the checksum had to be corrected.

## Build

- Bazel builds `libfastecu_core.so`, extending the existing Android configuration
  with an explicit API 29 and a pinned NDK.
- The library holds the core and the JNI shim. It is built for `arm64-v8a`, for
  `x86_64` (debug builds only, for CI's emulator) and for the host (JVM tests).
- Gradle builds the app and packages that library. This is an exception to Bazel
  being the only build graph, so it needs its own ADR in the first Gradle PR.
- Desktop builds must not need the Android SDK, NDK or Gradle.

## Tests

- **Driver:** GoogleTest over a scripted byte pipe: normal traffic, split reads,
  timeouts, adapter errors and disconnects.
- **Boundary:** tests include only `fastecu_core.h`, script the host callbacks and
  replay adapter traffic. They cover read, write, declined prompts, cancellation,
  wrong image size and a disconnect. Any library implementing the header can be
  linked in their place.
- **App logic:** JVM unit tests of the run state, using a fake core.
- **App and core:** JVM tests on the CI machine load the real JNI library and run
  it against the simulated Colt over TCP, with JNI checking on.
- **Whole app:** a few emulator tests drive the real screens against the same
  simulator: read and compare the saved file, cancel, lose the connection,
  recreate the screen and leave the app during a read.
- **By hand:** USB permission, unplugging and battery limits on a real phone, and
  every ECU run. A passing simulator qualifies nothing for hardware.

The first two app layers block a merge from the start. The emulator job reports
without blocking until it has passed 20 runs in a row without a retry.

```text
CI          app or JVM test -> TCP -> simulated Colt, synthetic ROM
developer   app in emulator -> TCP -> bridge on the Mac -> OpenPort -> ECU
phone       app -> USB -> OpenPort -> ECU
```

The bridge exists because macOS does not release the OpenPort to the emulator. It
listens on the loopback address only and is a development tool, not a feature.

- **ROM data:** synthetic only. No stock ROM bytes in fixtures.

## Delivery order and gates

1. Portable OpenPort driver, used by `fastecu-bench`. Gate: full read matches the
   current driver's, then one write to the spare ECU.
   **Passed 2026-12-28**; evidence is in the Colt bench checklist.
2. C header, implementation and boundary tests on desktop.
   **Implemented 2026-12-28** in `src/core_api`. Its read ran on hardware through
   the Android app the same day, and so did its write.
3. Android app with read only. Gate: 512 KiB read of the spare 47110032 ECU
   matches a desktop read.
   **Implemented 2026-12-28.** That read matched on a phone over USB and in an
   emulator through the development bridge. The
   [read checklist](../../checklists/android-colt-read-checklist.md) lists the runs
   still missing, among them the release build.
4. Android write. Gate: a write to the spare ECU, confirmed by a separate
   desktop read, plus a recovery write after unplugging the adapter mid-write.
   **Implemented 2026-12-28; the gate is open.** Two writes through the
   emulator and bridge matched desktop reads; no phone has written yet. The
   [write checklist](../../checklists/android-colt-write-checklist.md) lists the
   runs.

Follow the
[Colt bench checklist](../../checklists/colt_czt_47110032_can_bench_checklist.md)
and record runs there. No real-vehicle use is part of the PoC.

## Later work

- **iCar Pro 2S:** its chip and command set are undocumented in what we found, and
  a full Colt write needs 1,920 messages of 257 bytes. Test long messages and
  flow control on the bench before designing a driver.
- **iPhone:** needs a capable Bluetooth adapter, because iPhones cannot use the
  OpenPort over USB. The core gets a new adapter kind; the pipe contract stays.
- **Rust core:** implements the same header and passes the same boundary tests.

## Left to the builder

Names, JNI layout, Compose structure, the USB transfer method, and how the bench
option is spelled.

Calls made here rather than by the maintainer: one blocking `fe_run`, automatic
checksum correction shown in the erase prompt, factory-security protocols only,
Gradle for the app, API 29, and qualifying the driver on desktop first.
