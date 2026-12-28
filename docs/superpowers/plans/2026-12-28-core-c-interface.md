# Core C Interface Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let a native app read and write a Colt ROM through one plain-C header, proven on desktop against a simulated adapter and ECU.

**Architecture:** `src/core_api` implements `fastecu_core.h` over the existing flash workflow, checksum dispatch and portable OpenPort transport. `fe_run` prepares the request, then steps the workflow on the caller's thread and forwards prompts, log, progress and pipe I/O to host callbacks. Boundary tests see only the header.

**Tech Stack:** C++23, C11 header, Bazel, GoogleTest.

**Spec:** [Android Colt flasher design](../specs/2026-12-28-android-colt-flasher-design.md), delivery step 2.

## Global Constraints

- `src/core_api` depends on backend and algorithms only. No Qt, platform or UI code.
- The core creates no threads and opens no files. Every callback arrives on the thread that called `fe_run`. Only `fe_cancel` may be called from another thread.
- No C++ type or exception crosses the header.
- Prompts are codes with key/value arguments, never display text. Anything except an explicit accept is a decline.
- Only `mitsu_ecu_m32r_can` and `mitsu_ecu_m32r_can_512kb` are accepted.
- A write corrects the checksum on a copy. If correction fails, the run stops before any adapter traffic.
- No address-window guard is relaxed. Fixtures are synthetic; no stock ROM bytes.
- Warnings are errors, with no suppressions. New C++ must also compile with GCC 15.
- The library must build for Android arm64. No CMake.

## Review Focus

1. Cancel arrives just before `fe_run` starts, or while a prompt is open: nothing is sent to the ECU. (Tasks 2 and 3)
2. A host callback misbehaves, for example `pipe_read` returns more than `cap`: the run fails without reading out of bounds. (Task 3)
3. The adapter is unplugged after the erase: the run fails as disconnected, and a new session can write again. (Task 4)
4. The ROM has no recognised checksum area: `ChecksumResult::Ok()` is true for `kDisabled`, but the write must be refused. (Task 4)
5. An error detail longer than its buffer: it is cut at a UTF-8 character boundary and always terminated. (Task 2)

## File Structure

| File | Responsibility |
| --- | --- |
| `src/backend/adapters/steady_clock/steady_clock.{h,cpp}` | `IClock` without Qt |
| `src/core_api/fastecu_core.h` | The whole public contract |
| `src/core_api/entry_points.cpp` | C entry points, exception barrier, enum mapping |
| `src/core_api/flash_run.{h,cpp}` | Request validation, checksum correction, stepping the workflow |
| `src/core_api/host_adapters.{h,cpp}` | `IBytePipe`, `IEventSink` and `IFlashTransportSource` over `fe_host` |
| `src/core_api/header_is_c.c` | Compiles the header as C |
| `src/core_api/testing/simulated_colt.{h,cpp}` | OpenPort plus Colt bootloader behind `pipe_read`/`pipe_write` |
| `src/core_api/fastecu_core_test.cpp` | Boundary tests |

## The header

Later tasks and the Android app rely on these exact names.

```c
#define FE_API_VERSION 1U
uint32_t fe_api_version(void);

enum { FE_ADAPTER_OPENPORT2 = 1 };
enum { FE_OPERATION_READ = 1, FE_OPERATION_WRITE = 2 };
enum { FE_LOG_ERROR = 1, FE_LOG_WARNING = 2, FE_LOG_INFO = 3, FE_LOG_DEBUG = 4 };
enum { FE_PROMPT_BEGIN = 1, FE_PROMPT_COLT_ERASE = 2 };
enum { FE_RESPONSE_DECLINE = 0, FE_RESPONSE_ACCEPT = 1 };
enum { FE_OUTCOME_SUCCESS = 0, FE_OUTCOME_CANCELLED = 1, FE_OUTCOME_DISCARDED = 2, FE_OUTCOME_FAILED = 3 };
enum {
    FE_ERROR_NONE = 0, FE_ERROR_INVALID_CONFIG = 1, FE_ERROR_TIMEOUT = 2, FE_ERROR_DISCONNECTED = 3,
    FE_ERROR_BAD_RESPONSE = 4, FE_ERROR_CANCELLED = 5, FE_ERROR_UNSUPPORTED = 6, FE_ERROR_INTERNAL = 7,
};

typedef struct { const char *key; const char *value; } fe_argument;
typedef struct { int32_t kind; const fe_argument *arguments; uint32_t argument_count; } fe_prompt;
typedef struct { int32_t kind; char detail[512]; } fe_error;       /* detail: UTF-8, NUL-terminated */
typedef struct {
    int32_t operation;
    const char *protocol_id;
    const uint8_t *rom;      /* write only; NULL for a read */
    uint32_t rom_len;
} fe_request;
typedef struct { const char *phase; int32_t phase_index, phase_count, done, total; } fe_progress;
typedef struct { /* the seven members of the design's fe_host sketch */ } fe_host;

typedef struct fe_session fe_session;
fe_session *fe_session_create(const fe_host *host, int32_t adapter_kind);
int32_t fe_run(fe_session *session, const fe_request *request, fe_error *out);
void fe_cancel(fe_session *session);
void fe_session_destroy(fe_session *session);
```

