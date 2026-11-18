# GameDiary PPSSPP

Official native plugin (`.prx`) for **PPSSPP**, providing automatic playtime tracking and session recording directly within the emulator on Windows, Linux, macOS, and Android.

> [!IMPORTANT]
> **Plugin-Only Architecture**: GameDiary PPSSPP operates 100% autonomously inside PPSSPP. No companion applications, daemons, background services, or WebSocket clients are required.

---

## Features

- **Zero Configuration**: Extract to `PSP/PLUGINS/GameDiaryPPSSPP/`, enable plugins in PPSSPP, and play.
- **Dual-Clock Telemetry**: Differentiates active human gameplay from emulator pause menus, lost window focus, fast-forward, slow-motion, and Android background suspension.
- **Save State & Rewind Resilience**: Append-only journal architecture prevents data loss or record overwrites when save states are loaded.
- **Crash & Power-Loss Immunity**: Atomic 32-byte self-contained slices with CRC32 protection and torn-write recovery.
- **Canonical Schema v3 Binary Parity**: Generates database files (`games.dat`, `sessions.dat`) compatible with the GameDiary Homebrew viewer (`EBOOT.PBP`) and Web Dashboard.

---

## Directory Structure

```
GameDiaryHomebrew/ppsspp/
├── Makefile             # Independent GitHub Actions CI build
├── include/
│   ├── common/
│   │   └── db_schema.h           # Canonical Schema v3 & Journal definitions
│   ├── ppsspp/
│   │   └── ppsspp_emu_api.h      # PPSSPP HLE devctl definitions
│   └── poc_tests.h               # Test harness definitions
├── src/
│   ├── main.c                    # PRX module entry points (module_start, module_stop)
│   └── poc_tests.c               # Proof of Concept validation test routines
├── tests/
│   └── test_poc_validation.py    # Automated host validation test suite (46 tests)
├── docs/
│   ├── API_SUPPORT_MATRIX.md     # Comprehensive HLE API compatibility matrix
│   └── POC_TEST_REPORT.md        # Technical validation & test results report
├── plugin.ini                     # Official PPSSPP plugin configuration
├── exports.exp                    # User-mode PRX exports definition
├── Makefile                       # Standalone PSPSDK build script
└── README.md
```

---

## Testing & Validation

To run the automated validation test suite:

```bash
python tests/test_poc_validation.py
```

All 46 tests validate binary layout, SFO/PBP parsing, dual-clock telemetry, save-state rollbacks, torn writes, and database consolidation.

---

## Building the Plugin

Using the PSPSDK (or Docker `pspdev/pspdev:latest`):

```bash
make clean
make
```

Output: `GameDiaryPPSSPP.prx`

---

## Installation

1. Copy `GameDiaryPPSSPP.prx` and `plugin.ini` to:
   ```
   ms0:/PSP/PLUGINS/GameDiaryPPSSPP/
   ```
2. In PPSSPP, navigate to **Settings** $\rightarrow$ **System** $\rightarrow$ **Enable plugins** and set to **ON**.
3. Launch your games. GameDiary will automatically record playtime into:
   ```
   ms0:/PSP/SAVEDATA/GAMEDIARY/
   ```
