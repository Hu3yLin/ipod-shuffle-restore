# iPod Shuffle Restore

[中文 README](README.md)

Restore an **iPod shuffle 4 (A1373 / S5L8443)** that is stuck on **iTunes/Finder error 1430**, on macOS.
The app talks to Apple's own vendor SCSI update protocol directly (Bootloader + Firmware + reset)
instead of relying on the Finder/iTunes restore stack.

![macOS 13+](https://img.shields.io/badge/macOS-13%2B-blue)
![Universal](https://img.shields.io/badge/universal-arm64%20%7C%20x86__64-lightgrey)
![MIT](https://img.shields.io/badge/license-MIT-green)
![Tested](https://img.shields.io/badge/tested-family%20134-success)

![Restore in progress](docs/screenshots/progress.png)

---

## Download

Grab the latest build from **[Releases](https://github.com/Hu3yLin/ipod-shuffle-restore/releases/latest)**:

- `iPod-Shuffle-Restore-0.1.0.dmg` — the GUI app (bundles the CLI helper)
- `ipod-shuffle-restore-0.1.0-macos.tar.gz` — command-line tool only
- `ipod-shuffle-restore-0.1.0-win-x64.zip` — Windows x64 GUI (`-gui.exe`) + CLI (`-tui.exe`) + usage notes

Requirements: **macOS 13 or later**, universal binary (Apple Silicon / Intel).

Install:

1. Open the DMG and drag `iPod Shuffle Restore.app` into Applications.
2. First launch: **right-click → Open → Open** in Applications, or allow it in
   System Settings → Privacy & Security → Open Anyway. The app is ad-hoc signed and not notarized.
   If macOS says the app is damaged, run:
   ```sh
   xattr -dr com.apple.quarantine "/Applications/iPod Shuffle Restore.app"
   ```
3. No admin password, no SIP changes, no drivers and no iTunes are required.

### Windows x64

Download from [Releases](https://github.com/Hu3yLin/ipod-shuffle-restore/releases/latest):
`ipod-shuffle-restore-0.1.0-win-x64.zip` (GUI `ipod-shuffle-restore-win-x64-gui.exe`, CLI
`ipod-shuffle-restore-win-x64-tui.exe`, usage notes) plus `SHA256SUMS-win-x64.txt`.
Double-click the GUI exe (it requests Administrator); keep both exes in the same folder.
The in-repo copy and full notes live in [`release/windows-x64/`](release/windows-x64/).

On Windows the Apple restore flow reports **error 1439** instead of 1430; same root cause, same fix.
Administrator rights are required, and you must **not** replace the `05ac:1303` driver with WinUSB/Zadig.

To reach WTF/SCSI mode (`05ac:1303`), install the **Apple Devices** app from the Microsoft Store,
plug in the iPod, accept the **iPod Support** component install and run a restore until it fails with
**error 1439**; an older iTunes restore works too. Do not unplug the iPod, then run this tool.

> The Windows transport (SPTI) is implemented and covered by the mock tests, but has **not yet been
> validated by a real write on Windows hardware**. See [docs/WINDOWS_PORT.md](docs/WINDOWS_PORT.md).

---

## Supported devices (important)

| Item | Support |
|---|---|
| Model | **iPod shuffle 4 only (A1373, FamilyID 133)**. Every other iPod/iPhone is refused |
| Firmware family (UpdaterFamilyID) | **134 (1.0.1) is validated on real hardware**; 135 (1.0.2) and 136 (1.0.3) are auto-detected and matched, but **untested on hardware** — use at your own risk |
| Device mode | WTF/SCSI mode (USB `05ac:1303`). In DFU mode (`05ac:1233`), first run an Apple restore until it fails: 1430 on macOS, 1439 on Windows |
| Tested environment | macOS 27.0.1 (26A434, Apple Silicon), iPod shuffle 4 2GB, UpdaterFamilyID 134, firmware 1.0.1 |
| Tested result | Bootloader 33×4096 bytes + Firmware 178×16384 bytes + reset all succeeded; device boots and mounts again |
| Windows build | CLI + GUI implemented (static MinGW-w64 build, no external runtime); protocol tests green, **real-hardware write not yet validated** |

**Disclaimer**

- Unofficial tool, not affiliated with Apple. `iPod`, `iTunes` and `macOS` are trademarks of Apple Inc.
- No Apple firmware is shipped in this repository or app: the app downloads the IPSW from Apple's CDN
  and verifies SHA-256 digests before writing.
- Flashing only touches the hidden firmware area and **does not format the music partition**, but
  **back up your music first** anyway.
- MIT license, no warranty. Use at your own risk.

---

## What it fixes

Typical symptoms:

- iPod shuffle 4 does not boot; the LED blinks amber.
- Finder/iTunes says the iPod is in recovery mode; restoring fails with **unknown error (1430)**
  (or 1641 / "software currently unavailable" on macOS 27).
- The device mounts as `IPOD` but cannot play.

Root cause (verified on real hardware, details in [docs/PROTOCOL.md](docs/PROTOCOL.md)):

- Apple's restore writes **Firmware (type 0)** in **4096-byte chunks**. The device answers with
  `MEDIUM ERROR (03/80/00)` at offset `0xC000`; Apple's restore stack returns 30, which shows up as
  1400+30 = **1430**.
- This tool uses Apple's vendor SCSI CDB `0xC6` to write:
  - **Bootloader (type 1): 4096-byte chunks × 33** (133459 bytes, zero-padded to 135168);
  - **Firmware (type 0): 16384-byte chunks × 178** (2916352 bytes);
  - then `SCSIClose` + `SCSIReset`.
- The order matches Apple's own `iPodUpdater.framework` (`ShroudedPod`) call chain; we simply avoid
  the failing type-0 chunk size.

---

## How to use

1. **Back up** the music on the iPod (the flasher does not format, but be safe) and make sure it has some charge.
2. Connect the iPod shuffle 4 with a data-capable cable and a reliable USB connection.
3. Open the app; it auto-detects the device (or click "重新检测" / Re-check). A ready device shows a green
   status plus serial, FamilyID, UpdaterFamilyID and the matched firmware package. Unsupported devices are
   shown as refused and nothing can be written.
4. Click **"开始恢复固件"** (Start firmware restore) and confirm. The app will:
   - download / reuse a cached official IPSW and verify its SHA-256, manifest, Bootloader and Firmware;
   - write Bootloader with per-chunk progress;
   - write Firmware with per-chunk progress;
   - reset the device.
5. On success, unplug the iPod, wait a few seconds and plug it back in. It should mount as `IPOD` and play normally.
6. On failure, the result card shows the error and troubleshooting hints; copy/save the log if needed.
   Retry (try another cable/USB port if necessary). If the device is now in DFU mode, follow the FAQ below.
   A failed write does not erase your music.

> If the app shows **DFU mode (05ac:1233)**: in Finder hold **Option** and click Restore, pick the matching
> IPSW (or use iTunes) and wait until it fails with **1430**. Do **not** unplug; return to the app and click
> Re-check. The device will now be in WTF/SCSI mode (`05ac:1303`) and ready to flash. This step only uploads
> Apple's WTF recovery image into RAM so the device exposes its SCSI interface.

![Restore finished](docs/screenshots/success.png)

---

## FAQ

**Will this fix my error 1430?**
Yes, that is the target scenario. 1430 comes from type 0 failing with 4 KB chunks; this tool writes
Firmware with the 16 KB chunks the device accepts, and uses the validated 4 KB chunks for Bootloader.

**The app says DFU mode — what now?**
See the box above: start a restore in Finder (Option-click Restore) / iTunes with the matching IPSW until it
fails with 1430, then click Re-check in the app without unplugging.

**My device reports family 135 / 136 — does it work?**
The app downloads the matching firmware automatically, but 135/136 are not tested on hardware (the UI labels
them as untested). Family 134 is the validated one.

**Does it support other iPods?**
No. Only FamilyID 133 with UpdaterFamilyID 134/135/136 (iPod shuffle 4). Everything else is refused before
any write.

**Will it erase my music?**
The tool only writes the hidden firmware area; it does not format. Data already erased by a previous
iTunes/Finder restore cannot be recovered by this tool — back up first.

**Do I need admin rights / to disable SIP / install drivers?**
No. A normal user can obtain exclusive access through IOKit's `SCSITaskUserClient` and send the vendor SCSI
commands (verified).

**Why does macOS warn about an unidentified developer / damaged app?**
The app is ad-hoc signed and not notarized. Right-click Open, allow it in System Settings, or remove the
quarantine attribute with the `xattr` command above.

**Why macOS only?**
Only the macOS path has been validated end-to-end on real hardware. Windows has unresolved driver/exclusive
access issues and Linux is unverified, so 0.1.0 ships macOS only rather than offering an unproven path.
A Windows porting handoff guide is available at [docs/WINDOWS_PORT.md](docs/WINDOWS_PORT.md) (unverified, for reference).

**Where does the firmware come from?**
From Apple's official CDN, exactly like Finder/iTunes. The repository and app contain no Apple firmware bytes;
SHA-256 digests of the IPSW and its Bootloader/Firmware members are pinned in the source.

**What if writing fails halfway — will it brick?**
The device was already in a non-booting state and can be put back into WTF/SCSI mode the same way.
Unplug it, wait 5 seconds, plug it back in and retry; if it enumerates as DFU again, let Finder/iTunes upload
WTF until error 1430 first. Do not unplug during a write (the app blocks quitting while flashing).

---

## How it works (short version)

```
iPod shuffle 4 (WTF/SCSI, 05ac:1303)
        │  IOKit SCSITaskUserClient (iPodUserClientDevice)
        ▼
INQUIRY + VPD 0xC0..0xD0 → SysInfoExtended XML → UpdaterFamilyID (134/135/136)
        │
        ▼  download + verify Apple IPSW → extract Bootloader.rb3 + Firmware.MSE
C6 90 open(type=1, len=135168) → C6 91 × 33 @4096 → C6 92 close
C6 90 open(type=0, len=2916352) → C6 91 × 178 @16384 → C6 92 close
C6 31 reset
```

Full protocol, VPD layout, raw CDB bytes, reverse-engineering method and failure analysis:
**[docs/PROTOCOL.md](docs/PROTOCOL.md)** (Chinese).

---

## Build from source

Requires Xcode command line tools (`swiftc`, `codesign`, `hdiutil`) and the system `curl`.

```sh
git clone https://github.com/Hu3yLin/ipod-shuffle-restore.git
cd ipod-shuffle-restore

make                 # build the CLI and run host-side unit tests
make app             # build the universal app, ad-hoc sign, create dist/*.dmg and the CLI tarball
make test-full IPSW=/path/to/iPod_134.1.0.1.ipsw   # also verify a real IPSW
```

Outputs:

```
build/iPod Shuffle Restore.app
dist/iPod-Shuffle-Restore-0.1.0.dmg
dist/ipod-shuffle-restore-0.1.0-macos.tar.gz
```

### CLI

```sh
ipod-shuffle-restore info              # read-only device status
ipod-shuffle-restore info --json       # JSON output (used by the app)
ipod-shuffle-restore info --quick      # only enumerate USB/SCSI presence, no exclusive access
ipod-shuffle-restore restore --dry-run # probe, fetch/verify firmware, print plan, write nothing
ipod-shuffle-restore restore           # interactive confirm, write and reset
ipod-shuffle-restore restore --yes     # non-interactive (advanced)
```

Options: `--ipsw PATH` (use a local unmodified Apple IPSW), `--cache-dir DIR`,
`--chunk1 N` / `--chunk0 N` (defaults 4096 / 16384 — the validated values), `--events` (machine-readable
`ISR_EVENT {...}` progress lines for the GUI).

### Building on Windows

Requires MinGW-w64 (the portable [w64devkit](https://github.com/skeeto/w64devkit) works without admin).

```sh
# Git Bash or w64devkit bash
./scripts/build_windows.sh          # build CLI + GUI and run the unit tests
./scripts/build_windows.sh release # also stage release/windows-x64/ with SHA256SUMS-win-x64.txt
W64DEVKIT_BIN=/path/to/w64devkit/bin ./scripts/build_windows.sh
```

Outputs: `ipod-shuffle-restore-win-x64-tui.exe` (console CLI), `ipod-shuffle-restore-win-x64-gui.exe` (Win32 GUI with an
embedded requireAdministrator + Common Controls v6 manifest) and the static copies under
`release/windows-x64/`. The Windows transport is `src/scsi_windows.c` (SPTI
`IOCTL_SCSI_PASS_THROUGH_DIRECT`); the GUI is `src/gui_windows.c`, which drives the CLI helper through
`info --json` and `restore --events`.

---

## Tests and validation

- `make test`: **497 host-side assertions**, all passing, no iPod needed.
  - SHA-256 / CRC-32 vectors; XML plist parsing; ZIP (stored + deflate) extraction.
  - With a mock SCSI transport: byte-exact CDB sequences for Bootloader 33×4096 and Firmware 178×16384,
    zero padding, reset, and the type-0 failure at `0xC000`.
  - VPD `0xC0` index + `0xC2..` page assembly into SysInfoExtended.
- `make test-full IPSW=...`: additionally verifies a real `iPod_134.1.0.1.ipsw` (IPSW SHA-256, manifest,
  Bootloader/Firmware extraction and hashes) — **502 assertions** pass.
- Real hardware (2026-12-20): iPod shuffle 4, 2 GB, UpdaterFamilyID 134, firmware 1.0.1 — Bootloader 33 chunks,
  Firmware 178 chunks, reset; the device mounted as `IPOD` and played normally again.
  (Screenshots use a redacted demo serial.)
- Windows (GCC 16.2 / w64devkit, x86-64): `scripts/build_windows.sh` builds cleanly and
  `tests/test_core.exe` passes **497 assertions**; `test-full` against the real `iPod_134.1.0.1.ipsw`
  passes **502 assertions** (including download via `curl.exe`, SHA-256 and extraction checks).
  A real-hardware write on Windows is still unverified — see `docs/WINDOWS_PORT.md`.

## Layout

```
app/            SwiftUI UI sources and Info.plist
src/            C core: SCSI transports (scsi_macos.c / scsi_windows.c), protocol, IPSW download/extract/verify,
                CLI, gui_windows.c (Win32 GUI)
include/        isr.h and puff.h (zlib license)
docs/           PROTOCOL.md, WINDOWS_PORT.md and UI screenshots
tests/          unit tests and fixtures
scripts/        build_app.sh (DMG packaging), build_windows.sh (Windows build), make_icon.py
assets/         AppIcon.icns, windows/ (UAC manifest, resource scripts)
release/        windows-x64/: ready-to-run Windows executables and usage notes
.github/        CI workflow
Makefile        macOS build
Makefile.win    Windows build (MinGW-w64)
```

## Credits

- Protocol discovered by disassembling Apple's `iPodUpdater.framework` and validated on real hardware.
- VPD page layout references public documentation/code from libgpod / RockWheel and similar projects.
- DEFLATE decompression uses Mark Adler's **puff** (zlib license).

## License

[MIT](LICENSE) © 2026 Hu3yLin. Apple, iPod, iTunes and macOS are trademarks of Apple Inc. This project is
unofficial and not affiliated with Apple.
