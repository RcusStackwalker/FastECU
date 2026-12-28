# Portable OpenPort Driver Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Drive a Colt CAN flash through an OpenPort 2.0 with a Qt-free driver, and qualify it from `fastecu-bench` on the Mac.

**Architecture:** A new `IBytePipe` port carries raw adapter bytes. A pure parser turns those bytes into adapter replies and ISO-15765 messages, and `OpenPortCanFlashTransport` implements the existing `ICanFlashTransport` on top. `fastecu-bench --driver portable` runs it over a `QSerialPort`-backed pipe; the desktop app is untouched.

**Tech Stack:** C++23, Bazel, GoogleTest, Gazelle; Qt 6 `QSerialPort` only in the desktop pipe.

**Spec:** [Android Colt flasher design](../specs/2026-12-28-android-colt-flasher-design.md). This plan covers delivery step 1 only. Steps 2 to 4 get their own plans after this plan's hardware gate passes.

## Global Constraints

- `src/backend` stays portable: no Qt, owned threads, direct filesystem I/O or platform dependencies.
- "Keep the bytes sent to the adapter the same as the desktop driver sends."
- "Report adapter errors, failed opens and disconnects as `Error`."
- The desktop application keeps its current driver.
- No stock ROM bytes, seeds or keys in fixtures; synthetic data only.
- Warnings are errors; no `-Wno-*`, pragmas or suppressions. No new `ErrorKind`.
- Every C++ suite uses GoogleTest. Regenerate BUILD files with `python3 scripts/gazelle_check.py --fix` and review the result.
- Only the user runs steps marked **[bench]**. Never run them from an agent session.
- Never commit to `master`. End commit messages with the session's attribution lines.

## Review Focus

1. The adapter is unplugged while waiting for a reply: the call returns `kDisconnected` promptly, not a timeout. (Task 3)
2. Bytes left over from a killed session arrive before the first reply: opening still succeeds. (Task 3)
3. USB splits a reply at any byte: the parsed result is the same as for one chunk. (Task 2)
4. Payload bytes look like framing (`ar`, `\n`) or a length byte is 0x80 or more: nothing is misparsed. (Task 2)
5. The user cancels during a slow erase reply: the read returns within one 50 ms slice and `Close` still resets the adapter. (Task 3)

## File Structure

| File | Responsibility |
| --- | --- |
| `src/backend/ports/byte_pipe.h` | `IBytePipe` port |
| `src/backend/ports/testing/scripted_byte_pipe.h` | Test fake: expected writes, scripted reads |
| `src/backend/adapters/openport/openport_frames.{h,cpp}` | Bytes to adapter events; events to messages |
| `src/backend/adapters/openport/openport_can_flash_transport.{h,cpp}` | Adapter commands, lifecycle, `ICanFlashTransport` |
| `src/platform/desktop/common/ports/serial_pipe/qt_serial_byte_pipe.{h,cpp}` | `IBytePipe` over `QSerialPort` |
| `src/platform/desktop/common/transport/desktop_transport_factory.{h,cpp}` | Gains `SelectDesktopAdapterPort` |
| `apps/bench/bench_args.{h,cpp}`, `apps/bench/main.cpp` | `--driver desktop\|portable` |

Each new source has a sibling `_test.cpp`.

## Wire reference

Sent by the desktop driver for a Colt session, in order. `\xNN` are raw bytes:

| Step | Bytes |
| --- | --- |
| Open | `ata\r\n` |
| Version | `\r\n\r\nati\r\n` |
| Connect | `ato6 0 500000 6\r\n` (flags `256` for 29-bit ids) |
| Loopback off | `ats6 3 0\r\n` |
| Flow-control filter | `atf6 3 64 4\r\n` + `\xff\xff\xff\xff` + response id + request id, both big-endian u32 |
| Message | `att6 <size> 64\r\n` + message |
| Close | `atc6\r\n`, then `atz\r\n` |

A message is the 4-byte big-endian CAN id followed by the UDS bytes, in both directions.

