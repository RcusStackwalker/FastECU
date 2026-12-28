# Android app: Colt ROM write checklist

A pass changes no `hardware_status`. Use only the spare 47110032 ECU, never one in a
vehicle. Record hashes only; never attach a ROM.

Before the first write: the stock ROM on the computer, with the SHA-256 from the
[Colt checklist](colt_czt_47110032_can_bench_checklist.md) (`c52e83d1…315b`), a
stable supply, and `boot-talk` at hand for an ECU that no longer answers.

The **test image** is the stock ROM with 24 erased bytes changed, 12 at `0x4FD00` and
12 at `0x70000`. A **desktop read** is a full read with `fastecu-bench` on the
computer, after a power cycle. It is the proof of a write, because the app does not
read back.

## Emulator and bridge

The debug app in an emulator, through `openport_bridge` and a real OpenPort. This does
not exercise the phone's USB code, so it does not replace any row of the next table.

| Run | Expected | Result |
| --- | --- | --- |
| Write the test image | "The ROM was written."; the desktop read is identical to the image | **Passed 2026-12-28** |
| Write the stock ROM | "The ROM was written."; the desktop read has the stock ROM's SHA-256 | **Passed 2026-12-28** |

The runs used app commit `6709b204`, an Android 17 (API 37) arm64 emulator on macOS and
the spare 47110032 ECU. Each write took just under 2 minutes; the desktop tool needs 46
seconds for the same write.

- Test image: stock with `ANDROID-TEST` in both areas and the checksum already right,
  SHA-256 `e5d37b68c8347684ee2c11dddf0de4b65dd4b8ed68fb6203132fd2b2b7285ff8`. The full
  read had the same SHA-256. It ran before the reset; after the reset, a short read
  found the changed bytes.
- Stock: the full read after the reset had SHA-256
  `c52e83d190528fc1bf63fb569d7b51b8b363688c5a708f10fb25f4432eff315b`.
- An ECU reset (`11 01`) replaced the power cycle. Not checked: a power cycle, whether
  the ROM ran, supply voltage.

## Phone with a USB-C OTG adapter

Record the phone model, Android version, app commit and date with every result.

| Run | Expected | Result |
| --- | --- | --- |
| Write the test image with the release APK, signed locally, screen locked during the write | "The ROM was written."; the desktop read is identical | Not run |
| Unplug the adapter about 20 seconds into a write | The app says that the ECU needs a write | Not run |
| Ignition off for 10 seconds, on, "Write again" | "The ROM was written."; the desktop read is identical | Not run |
| "Force stop" the app in Android's settings during a write, then open it | The app says that the ECU needs a write and offers the same ROM | Not run |
| Ignition off for 10 seconds, on, "Write again" | "The ROM was written."; the desktop read is identical | Not run |
| Write the stock ROM back | The desktop read has the stock ROM's SHA-256; the ROM runs after a power cycle | Not run |

Step 4 of the design has passed only when every row of both tables has. No row covers
a 384 KiB write, another phone, or an ECU in a vehicle.
