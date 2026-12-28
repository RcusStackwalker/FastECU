# Android app: Colt ROM read checklist

The app can only read. Nothing here qualifies writing, and a pass changes no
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
Install the debug APK: `adb install app-debug.apk`.

| Run | Expected | Result |
| --- | --- | --- |
| Connect the OpenPort, press "Allow access", deny | Stays "needs your permission"; reading is not offered | Not run |
| Press "Allow access" again, allow | "Ready" | Not run |
| 512 KiB read, screen locked for at least 5 minutes of it | Completes; SHA-256 equals the stock ROM's | Not run |
| 384 KiB read | Equals the first 384 KiB of the 512 KiB file | Not run |
| Unplug the adapter during a read | "The adapter was disconnected" within 2 seconds | Not run |
| Reconnect, allow access, read 512 KiB | Completes; same SHA-256, without power-cycling the ECU | Not run |
| 512 KiB read with the release APK, signed locally, on Android 14 or newer | Completes; same SHA-256. Only a release build proves that the USB permission alone lets the service start | Not run |
| Cancel during a read, then read 512 KiB | "The read was cancelled", then completes with the same SHA-256 | Not run |

Until every row of this table has passed, the app is tested in an emulator only.