Received data is either a text line `ar<letter>...\r\n` (`aro` acknowledge, `are` error, `ari <version>`) or a binary channel frame: `ar`, a channel digit `3` to `6`, a length byte `n`, a type byte, then `n - 1` body bytes.

| Type | Meaning | Handling |
| --- | --- | --- |
| `0x80` | Message start | Clear the message and its chunk count |
| `0x02` | First-frame start | Clear the message only, then treat as `0x00` |
| `0x00` | Data chunk | Append the body after its prefix |
| `0x40` | Message end | Append the body after its prefix, then deliver |
| any other | Transmit echo or done | Ignore |

The prefix is 4 bytes (timestamp) for the first chunk and 8 bytes (timestamp and repeated CAN id) for later chunks. An end frame may be shorter than its prefix and then adds nothing. The body of a data chunk must be at least 4 bytes.

---

### Task 1: Capture the desktop driver's session **[bench]**

This produces the reference the spec asks for. Tasks 2 and 3 can proceed without it; Task 4 cannot.

**Files:**
- Create: `src/backend/adapters/openport/testdata/colt_session.txt`

- [ ] **Step 1: Make a throwaway worktree** from `master`. In its `J2534_unix.cpp`, append each `WriteSerialData` buffer as `> <hex>` and each non-empty chunk polled in the constructor's `rx_buffer_` lambda as `< <hex>` to the file named by `FASTECU_ADAPTER_LOG`. Do not commit this patch.
- [ ] **Step 2: Build it and record** a read-only session against the spare ECU:

  `FASTECU_ADAPTER_LOG=/private/tmp/adapter.log bazel run --config=release //apps/bench:fastecu-bench -- connect : read 0x8056a8 192`

  Expected: exit 0, and the log's `>` lines match the Wire reference table.
- [ ] **Step 3: Sanitize.** Keep the setup lines, the session-start exchange (`10 85`), the 192-byte read and the close. Remove the security exchanges. Replace the 192 memory bytes with a counter `00 01 02 ...`, keeping every frame boundary, length, type and timestamp.
- [ ] **Step 4: Resolve differences.** If the log contradicts the Wire reference, or contains any `are` line, stop and report it before continuing: the tables in this plan need correcting first.
- [ ] **Step 5: Commit** `test(openport): record a sanitized desktop adapter session`. Keep the throwaway worktree until Task 7 Step 4, then delete it.

---

### Task 2: Byte pipe port and frame parser

**Files:**
- Create: `src/backend/ports/byte_pipe.h`, `src/backend/adapters/openport/openport_frames.{h,cpp}`
- Test: `src/backend/adapters/openport/openport_frames_test.cpp`

**Interfaces:**
- Produces, in namespace `fastecu`:

```cpp
class IBytePipe
{
  public:
    virtual ~IBytePipe() = default;
    // Bytes placed in `buffer`; 0 when `timeout` passes with no data.
    virtual Result<std::size_t> Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout) = 0;
    // Succeeds once every byte is accepted.
    virtual Status Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout) = 0;
};
```

- Produces, in namespace `fastecu::openport`:

```cpp
struct AdapterLine { char kind; std::string text; };   // text: after "ar<kind>", trimmed
struct ChannelFrame { char channel; std::uint8_t type; bytes::Bytes body; };
using AdapterEvent = std::variant<AdapterLine, ChannelFrame>;

class FrameParser
{
  public:
    void Append(bytes::ByteView data);
    Result<std::optional<AdapterEvent>> Next(); // nullopt: needs more bytes
    bool HasPartial() const;
    void Clear();
};

class MessageAssembler
{
  public:
    Result<std::optional<bytes::Bytes>> Accept(const ChannelFrame& frame);
    bool HasPartial() const;
    void Clear();
};
```

- [ ] **Step 1: Write the failing parser tests**

