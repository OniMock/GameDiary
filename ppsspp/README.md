# GameDiary PPSSPP

Official native plugin (`.prx`) for **PPSSPP**, providing automatic playtime tracking and session recording directly within the emulator on Windows, Linux, macOS, and Android.

> [!IMPORTANT]
> **Plugin-Only Architecture**: GameDiary PPSSPP operates 100% autonomously inside PPSSPP. No companion applications, daemons, background services, or WebSocket clients are required.

---

## Features

- **Zero Configuration**: Extract `GameDiaryPPSSPP.zip` into your PPSSPP `PSP/` directory, enable plugins in PPSSPP, and play.
- **Dual-Clock Telemetry**: Differentiates active human gameplay from emulator pause menus, lost window focus, fast-forward (*Turbo Civil Cap*), slow-motion (`>= 4%` floor), and host/Android suspension.
- **Save State & Rewind Resilience**: Append-only journal architecture (`64-byte` `JournalRecordV2` slices with IEEE 802.3 CRC32) prevents data loss or record overwrites when save states are loaded.
- **Crash & Power-Loss Immunity**: Atomic 30-second journal slices with multi-tier boot recovery (`games.dat`, `sessions.dat`, `session_counter.dat`, `runtime_marker.dat`).
- **Hotkey & OSD**: Hold `L+R+SELECT` for 2 seconds to toggle tracking on/off, with on-screen banner rendering over both GE/VRAM and CPU framebuffers.
- **Canonical Schema v3 Binary Parity**: Generates database files (`games.dat`, `sessions.dat`) compatible with the GameDiary Homebrew viewer (`EBOOT.PBP`) and Web Dashboard.

---

## Directory Structure

```
GameDiaryHomebrew/ppsspp/
├── Makefile             # Standalone PSPSDK PRX build script
├── include/             # Plugin, clock, journal, recovery, and OSD headers
├── src/                 # Plugin source modules (main.c, tracker_core.c, osd_notification.c, etc.)
├── tests/               # C99 host unit/integration suite, PoC validation, and coverage gate tests
├── docs/                # Architecture, API support matrix, and PoC/homologation reports
├── plugin.ini           # Official PPSSPP plugin configuration
├── exports.exp          # User-mode PRX exports definition
└── README.md
```

---

## Testing & Validation

Run the PoC validation suite, the C99 host suite with coverage, and the two-tier Coverage Quality Gate:

```bash
python3 tests/test_poc_validation.py
cd tests && sh run_coverage.sh
cd ../.. && python3 .github/scripts/check_ppsspp_coverage.py --min-line 98.0 --min-func 100.0 --min-branch 75.0
python3 -m unittest -v ppsspp/tests/test_check_ppsspp_coverage.py
```

- `test_poc_validation.py`: 145 tests covering binary layouts, SFO/PBP parsing, dual-clock telemetry, rollbacks, torn writes, and consolidation.
- `tests/run_coverage.sh`: 262 C99 unit and integration tests across all 18 portable Tier 1 modules and 2 Tier 2 integration elements.

---

## Building the Plugin

Using the PSPSDK (or Docker `pspdev/pspdev:latest`):

```bash
make clean && make
```

Output: `GameDiaryPPSSPP.prx`

---

## Installation

1. Copy `GameDiaryPPSSPP.prx` and `plugin.ini` to:
   ```
   ms0:/PSP/PLUGINS/GameDiaryPPSSPP/
   ```
2. Enable the plugin in `ms0:/PSP/PLUGINS/game.txt`:
   ```text
   ms0:/PSP/PLUGINS/GameDiaryPPSSPP/GameDiaryPPSSPP.prx 1
   ```
3. In PPSSPP, navigate to **Settings** $\rightarrow$ **System** $\rightarrow$ **Enable plugins** and set to **ON**.
4. Launch your games. GameDiary stores databases, journals, icons, and logs in:
   ```
   ms0:/PSP/COMMON/GameDiary/
   ```

## Known Limitations

- **Android `st_mtime` resolution:** File timestamp probing on Android has `1s` granularity.
- **Low-speed hotkey polling:** Below `0.20x` emulation speed (such as software-rendered AVDs), `L+R+SELECT` 2s holds may be missed.
- **Windows `MAX_PATH`:** Host paths longer than `260` characters prevent PPSSPP from opening games or sidecar `ICON0.PNG` files.
- **Abrupt close (`WM_CLOSE`):** Any `< 30s` unflushed tail slice is discarded on abrupt process termination to preserve journal integrity.