Rules to state in the header's comments:

- `fe_session_create` copies `*host`. It returns NULL for a NULL host, any NULL callback or an unknown adapter.
- `fe_run` returns an `FE_OUTCOME_*` value and fills `out`, which may be NULL. Request data only needs to live until it returns.
- `fe_cancel` before `fe_run` cancels the next run. The request is cleared when a run returns. `fe_cancel(NULL)` and `fe_session_destroy(NULL)` do nothing.
- A second `fe_run` during a run fails with `FE_ERROR_INVALID_CONFIG` and leaves the first alone.
- `FE_PROMPT_COLT_ERASE` arguments: `capacity_kib`, `writable_start_hex`, `rom_end_hex` and `checksum_corrected` (`yes` or `no`).
- Once the erase prompt is accepted, any outcome but success means the ECU may need another write. The app must say so.
- `on_rom` is called once, only for a successful read, before `fe_run` returns.

Enum values are written out by explicit `switch`, never cast from C++ enums.

---

### Task 1: Portable steady clock

**Files:** Create `src/backend/adapters/steady_clock/steady_clock.{h,cpp}`, `steady_clock_test.cpp`

**Interfaces:**
- Produces: `class fastecu::SteadyClock final : public IClock`, default-constructible.

- [ ] **Step 1: Write the failing tests**

| Test | Assertion |
| --- | --- |
| `SleepLastsAtLeastTheDuration` | `Sleep(20ms, never)` is ok and `Now()` advanced by at least 20 ms |
| `ACancelledSleepReturnsPromptly` | cancelled token, `Sleep(10s)`: `IsErr(kCancelled)` in under 1 s |
| `ACancelDuringSleepStopsIt` | a token that reports cancelled from its third poll, `Sleep(10s)`: `IsErr(kCancelled)` in under 1 s |
| `ANonPositiveSleepReturnsAtOnce` | `Sleep(0ms)` and `Sleep(-1ms)` are ok |

- [ ] **Step 2: Run** `bazel test //src/backend/adapters/steady_clock/...` after Gazelle. Expected: build failure, header missing.
- [ ] **Step 3: Implement.** `Now()` is `std::chrono::steady_clock::now()`. `Sleep` waits in slices of at most 10 ms, polling the token before each, like `QtClock`.
- [ ] **Step 4: Run** the same command. Expected: PASS.
- [ ] **Step 5: Commit** `feat(ports): add a steady clock without Qt`.

---

### Task 2: Header, session and request validation

**Files:**
- Create: `fastecu_core.h`, `entry_points.cpp`, `flash_run.{h,cpp}`, `header_is_c.c`, `fastecu_core_test.cpp`, `BUILD.bazel` in `src/core_api`
- Modify: `bazel/layers/BUILD.bazel`, `scripts/android-cross-compile.sh`, `.github/workflows/pr.yml` (comment only)

**Interfaces:**
- Produces: the header above; Bazel targets `//src/core_api:fastecu_core` (the header) and `:entry_points` (what an app links); and in `flash_run.h`, namespace `fastecu::core_api`:

```cpp
struct RunResult { std::int32_t outcome; std::optional<Error> error; };
RunResult RunFlash(const fe_host& host, const fe_request& request, RunCancellation& cancellation);
```

`RunCancellation` is an `ICancellationToken` whose `Cancel()` sets the flag and unblocks the bound attempt, if one is registered. A mutex guards that pointer and is never held during a host callback. The attempt is unregistered before it is destroyed.

- [ ] **Step 1: Write the failing tests.** The test target depends only on `:fastecu_core`, `:entry_points` and GoogleTest, and includes only `fastecu_core.h`. `RecordingHost` supplies the callbacks and counts pipe calls.

| Test | Assertion |
| --- | --- |
| `ReportsTheVersionItWasBuiltWith` | `fe_api_version() == FE_API_VERSION` |
| `CreateRejectsAnIncompleteHost` | NULL host, and each callback set to NULL in turn, give NULL |
| `CreateRejectsAnUnknownAdapter` | kind 0 and 2 give NULL |
| `NullSessionsAreHarmless` | cancel and destroy of NULL return; `fe_run(NULL, ...)` is `FAILED` / `INVALID_CONFIG` |
| `RejectsAMalformedRequest` | NULL request, NULL protocol id, operation 0 and 3, a read with a ROM, a write without one: `FAILED` / `INVALID_CONFIG`, no prompts, no pipe calls |
| `RejectsOtherProtocols` | both `_vendor_ext` ids, `sub_ecu_hitachi_m32r_can` and `nonsense`: `FAILED` / `UNSUPPORTED`, no prompts, no pipe calls |
| `AnErrorMayBeIgnored` | the malformed cases with `out == NULL` do not crash |
| `LongDetailIsCutAtACharacter` | protocol id of 600 × `é`: detail is terminated, shorter than 512 and valid UTF-8 |
| `ACancelBeforeTheRunStopsIt` | cancel, then run a read: `CANCELLED`, no pipe calls |

- [ ] **Step 2: Run** `bazel test //src/core_api/...`. Expected: build failure, header missing.
- [ ] **Step 3: Add the layer.** Package group `core_api` covers `//src/core_api/...`; include it in `backend_and_above`. Both targets are visible to `//apps/...`.
- [ ] **Step 4: Implement** the header, session, validation and exception barrier. `fe_run` turns any escaped exception into `FE_ERROR_INTERNAL`. `header_is_c.c` includes the header and is part of the library, so the C compile is checked in every build.
- [ ] **Step 5: Extend the Android gate** by adding `//src/core_api/...` to `portable` and to the build line in `scripts/android-cross-compile.sh`.
- [ ] **Step 6: Run** the tests, then `bazel query 'filter("^//(src/platform|bazel/qt)", deps(//src/core_api/...))'`. Expected: PASS; the query prints nothing.
- [ ] **Step 7: Commit** `feat(core-api): add the C interface and request checks`.

---

### Task 3: Read through the interface

**Files:**
- Create: `host_adapters.{h,cpp}`, `testing/simulated_colt.{h,cpp}` in `src/core_api`
- Modify: `flash_run.cpp`, `fastecu_core_test.cpp`

**Interfaces:**
- Consumes: `SteadyClock`; `OpenPortCanFlashTransport(IBytePipe&, IClock&, IEventSink&)`; `FlashWorkflowFactory::TryCreate`; `BuiltinCatalog().FindProtocol(id)`.
- Produces: `HostBytePipe`, `HostEventSink` and `HostTransportSource`, each constructed from `const fe_host&` (the source also takes the pipe, clock and sink); and, for tests:

```cpp
class SimulatedColt
{
  public:
    explicit SimulatedColt(std::vector<std::uint8_t> flash);          // 0x80000 bytes
    std::int32_t Read(std::uint8_t *buffer, std::uint32_t capacity, std::uint32_t timeout_ms);
    std::int32_t Write(const std::uint8_t *data, std::uint32_t size);
    void DisconnectAtRequest(int count);                              // -1 from then on
    void RejectService(std::uint8_t sid, std::uint8_t nrc);           // 7F sid nrc
    void OnRequest(std::function<void(int count, std::uint8_t sid)> hook);
    const std::vector<std::uint8_t>& Flash() const;
    int Requests() const;
    int Erases() const;
    bool AdapterClosed() const;                                       // saw atc6 and atz
};
```