| Test | Input | Assertion |
| --- | --- | --- |
| `ParsesTextLines` | `aro\r\nari 1.17.4877\r\n` | lines `{'o', ""}`, `{'i', "1.17.4877"}`, then nullopt |
| `ParsesAChannelFrame` | `ar6\x07\x00\x01\x02\x03\x04\xaa\xbb` | channel `'6'`, type 0, body `01 02 03 04 aa bb` |
| `EverySplitGivesTheSameEvents` | the two inputs above joined, split at every index | same three events each time |
| `PayloadMayLookLikeFraming` | frame whose body is timestamp + `ar6\r\naro\r\n` | exactly one frame, body intact |
| `LengthByteIsUnsigned` | length `0xff`, 254 body bytes | body size 254 |
| `SkipsNoiseBeforeAnEvent` | `\x00xaaro\r\n` | line `'o'` |
| `RejectsAZeroLengthFrame` | `ar6\x00` | `IsErr(kBadResponse)` |
| `RejectsAnEndlessLine` | `aro` + 200 × `x` | `IsErr(kBadResponse)` (limit 128 characters) |

- [ ] **Step 2: Write the failing assembler tests**

| Test | Frames | Assertion |
| --- | --- | --- |
| `AssemblesASingleFrameReply` | start; data ts + `00 00 07 e8 50 85`; end ts | `00 00 07 e8 50 85` |
| `DropsTheRepeatedPrefixOfLaterChunks` | start; data ts + id + `63 11`; data ts + id + `22`; end ts + id + `33` | id + `63 11 22 33` |
| `IgnoresTransmitFrames` | types `0x10`, `0x20`, `0xa0`, `0x60` | nullopt, `HasPartial()` false |
| `AStartDiscardsAnUnfinishedMessage` | start, data `aa`, then a full message | only the second message |
| `AnEmptyMessageIsNotDelivered` | start, end | nullopt |
| `RejectsAShortDataBody` | start, data with a 3-byte body | `IsErr(kBadResponse)` |
| `RejectsAnOversizedMessage` | data chunks beyond `kJ2534PassthruMsgDataSize` (4128) | `IsErr(kBadResponse)` |

- [ ] **Step 3: Run** `bazel test //src/backend/adapters/openport/...` after Gazelle. Expected: build failure, headers missing.
- [ ] **Step 4: Implement** the port, parser and assembler. A frame starts at `ar` followed by a lowercase letter or a digit `3` to `6`; drop bytes one at a time until that holds. The package's visibility is `//bazel/layers:apps_bench` and `//bazel/layers:backend_and_above`.
- [ ] **Step 5: Run** the same command. Expected: PASS.
- [ ] **Step 6: Commit** `feat(openport): parse adapter frames without Qt`.

---

### Task 3: OpenPort CAN flash transport

**Files:**
- Create: `src/backend/ports/testing/scripted_byte_pipe.h`, `src/backend/adapters/openport/openport_can_flash_transport.{h,cpp}`
- Test: `src/backend/adapters/openport/openport_can_flash_transport_test.cpp`

**Interfaces:**
- Consumes: Task 2's `IBytePipe`, `FrameParser`, `MessageAssembler`; the existing `ICanFlashTransport`, `IClock`, `IEventSink`, `ManualCancellationToken`.
- Produces:

```cpp
namespace fastecu::openport
{
// Borrows all three, which must outlive it. The caller opens the pipe before
// Open() and closes it after Close().
class OpenPortCanFlashTransport final : public flash::ICanFlashTransport
{
  public:
    OpenPortCanFlashTransport(IBytePipe& pipe, IClock& clock, IEventSink& events);
    // Overrides ResetConnection, Configure, Open, Close, Write, Read, RequestUnblock.
};
} // namespace fastecu::openport

namespace fastecu::testing
{
class ScriptedBytePipe final : public IBytePipe
{
  public:
    explicit ScriptedBytePipe(FakeClock& clock);
    // The next write must equal `expected`; its replies become readable chunks.
    void ExpectWrite(bytes::Bytes expected, std::vector<bytes::Bytes> replies = {});
    void QueueRead(bytes::Bytes chunk);
    void QueueReadError(Error error);
    void FailNextWrite(Error error);
    bool Finished() const; // every expected write was seen
};
} // namespace fastecu::testing
```

An unexpected write is an `ADD_FAILURE`. A read with nothing queued advances the clock by its timeout and returns 0. A chunk larger than the buffer is returned across several reads.

