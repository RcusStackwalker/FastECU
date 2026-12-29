# Android app: Colt ROM read checklist

Nothing here qualifies writing, which has
[its own checklist](android-colt-write-checklist.md), and a pass changes no
`hardware_status`.

Use the spare 47110032 ECU with the stock ROM whose SHA-256 is in the
[Colt checklist](colt_czt_47110032_can_bench_checklist.md)
(`c52e83d1…315b`). Record hashes only; never attach a ROM.

## Emulator and bridge

The debug app in an emulator, through `openport_bridge` and a real OpenPort. This
finds faults in the app and the core. It does not exercise the phone's USB code,
so it does not replace any row of the next table.

| Run | Expected | Result |
| --- | --- | --- |
| 512 KiB read, saved from the app | SHA-256 equals the stock ROM's | **Passed 2026-12-28**, just under 7 minutes |

The passing run used app commit `4d380c56`, an Android 17 (API 37) arm64 emulator on
macOS, and the spare 47110032 ECU. The file was saved through Android's file
picker; its SHA-256 in the emulator's Downloads folder was
`c52e83d190528fc1bf63fb569d7b51b8b363688c5a708f10fb25f4432eff315b`.

## Phone with a USB-C OTG adapter

Record the phone model, Android version, app commit and date with every result.
Install the APK with `adb install`: the debug APK, except where a row names the
release APK.

| Run | Expected | Result |
| --- | --- | --- |
| Connect the OpenPort, press "Allow access", deny | Stays "needs your permission"; reading is not offered | **Passed 2026-12-28** |
| Press "Allow access" again, allow | "Ready" | **Passed 2026-12-28** |
| 512 KiB read, screen locked for at least 5 minutes of it | Completes; SHA-256 equals the stock ROM's | **Passed 2026-12-28** |
| 384 KiB read | Equals the first 384 KiB of the 512 KiB file | **Passed 2026-12-29**, about 5 minutes |
| Unplug the adapter during a read | "The adapter was disconnected" within 2 seconds | **Passed 2026-12-28**; the time was not measured |
| Reconnect, allow access, read 512 KiB | Completes; same SHA-256, without power-cycling the ECU | **Passed 2026-12-28** without a power cycle; the SHA-256 of this read was not reported separately |
| 512 KiB read with the release APK, signed locally, on Android 14 or newer | Completes; same SHA-256. Only a release build proves that the USB permission alone lets the service start | **Passed 2026-12-29**, just under 7 minutes |
| Cancel during a read, then read 512 KiB | "The read was cancelled", then completes with the same SHA-256 | **Passed 2026-12-29** without a power cycle in between |

Results of 2026-12-28, reported by the maintainer: Samsung Galaxy Z Flip 3 (SM-F711U1), Android 15,
debug APK of app commit `6b83e6fa`, spare 47110032 ECU, a USB-C cable and a USB-C to
mini-USB adapter. The first read's SHA-256 was the stock ROM's, and saving it from
the app ended with "Saved".

Results of 2026-12-29: the same phone and ECU, release APK of app commit `6709b204`,
driven with `adb` over Wi-Fi.

- One read was cancelled about 24 seconds in. The full read started 33 seconds later
  and is the run for both the cancel row and the release APK row.
- Both files were saved from the app and hashed in the phone's Downloads folder. The
  512 KiB file has the stock ROM's SHA-256. The 384 KiB file has
  `0fe8b9ca9eef6b3b41526cef69d0efd45156f4188522ebd52e5cfe92f5c74a5b`, the SHA-256 of
  the first 384 KiB of the stock ROM.
- After each completed read the adapter was "Ready" again without a new request for
  access.

Every row of this table has passed, with the gaps noted in it, and so has step 3 of the
design.
