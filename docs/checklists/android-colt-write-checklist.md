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
| Write the test image with the release APK, signed locally, screen locked during the write | "The ROM was written."; the desktop read is identical | **Passed 2026-12-29** |
| Unplug the adapter about 20 seconds into a write | The app says that the ECU needs a write | **Passed 2026-12-29** |
| Ignition off for 10 seconds, on, "Write again" | "The ROM was written."; the desktop read is identical | **Passed 2026-12-29** |
| "Force stop" the app in Android's settings during a write, then open it | The app says that the ECU needs a write and offers the same ROM | **Passed 2026-12-29** |
| Ignition off for 10 seconds, on, "Write again" | "The ROM was written."; the desktop read is identical | **Passed 2026-12-29** |
| Write the stock ROM back | The desktop read has the stock ROM's SHA-256; the ROM runs after a power cycle | **Passed 2026-12-29** |

The runs used a Samsung Galaxy Z Flip 3 (SM-F711U1), Android 15, a release APK of app
commit `6709b204`, the spare 47110032 ECU, a USB-C cable and a USB-C to mini-USB adapter.

- The maintainer did the first write by hand and reported its result and the locked
  screen. The later runs were driven with `adb` over Wi-Fi, with the adapter and the
  ignition handled by hand.
- The unplug run and its recovery used the stock ROM, so that its desktop read differs
  from the one before. The other interrupted run used the test image.
- The adapter was unplugged about 22 seconds into the write. `adb shell am force-stop`
  replaced the button in Android's settings, 19 seconds into the write. Both times the
  app was writing flash.
- The three writes driven with `adb` took 48 to 50 seconds each.
- Full desktop reads after the four completed writes: test image, stock, test image,
  stock, each with the SHA-256 given above.
- Before its first power cycle after the first write, the ECU did not answer the
  desktop tool. After the power cycle it did.
- After the last power cycle the ECU answered OBD requests `01 00` and `01 0c`, which
  it refuses in the programming session. Send them with `--no-connect`; otherwise the
  bench tool enters that session first.
- Not checked: supply voltage, or how the ROM runs beyond those two answers.

Every row of both tables has passed, and so has step 4 of the design. No row covers
a 384 KiB write, another phone, or an ECU in a vehicle.