**Behaviour the tests pin:**
- `Open` drains the pipe (10 ms reads until empty, at most 100), then sends the setup rows of the Wire reference. The version step waits for an `i` line and skips others. Every other step accepts the first line that is not `e`. Each waits up to 1000 ms.
- `Open` logs `OpenPort firmware <version>` at `LogLevel::kInfo`. If a setup step fails, it sends the close commands before returning the error.
- `Write` sends and returns without waiting for an acknowledgement, as the desktop driver does. Pipe writes time out after 1000 ms.
- `Read` uses a silence timeout that restarts on every arrival. It waits in slices of at most 50 ms and checks cancellation and unblock between slices. `o` lines are ignored.
- `Close` never fails, because `BoundAttempt` would turn that into a failed flash. It logs problems as warnings, waits 50 ms for the `atz` reply, then sleeps 100 ms. A second call does nothing.

- [ ] **Step 1: Write the failing lifecycle tests**

| Test | Assertion |
| --- | --- |
| `OpenSendsTheDesktopSetupSequence` | with ids `0x7e0`/`0x7e8` at 500000, writes equal the five setup rows; `Finished()` |
| `OpenUses29BitFlags` | `extended_id = true` sends `ato6 256 500000 6\r\n` |
| `OpenBeforeConfigureIsRejected` | `IsErr(kInvalidConfig)`, no writes |
| `OpenIgnoresBytesFromAnEarlierSession` | queued `\x12ar6\x20\x00zz` before `ata`; `IsOk()` |
| `OpenReportsAnAdapterError` | `are 7\r\n` to `ato6` gives `IsErrWith(kBadResponse, HasSubstr("ato6"))`, then `atc6`, `atz` |
| `OpenTimesOutWhenTheAdapterIsSilent` | no reply to `ata`: `IsErr(kTimeout)`, clock advanced at least 1000 ms |
| `CloseResetsTheAdapterOnce` | two `Close()` calls send `atc6`, `atz` once |
| `CloseSucceedsWhenTheAdapterIsGone` | failing writes still give `IsOk()` and a warning |
| `CanReopenAfterClose` | `Close`, `Open` repeats the setup sequence |

- [ ] **Step 2: Write the failing I/O tests**

| Test | Assertion |
| --- | --- |
| `WriteFramesTheMessage` | `00 00 07 e0 10 85` sends `att6 6 64\r\n` + those bytes |
| `WriteRejectsBadSizes` | 4 bytes and 4100 bytes give `IsErr(kInvalidConfig)`, no writes |
| `ReadReturnsOneMessage` | `aro`, transmit-done, then a chunked reply gives id + payload |
| `ReadKeepsASecondMessageForTheNextRead` | two replies in one chunk are returned by two reads |
| `ReadReturnsNothingOnSilence` | nullopt after 500 ms for a 500 ms timeout |
| `ReadReportsATruncatedMessage` | start and data, then silence: `IsErr(kTimeout)`; the next complete reply is read correctly |
| `ReadReportsAnAdapterError` | `are 9\r\n` gives `IsErrWith(kBadResponse, HasSubstr("9"))` |
| `ReadReportsADisconnectAtOnce` | pipe error `kDisconnected` is returned with no clock advance |
| `CancelInterruptsASlowRead` | token cancelled during a 20000 ms read: `IsErr(kCancelled)`, clock advanced at most 50 ms after the cancel; `Close` still sends `atc6`, `atz` |
| `UnblockStopsFurtherIo` | after `RequestUnblock()`, `Read` and `Write` give `IsErr(kCancelled)` |
| `IoBeforeOpenIsRejected` | `Read` and `Write` give `IsErr(kDisconnected)` |

- [ ] **Step 3: Run** `bazel test //src/backend/adapters/openport/...`. Expected: build failure, transport missing.
- [ ] **Step 4: Implement** the fake and the transport.
- [ ] **Step 5: Run** the same command. Expected: PASS.
- [ ] **Step 6: Check portability.** `bazel query 'filter("^//(src/platform|bazel/qt)", deps(//src/backend/adapters/...))'` prints nothing. CI's portable-core job builds it for Android.
- [ ] **Step 7: Commit** `feat(openport): add a portable CAN flash transport`.