The simulator uses no core headers. It follows the Wire reference in the [OpenPort driver plan](2026-12-28-portable-openport-driver.md#wire-reference), sending each reply as a start frame, data chunks of at most 200 bytes and an end frame. With nothing to send, `Read` sleeps `min(timeout_ms, 5)` ms and returns 0.

| Request | Reply |
| --- | --- |
| `10 85` | `50 85` |
| `27 05` | `67 05 12 34 00 00` |
| `27 06 9f 72 06 06` | `67 06 34`; any other key `7f 27 35` |
| `23 <addr u24> <len>` | `63` + flash bytes |
| anything else | `7f <sid> 11` |

- [ ] **Step 1: Write the failing tests**

| Test | Assertion |
| --- | --- |
| `ReadsBothCapacities` | counter-pattern flash: `on_rom` once with exactly the first `0x60000`, or all `0x80000`, bytes; `SUCCESS`, `FE_ERROR_NONE`, `AdapterClosed()` |
| `AReadAsksBeforeTouchingTheAdapter` | prompts are exactly `{BEGIN}`, and no pipe call precedes it |
| `ADeclinedPromptSendsNothing` | responses 0, 2 and -1: `CANCELLED`, no pipe calls, no `on_rom` |
| `ACancelDuringAPromptSendsNothing` | `fe_cancel` from `on_prompt`, which then accepts: `CANCELLED`, no pipe calls |
| `ACancelFromAnotherThreadStopsARead` | cancel at request 100 from a second thread: `CANCELLED`, fewer than 200 requests, `AdapterClosed()`, no `on_rom` |
| `ReportsProgressByPhase` | phases `Connect to ECU`, `Read ROM`: each starts at 0, never falls and ends equal to `total` |
| `AnUnpluggedAdapterIsDisconnected` | `DisconnectAtRequest(50)`: `FAILED` / `DISCONNECTED`, no `on_rom` |
| `ASilentAdapterTimesOut` | reads always 0: `FAILED` / `TIMEOUT` within 5 s |
| `ARejectedReadIsABadResponse` | `RejectService(0x23, 0x22)`: `FAILED` / `BAD_RESPONSE` |
| `AnImpossibleReadCountFails` | `pipe_read` returns `cap + 1`: `FAILED` / `INTERNAL` |
| `ASessionRunsAgain` | declined read, then a full read in the same session: `SUCCESS` |
| `ASecondRunIsRefused` | `fe_run` from inside `on_prompt`: inner `INVALID_CONFIG`, outer `SUCCESS` |

- [ ] **Step 2: Run** `bazel test //src/core_api/...`. Expected: the new tests FAIL.
- [ ] **Step 3: Implement the adapters.** Negative pipe results become `kDisconnected`. `HostTransportSource` returns null for K-Line and mixed CAN, which the accepted protocols never request, and `false` for programming voltage. Notices are logged at `FE_LOG_INFO`.
- [ ] **Step 4: Implement the loop.** Call `Next()` until a completed or failure step. Map `kBegin` and `kColtEraseTrigger`; cancel the workflow on any other prompt kind without asking the host. After each prompt, a pending cancel overrides an accept. The file repository refuses every read and write as `kUnsupported`.
- [ ] **Step 5: Run** the same command. Expected: PASS, in under a minute.
- [ ] **Step 6: Commit** `feat(core-api): read a Colt ROM through the C interface`.

---

### Task 4: Write through the interface

**Files:** Modify `flash_run.cpp`, `testing/simulated_colt.{h,cpp}`, `fastecu_core_test.cpp`

**Interfaces:**
- Consumes: `config::PlaceRomFile(protocol, file)`; `checksum::ApplyChecksumCorrection(image, selection)` with make `Mitsubishi`, `ChecksumFlag(protocol.checksum)`, the protocol's name and MCU, and an empty ROM id.
- Produces: nothing new in the header.

Added simulator behaviour:

| Request | Reply and effect |
| --- | --- |
| `34 <addr u24> 00 <size u24>` | `74 01 01`; starts a block |
| `36 <data>` | `76`; appends to the block |
| `31 e1 01`, `31 e1 02` | `71 e1 00 ff ff ff`; commits the last block before the 2-byte sum block sent to `0x200000` |
| `3b ...` | `7b 9a` |
| `31 e0` | `7f 31 78`, then `71 e0 00`; fills `0x8000` up to the capacity with `0xff` |

A `0x20000`-byte block sent to `0x8000` lands at `0x60000`; a `0x58000`-byte one lands at `0x8000`. Blocks sent to `0x805568` and `0x8054ac` are accepted and dropped. The constructor gains a capacity argument for the erase range.

The synthetic ROM is a counter pattern with `0xC2` at `0x3FFCB`. Its expected checksum comes from the test's own sum: big-endian words over `[0, 0x60000)`, without the 22 correction bytes at `0x3FFCE`, plus `0xFFFF - 5`, must equal `0x5AA55AA5`.

- [ ] **Step 1: Write the failing tests**

| Test | Assertion |
| --- | --- |
| `WritesBothCapacities` | `SUCCESS`, one erase; flash equals the corrected ROM from `0x8000` to the capacity and is unchanged elsewhere |
| `CorrectsTheChecksumOnACopy` | the written ROM passes the test's sum and differs from the input only at `0x3FFC0`-`0x3FFC3`; the caller's buffer is unchanged |
| `TheErasePromptSaysWhetherTheRomChanged` | prompts `{BEGIN, COLT_ERASE}`; `checksum_corrected` is `yes`, and `no` for an already correct ROM; the other three arguments match the capacity |
| `DecliningTheEraseSendsNothing` | `CANCELLED`, no pipe calls |
| `RejectsAWrongSizeRom` | capacity ± 1 byte, for both protocols: `FAILED` / `INVALID_CONFIG`, no prompts, no pipe calls |
| `RefusesARomWithoutAKnownChecksum` | `0x00` at `0x3FFCB`: `FAILED` / `INVALID_CONFIG`, no prompts, no pipe calls |
| `ARejectedPageFailsTheWrite` | `RejectService(0x36, 0x22)`: `FAILED` / `BAD_RESPONSE`, no `on_rom` |
| `ACancelAfterTheEraseStopsTheWrite` | cancel at the 20th request after the erase: `CANCELLED`, `AdapterClosed()` |
| `AnUnplugMidWriteCanBeRecovered` | disconnect 100 requests after the erase: `FAILED` / `DISCONNECTED`; a new session on a reconnected simulator with the same flash then succeeds, with the full image in flash |

- [ ] **Step 2: Run** `bazel test //src/core_api/...`. Expected: the new tests FAIL.
- [ ] **Step 3: Implement.** Correct the ROM before creating the workflow. Accept only `kFamilyRan` with a corrected file and a family status of `kUnchanged` or `kCorrected`; anything else is `kInvalidConfig` with the module's message as detail.
- [ ] **Step 4: Run** the same command. Expected: PASS, in under a minute.
- [ ] **Step 5: Prove the tests bite.** One at a time, skip the correction, ignore a declined erase and accept `kDisabled`. Expected: a failing test each time. Revert each.
- [ ] **Step 6: Commit** `feat(core-api): write a Colt ROM through the C interface`.

---

### Task 5: Documentation and full gates

**Files:** Modify `docs/modularization-plan.md` (the new layer), `docs/README.md`, and the design (step 2 status)

- [ ] **Step 1: Document** where the interface sits, who may depend on it, and that a Rust core must pass `fastecu_core_test` unchanged.
- [ ] **Step 2: Run the gates:** `bazel build --config=release //:fastecu //apps/bench:fastecu-bench`; `bazel test --config=release //...`; `bazel test //src/core_api/...` under the sanitizer configuration CI uses; clang-tidy on the changed packages; prek; Gazelle; and a GCC 15 `-O2 -Wall -Wextra -Werror` compile of the new sources and tests in the `gcc:15` container. Expected: all pass. CI runs the Android build.
- [ ] **Step 3: Commit** `docs(core-api): describe the C interface layer`.

This step has no bench gate. The Android read in delivery step 3 is the first hardware run of this interface.