---

### Task 4: Replay the captured session

**Files:**
- Modify: `src/backend/adapters/openport/openport_can_flash_transport_test.cpp` and its BUILD target (`data`)

**Interfaces:**
- Consumes: Task 1's `colt_session.txt` (`>` written hex, `<` received hex, in order) and Task 3's classes.

- [ ] **Step 1: Write the test** `ReplaysTheRecordedDesktopSession`. Load the file, joining consecutive `>` lines into one expected write and attaching following `<` lines as its replies. Join `>` lines per command, since both drivers may split writes differently. Run `Configure`, `Open`, one write and read for `10 85`, one write and read for the 192-byte memory read, then `Close`.

  Assert that the session reply starts `00 00 07 e8 50 85`, that the memory reply is `00 00 07 e8 63` followed by the counter `00` to `bf`, and that `Finished()` holds.
- [ ] **Step 2: Run** `bazel test //src/backend/adapters/openport/...`. Expected: PASS. A failure means the driver differs from the recorded adapter: fix the driver, never the recording.
- [ ] **Step 3: Commit** `test(openport): replay the recorded desktop session`.

---

### Task 5: Desktop serial byte pipe

**Files:**
- Create: `src/platform/desktop/common/ports/serial_pipe/qt_serial_byte_pipe.{h,cpp}`
- Test: `src/platform/desktop/common/ports/serial_pipe/qt_serial_byte_pipe_test.cpp` (pseudo-terminal, incompatible with Windows; follow `J2534_unix_test.cpp`)

**Interfaces:**
- Consumes: Task 2's `IBytePipe`.
- Produces:

```cpp
class QtSerialBytePipe final : public fastecu::IBytePipe
{
  public:
    // Accepts a bare port name or a "<port> - <description>" entry.
    static fastecu::Result<std::unique_ptr<QtSerialBytePipe>> Open(const std::string& port_entry);
};
```

- [ ] **Step 1: Write the failing tests**

| Test | Assertion |
| --- | --- |
| `OpensAnEntryWithADescription` | `<pty path> - OpenPort 2.0` opens |
| `ReportsAMissingPort` | `IsErr(kDisconnected)` |
| `WritesEveryByte` | 300 bytes including `\0` arrive unchanged at the master end |
| `ReadReturnsAvailableBytes` | 3 bytes sent, 64-byte buffer: returns 3 |
| `ReadReturnsZeroOnTimeout` | value 0, and a later read still works |
| `ReportsAClosedPeer` | master closed: `Read` gives `IsErr(kDisconnected)` |

- [ ] **Step 2: Run** `bazel test //src/platform/desktop/common/ports/serial_pipe/...`. Expected: build failure.
- [ ] **Step 3: Implement** with the desktop driver's port settings: 4800 baud, 8N1, no flow control, buffers cleared on open. A `QSerialPort::TimeoutError` is a normal timeout; any other error after a failed wait is `kDisconnected`.
- [ ] **Step 4: Run** the same command. Expected: PASS.
- [ ] **Step 5: Commit** `feat(serial): add a byte pipe over QSerialPort`.

---

### Task 6: Select the driver in `fastecu-bench`

**Files:**
- Modify: `apps/bench/bench_args.{h,cpp}`, `apps/bench/bench_args_test.cpp`, `apps/bench/main.cpp`, `desktop_transport_factory.{h,cpp}` and its test, `docs/checklists/bench-cli-checklist.md`

**Interfaces:**
- Consumes: Task 3's `OpenPortCanFlashTransport`, Task 5's `QtSerialBytePipe::Open`.
- Produces:

```cpp
enum class AdapterDriver { kDesktop, kPortable };   // GlobalOptions::driver, default kDesktop
// The "<port> - <description>" entry OpenDesktopCanFlashTransport would use.
Result<std::string> SelectDesktopAdapterPort(const DesktopCanTransportConfig& config);
```

- [ ] **Step 1: Write the failing tests**
  - `BenchArgs.ParsesTheDriver`: no option gives `kDesktop`; `--driver desktop` and `--driver portable` give their values.
  - `BenchArgs.RejectsAnUnknownDriver`: `--driver foo` gives `IsErrWith(kInvalidConfig, HasSubstr("desktop or portable"))`.
  - Factory: `selectsTheAdapterPortWithoutOpeningIt` returns `cu.usbmodem0 - OpenPort 2.0` from a list that starts with the Bluetooth port, with `OpenSerialPort` called zero times; a missing named port gives `kInvalidConfig`; an empty list gives `kDisconnected`.
- [ ] **Step 2: Run** `bazel test //apps/bench/... //src/platform/desktop/common/transport/...`. Expected: build failure.
- [ ] **Step 3: Implement.** Extract the selection from `OpenDesktopCanFlashTransport` into `SelectDesktopAdapterPort` and call it from both paths; existing factory tests stay unchanged. For `kPortable`, `main.cpp` opens the pipe, then runs `Configure` and `Open` on the new transport. Declare the pipe member before `session_` so it is destroyed after it.
- [ ] **Step 4: Run** the same command. Expected: PASS.
- [ ] **Step 5: Document** `--driver` in the bench checklist, including its entry in the list of options rejected on script lines.
- [ ] **Step 6: Run the full gates:** `bazel build --config=release //:fastecu //apps/bench:fastecu-bench`, `bazel test --config=release //...`, `prek run --all-files`, and `bazel run //:clang_tidy -- <changed targets>`. Expected: all pass.
- [ ] **Step 7: Commit** `feat(bench): select the portable OpenPort driver`.

---

### Task 7: Qualify on the spare ECU **[bench]**

**Files:**
- Modify: `docs/checklists/colt_czt_47110032_can_bench_checklist.md` (evidence), `docs/superpowers/specs/2026-12-28-android-colt-flasher-design.md` (step 1 status)

Use `bazel run`: the bare binary only finds Qt from its runfiles directory. Give files as absolute paths.

Follow the preconditions of both bench checklists first: spare ECU, tested `boot-talk` recovery, stable supply above 12 V, and a stock ROM.

- [ ] **Step 1: Compare full reads**

```sh
B() { bazel run --config=release //apps/bench:fastecu-bench -- "$@"; }
B --driver desktop  dump 0x0 0x80000 /private/tmp/desktop.bin
B --driver portable dump 0x0 0x80000 /private/tmp/portable.bin
cmp /private/tmp/desktop.bin /private/tmp/portable.bin && echo SAME
```

  Expected: `SAME`, both files 524288 bytes. Record both durations.
- [ ] **Step 2: Check an unplug.** Remove the adapter during a portable `dump`. Expected: a prompt disconnect error. Plug it back in; the next `dump` works.
- [ ] **Step 3: Check recovery from a killed session.** Run a portable `dump`, stop it with `kill -9` partway, then run it again. If the first run after the kill is rejected at `ato6`, stop: `Open` must then reset the adapter and retry once.
- [ ] **Step 4: Check a desktop write for adapter errors.** The portable driver stops on any `are` reply; the desktop driver ignores them. Record one full desktop write with Task 1's logging build and search the received bytes for `are`. If a healthy write contains one, stop: the driver must tolerate it before it erases anything. The log holds ROM bytes, so keep it local and delete it afterwards.
- [ ] **Step 5: Write once.** Run the checklist's "Full 512 KiB write in one session" chain with `--driver portable` added. Expected: every step succeeds with one erase trigger. Earlier desktop writes took 46 s; if this takes more than 60 s, investigate before the phone work.
- [ ] **Step 6: Verify independently.** Power-cycle the ECU, then dump with `--driver desktop` and compare with the intended image from `0x8000` up, and with Step 1's dump below `0x8000`. Expected: identical.
- [ ] **Step 7: Record** date, ROM id, adapter firmware, commands, durations and SHA-256 hashes in the Colt checklist. `hardware_status` stays `experimental`.
- [ ] **Step 8: Commit** `docs(openport): record portable driver bench evidence`. Then write the plan for the C interface.
