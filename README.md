<div align="center">

[![Build Status](https://img.shields.io/github/actions/workflow/status/OniMock/GameDiary/build.yml?branch=main)](https://github.com/OniMock/GameDiary/actions)
[![Tests Status](https://img.shields.io/github/actions/workflow/status/OniMock/GameDiary/test.yml?branch=main&label=Tests)](https://github.com/OniMock/GameDiary/actions/workflows/test.yml)
[![codecov](https://codecov.io/gh/OniMock/GameDiary/branch/main/graph/badge.svg)](https://codecov.io/gh/OniMock/GameDiary)
[![Version](https://img.shields.io/github/v/tag/OniMock/GameDiary?label=Version)](https://github.com/OniMock/GameDiary/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform: PSP & PPSSPP](https://img.shields.io/badge/Platform-PSP%20%7C%20PPSSPP-informational.svg)](https://www.ppsspp.org/)

![Language: C](https://img.shields.io/badge/Language-C-orange.svg)
[![Official Website](https://img.shields.io/badge/Official_Website-GameDiary_PSP-111111?style=flat&logo=firefoxbrowser&logoColor=white)](https://gamediary.onimock.com/)
[![GameBrew Wiki](https://img.shields.io/badge/GameBrew-Wiki-E9711C?style=flat&logo=wikipedia&logoColor=white)](https://www.gamebrew.org/wiki/GameDiary_PSP)
[![PSPunk](https://img.shields.io/badge/PSPunk-Homebrew-E30016?style=flat&logo=playstation&logoColor=white)](https://www.pspunk.com/psp-homebrew/)
[![Compatibility List](https://img.shields.io/badge/Compatibility_List-Tested_Games-34A853?style=flat&logo=google&logoColor=white)](https://docs.google.com/spreadsheets/d/1rcNE7YMPR731JNituGIee5ARop7di-FBcygmstWmvJk/edit?usp=sharing)

![GitHub stars](https://img.shields.io/github/stars/OniMock/GameDiary?style=social)
![GitHub issues](https://img.shields.io/github/issues/OniMock/GameDiary)
![GitHub last commit](https://img.shields.io/github/last-commit/OniMock/GameDiary)
[![GitHub downloads](https://img.shields.io/github/downloads/OniMock/GameDiary/total)](https://github.com/OniMock/GameDiary/releases/latest)

  <img src="./assets-src/logo.png" width="400" />

# GameDiary

> Your handheld gaming history, beautifully tracked.

### [GameDiary PSP Official Website](https://gamediary.onimock.com/) | [Download](https://gamediary.onimock.com/download) | [Stats Dashboard](https://gamediary.onimock.com/stats) | [Web Tools](https://gamediary.onimock.com/tools) | [Video Tutorial](https://www.youtube.com/watch?v=S2e6iIoxfpM)

</div>

**GameDiary** is a seamless background playtime tracker and stats visualizer for the PlayStation Portable. It bridges the gap between retro hardware and modern ecosystems by automatically building a premium, localized dashboard of your gaming habits.

---

## Table of Contents

1. [Overview](#overview)
2. [Features](#features)
3. [Compatibility List](#compatibility-list)
4. [Official Website, Stats & Web Tools](#official-website-web-tools)
5. [Screenshots / UI](#screenshots--ui)
6. [How It Works](#how-it-works)
7. [Installation](#installation)
8. [Usage](#usage)
9. [Project Structure](#project-structure)
10. [Configuration](#configuration)
11. [Development](#development)
12. [Plugin Details](#plugin-details)
13. [Roadmap](#roadmap)
14. [Contributing](#contributing)
15. [Support](#support)
16. [License](#license)
17. [Credits](#credits)
18. [Author](#author)

---

## <a id="overview"></a>Overview

**GameDiary** is a background tracking plugin (PRX) and a premium user-mode application (EBOOT) for the PlayStation Portable (PSP) and the **PPSSPP emulator**.

It exists to give retro handheld power-users modern, console-like play tracking capabilities. GameDiary automatically monitors the games you play (native PSP titles, homebrews, and PS1 classics via POPS), records your session lengths, extracts the game icons behind the scenes, and presents all your gaming statistics in a beautiful, modern, and fluid UI on real hardware as well as on PC/Android via PPSSPP.

**Key Benefits:**

- Never lose track of your gaming hours across real PSP hardware and PPSSPP.
- Revisit your gaming history via rich, data-driven graphs.
- Works entirely in the background without affecting game or emulator performance.
- Seamlessly export your history to JSON or sync directly to the web companion using on-screen QR codes.

---

## <a id="features"></a>Features

### Core

- **Seamless Background Tracking**: Minimal footprint kernel plugin starts silently with your games and records your playtime accurately.
- **Dedicated PPSSPP Support**: Features an optimized tracking plugin (`GameDiaryPPSSPP.prx`) specifically engineered for the PPSSPP emulator, utilizing non-allocating streaming I/O, cooperative shutdown barriers, and instant session consolidation.
- **Automatic Icon Management**: Automatically extracts `ICON0.PNG` from EBOOTs and ISOs for a rich visual diary without manual scraping.

### UI / UX

- **Premium User Interface**: Fluid carousel navigation, smooth transitions, depth-sorted overlapping icons, and dynamic backgrounds designed to feel like a native PSP OS experience.
- **Detailed Play Statistics**: View individual playtime for every game, total accumulated playtime across your entire library, session history, and detailed activity graphs.
- **Clean and Scalable Text Rendering**: Sharp and readable interface text at any size with full support for multiple languages and character sets.
- **Direct Web Sync & QR Codes**: Instant web export with on-screen QR codes linking directly to the companion web app at [gamediary.onimock.com](https://gamediary.onimock.com/).

### System

- **Global Internationalization (i18n)**: Fully localized in English, Spanish, Portuguese, Russian, German, French, Italian, Japanese and Chinese with automatic language detection based on PSP system settings.
- **POPS & Homebrew Compatibility**: Reliable tracking and icon parsing for PlayStation 1 classics (POPS) and homebrew EBOOTs.

---

## <a id="compatibility-list"></a>Compatibility List

Curious if your favorite game is supported? We maintain an actively updated **[Community Compatibility List (Google Sheets)](https://docs.google.com/spreadsheets/d/1rcNE7YMPR731JNituGIee5ARop7di-FBcygmstWmvJk/edit?usp=sharing)**.

This spreadsheet contains all UMDs, PS1 classics, and Homebrews tested by us and other users. You can also contribute by testing games and adding them to the list!

---

## <a id="official-website-web-tools"></a>Official Website, Stats & Web Tools

Extend your GameDiary experience with the **[GameDiary PSP Official Web App](https://gamediary.onimock.com/)**, designed to explore, visualize, and manage your collection beyond the handheld console.

By using the **Backup / Export** feature in the PSP application, you generate a `backup.json` file (located in `ms0:/PSP/COMMON/GameDiary/backup.json`) that unlocks the full desktop and mobile web companion:

### 📊 [Interactive Stats & Analytics Dashboard](https://gamediary.onimock.com/stats)
- **Comprehensive KPI Overview**: Real-time breakdown of total playtime, games tracked, total session count, average session length, peak playtime hours, and most active gaming days.
- **Platform & Time Breakdown**: Compare PSP vs. PS1 playtime distribution and track your monthly playtime evolution over time.
- **Complete Top Rankings**:
  - Full catalog listing with **canonical global rank numbering** (`#1`, `#2`, `#15`...) preserved across searches and alternate sorting.
  - Multi-criteria sorting options:
    - **Most Played**: Highest accumulated playtime.
    - **Least Played**: Lowest accumulated playtime.
    - **Most Sessions**: Highest number of recorded gameplay sessions.
    - **Least Sessions**: Lowest number of recorded gameplay sessions.
    - **Last Played**: Most recently played titles.
  - Granular filtering by platform (**All**, **PSP**, **PS1**) and period (**All Time**, **Past Year**, **Past 30 Days**).
  - Instant accent-insensitive search by game title or Game ID.
  - High-performance virtualized scrolling supporting libraries with thousands of games smoothly.
- **Game Detail Modal**: Deep-dive into any title's history with session logs, first/last played dates, average duration, and longest continuous session.

### 🎨 [Share Card Studio](https://gamediary.onimock.com/stats)
Export and share high-resolution aesthetic graphic cards of your gaming journey:
- **5 Dynamic Templates**: *Top 5 Hall of Fame*, *Most Played Game*, *Library Overview*, *Gamer Retrospective*, and *Individual Game Card*.
- **3 Aspect Ratios**: Vertical (9:16 for Stories/TikTok/Reels), Square (1:1 for Feed/Discord), and Horizontal (16:9 for Twitter/Banners).
- **Interactive Game Selector**: Searchable virtualized combobox to instantly pick and render any game from your library.
- **100% Client-Side**: Rendered locally on HTML5 Canvas with instant PNG export.

### 🛠️ [System Tools Suite](https://gamediary.onimock.com/tools)
- **[Visual Database Editor](https://gamediary.onimock.com/tools/game_sessions)**: A premium web-based editor to inspect, manually add, adjust, or remove individual game sessions on an interactive visual timeline.
- **[Database Merge Tool](https://gamediary.onimock.com/tools/db_merge)**: Safely combine multiple `backup.json` files from different Memory Sticks, PSP models, or backup archives into a single unified database without duplicate sessions or lost history.
- **[Data Management & Backup Suite](https://gamediary.onimock.com/tools/data_management)**: 100% offline-first local storage (IndexedDB), backup replacement/merging, clean `backup.json` exports, and complete ZIP package downloads bundled with your game cover icons (`icons/`).

### 🌐 Global Internationalization
The entire web platform is natively localized in 9 languages with automatic detection: **English, Portuguese (pt-BR), Spanish, German, French, Italian, Simplified Chinese, Japanese, and Russian**.

> [!TIP]
> Go to **Settings > Backup** in the app to generate `backup.json` for manual web upload, or select **Export Web** to generate a direct on-screen QR Code that instantly links and transfers your data to the web tools.

## <a id="screenshots--ui"></a>Screenshots / UI

<p align="center">
  <img src="./.github/sources/output.gif" width="360" />
</p>

|                             Home / Carousel                              |                        Session Statistics                        |
| :----------------------------------------------------------------------: | :--------------------------------------------------------------: |
| ![Carousel Screen Placeholder](./.github/sources/carousel_game_list.png) |     ![Stats Screen Placeholder](./.github/sources/stats.png)     |
|       _Fluid infinite-scrolling game carousel with depth sorting._       | _Detailed left-aligned session statistics with playtime graphs._ |

---

## <a id="how-it-works"></a>How It Works

GameDiary operates in two layers:

1. Kernel Plugin (PRX)
   - Tracks game sessions in real-time
2. User Application (EBOOT)
   - Reads and visualizes collected data

## <a id="installation"></a>Installation

### Requirements

- A PlayStation Portable (PSP 1000/2000/3000 or Go).
- Custom Firmware (CFW) installed (such as PRO, ME, or ARK-4).
- A Memory Stick (or MicroSD to MS adapter).

### Folder Preparation

Ensure you have the latest release downloaded from the [Releases](https://github.com/OniMock/GameDiary/releases) page. The release contains two main components: the App and the Plugin.

### 1. Installing the Plugin (Tracker)

1. Copy the `GameDiary.prx` file to your `SEPLUGINS` folder on your memory stick (`ms0:/SEPLUGINS/` or `ef0:/SEPLUGINS/` for PSP Go).
2. Enable plugin:
   - For ARK-4:

     > ⚠️ **PSP Go Users**
     > If you are using the PSP Go internal storage, replace `ms0:/` with `ef0:/` in all paths.
     - Open `ms0:/SEPLUGINS/plugins.txt` in a text editor.
     - Add the following line to enable tracking for PSP games:

     ```text
     psp, GameDiary.prx, on
     ```

     - To enable PS1 games tracking also add the following line:

     ```text
     ps1, GameDiary.prx, on
     ```

     - To enable Homebrew tracking also add the following line:

     ```text
     game, GameDiary.prx, on
     ```

   - For other CFWs:

     > ⚠️ **PSP Go Users**
     > If you are using the PSP Go internal storage, replace `ms0:/` with `ef0:/` in all paths.
     - Enable for PSP games and Homebrew:
       Add to `ms0:/seplugins/game.txt`:

       ```
       ms0:/seplugins/GameDiary.prx 1
       ```

     - Enable for PS1 games:
       Add to `ms0:/seplugins/pops.txt`:
       ```
       ms0:/seplugins/GameDiary.prx 1
       ```

3. Restart your PSP (or reset VSH).

### 2. Installing the Application (Viewer)

1. Extract the `GameDiary` app folder.
2. Navigate to `ms0:/PSP/GAME/`.
3. Copy the `GameDiary` folder there. Your absolute path should look like `ms0:/PSP/GAME/GameDiary/EBOOT.PBP`.

### 3. Installing on PPSSPP (Emulator)

GameDiary features an all-in-one release package specifically designed for PPSSPP: `GameDiaryPPSSPP.zip`. It bundles both the dedicated background tracking plugin (`GameDiaryPPSSPP.prx`) and the visualizer app (`EBOOT.PBP`).

1. Download `GameDiaryPPSSPP.zip` from the [Releases](https://github.com/OniMock/GameDiary/releases) page.
2. Locate your PPSSPP Memory Stick root directory (e.g., `Documents/PPSSPP/` on Windows, or the parent directory of `PSP/` in your PPSSPP home directory).
3. Extract `GameDiaryPPSSPP.zip` directly into that root directory.
   - This automatically installs:
     - Plugin: `PSP/PLUGINS/GameDiaryPPSSPP/GameDiaryPPSSPP.prx` (and `plugin.ini`)
     - App: `PSP/GAME/GameDiary/EBOOT.PBP`
4. Enable the plugin:
   - Add the following line to `PSP/PLUGINS/game.txt`:
     ```text
     ms0:/PSP/PLUGINS/GameDiaryPPSSPP/GameDiaryPPSSPP.prx 1
     ```
   - (Optional) You can also enable or inspect plugins directly in PPSSPP under **Settings > Tools > Developer Tools > Load custom plugins**.
5. Launch **GameDiary** from PPSSPP's homebrew list to view your playtime statistics and charts anytime!

**Compatibility & Known Limitations (PPSSPP):**
- Validated on **PPSSPP v1.20.4** (Windows x64 and Android 16 AVD). Physical Android hardware (`100%` speed, Turbo `>200%`, and GE/VRAM open-world rendering) has not been tested on a physical device yet.
- On Android, filesystem `st_mtime` has `1s` resolution, and hotkey polling (`L+R+SELECT` held for 2s) can miss holds below `0.20x` emulation speed.
- On Windows, host paths exceeding `MAX_PATH` (`260` characters) prevent PPSSPP from opening games or sidecar `ICON0.PNG` files.
- Closing PPSSPP abruptly via `WM_CLOSE` discards any `< 30s` unflushed tail slice to keep the journal crash-safe.

---

## <a id="usage"></a>Usage

### Launching the App

Simply navigate to your PSP's **Game** menu on the XMB and launch **GameDiary** like any other homebrew.

### Controls

| Button                     | Action                                                  |
| :------------------------- | :------------------------------------------------------ |
| **D-Pad Left/Right**       | Navigate carousel / Change tabs                         |
| **Analog Stick**           | Smooth scrolling through the game carousel              |
| **Cross (X) / Circle (O)** | Confirm / Back (Respects your PSP's X/O region setting) |
| **Square (□)**             | Toggle Game Category filter                             |
| **START**                  | Open Main Dashboard Menu                                |
| **SELECT**                 | Open Settings Menu (Language, Support, About)           |
| **L-Trigger**              | Open context-sensitive Help Popup                       |

### Example Workflows

1. **Playing a game**: Boot up a UMD or ISO. The plugin silently detects the game ID, extracts the icon if missing, and begins tracking your playtime.
2. **Reviewing stats**: Run the GameDiary Application from the XMB. Scroll through the carousel to find your game, hit **X** (or **O**) to view your weekly and all-time playtime statistics.
3. **Exporting to the Web**: Use **Backup > Export to Web (QR Code)** to generate a QR Code on your PSP screen and instantly import your library into the web dashboard.

### Cloud Backup & QR Code Transfer

You can export your game tracking history directly to the [GameDiary Web App](https://gamediary.onimock.com) without connecting your PSP to a PC via USB:

1. Open **GameDiary** on your PSP and press **SELECT** to open Settings.
2. Navigate to **Backup > Export to Web (QR Code)**.
3. The app connects to your configured Wi-Fi network and uploads your `backup.json` to the temporary transfer service.
4. A QR Code and an 8-character code will appear on screen. Scan the QR code with your phone or visit `https://gamediary.onimock.com?import=YOUR_CODE`.
5. The web app presents an incoming summary of your games and sessions and lets you choose between **Merge** and **Replace**.

#### 📶 PSP Wi-Fi & Network Troubleshooting

The PlayStation Portable wireless hardware (introduced in 2004) has specific networking constraints:

- **2.4 GHz Band Only (802.11b)**: The PSP only supports 2.4 GHz Wi-Fi using the legacy 802.11b standard (max 11 Mbps). It cannot detect or connect to 5 GHz networks.
- **Supported Security Modes**: The PSP natively supports **Open (Unsecured)**, **WEP**, and **WPA-PSK (TKIP)**. It does **not** support modern **WPA3** or **WPA2-Enterprise**.
- **WPA2-AES Incompatibility**: Modern routers configured exclusively for WPA2-AES (CCMP) or WPA3 will prevent the PSP from associating or completing the DHCP handshake.
- **Recommended Solutions**:
  - **Smartphone Mobile Hotspot**: The easiest and most convenient option is to enable a temporary 2.4 GHz mobile hotspot on your smartphone with WPA/WPA2-Personal security (or a temporary open network), perform the backup transfer, and then disable the hotspot.
  - **Router Guest Network**: If configuring your home router, create an isolated 2.4 GHz guest network with 802.11b/g compatibility and WPA/WPA2 mixed mode.

> [!WARNING]
> Never permanently lower the security of your primary home router to WEP or disable encryption for your main network. Using deprecated protocols like WEP or unsecured open Wi-Fi exposes your local network to security risks. Always use an isolated guest network or a temporary mobile hotspot for PSP transfers.

---

## <a id="project-structure"></a>Project Structure

A clean, modular architecture separating kernel plugin operations from user-mode presentation.

```
GameDiary/
├── Makefile                # Build orchestration
├── assets/                 # Icons, backgrounds, and font source files. Used resources for the application
├── assets-src/             # Editable source assets (e.g., SVGs, ICON0.png) used to build and export final application resources
├── lib/                    # Third-party libraries and external dependencies (qrcodegen, etc.)
├── obj/                    # Intermediate build files (.o) generated during compilation (not committed to the repository)
├── include/                # Shared headers and public APIs
├── ppsspp/                 # Dedicated PPSSPP Emulator Plugin (PRX) & Test Suite
│   ├── src/                # PPSSPP-optimized tracking, recovery and streaming I/O
│   ├── include/            # PPSSPP plugin interfaces and config
│   └── tests/              # 140 automated host tests with mock PSP kernel
├── src/
│   ├── app/                # User-mode UI Application (EBOOT)
│   │   ├── audio/          # Audio management
│   │   ├── config/         # Configuration management
│   │   ├── data/           # Data management
│   │   ├── i18n/           # Internationalization routines and language logic
│   │   ├── render/         # Graphics, font rendering (MSDF), and components
│   │   ├── ui/             # UI components and screens
│   │   └── main.c          # Application entry point
│   │
│   ├── plugin/             # Kernel-mode Tracking Plugin (PRX)
│   │   ├── hooks/          # API hooks for thread & I/O interception
│   │   └── main.c          # Plugin entry point
│   │
│   └── common/             # Shared logic (Data logging, parser utilities)
├── tests/                  # Automated unit, integration, and regression test suite with mock PSP SDK
└── tools/                  # Build and asset processing tools (e.g., resource and font converters)
```

---

## <a id="configuration"></a>Configuration

GameDiary data is stored inside the `ms0:/PSP/COMMON/GameDiary/` directory to keep your Memory Stick tidy.

- `games.dat`: Master database mapping game IDs to playtime statistics.
- `sessions.dat`: Session log for each game.
- `config.dat`: User-defined preferences. You can override system language strings or toggle UI features here.
- `icons/`: Cloned icons representing your played games, automatically managed by the plugin.
- `plugin.dat`: Plugin runtime options, shared between the PRX and the App. Stores whether the **in-game hotkey** (`L+R+SELECT`) is enabled, whether **automatic icon capture** is active, and which content types the plugin records (**PSP games**, **PS1**, **Homebrew**, **PSP/APP**, **Unknown**). Missing or invalid file is treated as hotkey off, icons on, and all capture types on. Older files without the capture fields keep every type enabled.
- `tracker.dat`: Game blocklist used by the plugin. When the hotkey is active and the user toggles tracking off for the current game, that game ID is written here so the plugin skips it on future boots. Automatically managed — no manual editing required.

### Hotkey Availability (L+R+SELECT)

The hotkey is only available after the plugin finishes its startup settle phase, which varies by game type:

| Game Type               | Typical Wait                                       |
| :---------------------- | :------------------------------------------------- |
| **ISO / CSO**           | 15 to 46 seconds after the game boots              |
| **Homebrew / Ports**    | 15 to 46 seconds after the game boots              |
| **UMD (physical disc)** | 45 to 15+46\*16 = 781 seconds after the game boots |
| **PS1 / POPS**          | 15 to 46 seconds after the game boots              |

During the initial boot wait time, pressing `L+R+SELECT` will do **absolutely nothing** (no message or action) because the plugin thread is sleeping (`sceKernelDelayThread`) and not polling inputs. The **"Please wait…"** notification is only displayed in rare cases if the settle phase has fully finished but the game metadata remains unresolved (e.g. while a slow UMD disc is still attempting to read).

> [!WARNING]
> **Screen flicker on toggle notification**: When the tracker ON/OFF overlay is drawn, it is redrawn every VBlank (~60 Hz) for its display duration. Because the overlay writes directly to the PSP framebuffer from a background kernel thread, some games that update the screen aggressively may cause a brief **flicker or visual artifact** while the notification is visible. This is a known hardware-level limitation and does not affect gameplay or tracking accuracy.

---

## <a id="development"></a>Development

GameDiary is built using the standard [pspdev implementation of the PSPSDK](https://github.com/pspdev/pspdev).

### Building Locally

1. Ensure `pspdev` is installed and the environment variables (`PSPSDK`, `PATH`) are configured.
2. Clone the repository:
   ```bash
   git clone https://github.com/OniMock/GameDiary.git
   cd GameDiary
   ```
3. Run `make` to compile both the PRX and EBOOT:
   ```bash
   make
   ```
4. The output will be in the `obj` folder.
5. EBOOT.PBP and GameDiary.prx will be in the root folder.

### Docker

Alternatively, use the official Docker image to compile without setting up local tools:

```bash
docker run --rm -it -v "${PWD}:/workspace" pspdev/pspdev Make clean all
```

### Running on Emulator (PPSSPP)

GameDiary provides first-class support for the [PPSSPP](https://www.ppsspp.org/) emulator across all platforms:
- **Viewer Application (`EBOOT.PBP`)**: Runs natively out of the box in `PSP/GAME/GameDiary/`.
- **Background Tracking Plugin (`GameDiaryPPSSPP.prx`)**: Tailored kernel PRX built specifically for PPSSPP's async I/O architecture and lifecycle, located in `ppsspp/`. To compile the PPSSPP plugin directly:
  ```bash
  cd ppsspp
  make clean && make
  ```
- **PPSSPP Automated Test & Coverage Suite**: 262 C99 unit/integration tests, 145 PoC validation tests (`ppsspp/tests/test_poc_validation.py`), and 18 coverage gate tests (`ppsspp/tests/test_check_ppsspp_coverage.py`), verifying cooperative shutdown, non-allocating streaming I/O, CRC32 consistency, OSD rendering, and boot recovery:
  ```bash
  python3 ppsspp/tests/test_poc_validation.py
  cd ppsspp/tests && sh run_coverage.sh
  cd ../.. && python3 .github/scripts/check_ppsspp_coverage.py --min-line 98.0 --min-func 100.0 --min-branch 75.0
  ```

### Automated Testing & Code Coverage

GameDiary features a comprehensive automated test suite capable of running on any standard PC (Linux, macOS, Windows) or CI environment without requiring physical PSP hardware.

- **PSP SDK Mock Harness**: Intercepts and simulates Sony PSP SDK kernel/user APIs (`sceIo*`, `sceKernel*`, `sceCtrl*`, `sceDisplay*`, `scePower*`), redirecting filesystem I/O to a safe sandboxed directory.
- **Continuous Coverage**: 118 unit and integration tests continuously monitored via [Codecov](https://codecov.io/gh/OniMock/GameDiary), alongside i18n key parity checks (`python3 .github/scripts/check_lang_keys.py`), verifying database schemas, endianness, time tracking & sleep heuristics, SFO parsing, backup/restore pipelines, and crash recovery.

#### Run Tests Locally

```bash
make -f tests/Makefile test
```

#### Measure Code Coverage (gcov / lcov)

```bash
make -f tests/Makefile clean
make -f tests/Makefile test COVERAGE=1
cd tests/build && gcov -n src/common/*.o src/plugin/*.o src/app/**/*.o
```

#### Run in Docker

```bash
docker run --rm -v "${PWD}:/workspace" -w /workspace alpine:latest sh -c \
  "apk add build-base python3 && make -f tests/Makefile test"
```

### CI & Release Process

Three GitHub Actions workflows handle validation, builds, and releases:

- **`.github/workflows/ppsspp.yml` (`Build GameDiary PPSSPP Plugin`)**: Runs in `pspdev/pspdev:latest` on `push`/`pull_request` to `main`/`master` (under `ppsspp/**`) or via `workflow_dispatch`. Executes `test_poc_validation.py`, `ppsspp/tests/run_coverage.sh`, enforces the two-tier Coverage Quality Gate (`check_ppsspp_coverage.py --min-line 98.0 --min-func 100.0 --min-branch 75.0`), builds `ppsspp/GameDiaryPPSSPP.prx` from source (`make -C ppsspp`), and uploads `GameDiaryPPSSPP-Plugin` (`GameDiaryPPSSPP.zip` containing `GameDiaryPPSSPP.prx` and `plugin.ini`).
- **`.github/workflows/test.yml` (`Automated Tests & Coverage`)**: Validates `check_lang_keys.py`, runs `make -f tests/Makefile test`, captures `lcov` coverage (`coverage_filtered.info`), and uploads `coverage-report`.
- **`.github/workflows/build.yml` (`Build GameDiary PSP`)**: Runs `check_lang_keys.py`, `tests/Makefile`, builds the PSP standard/debug binaries plus `make ppsspp`, and uploads `GameDiary`, `GameDiaryDebug`, and `GameDiaryPPSSPP` (`GameDiaryPPSSPP.prx`, `plugin.ini`, `EBOOT.PBP`). On `push` to `main`/`master`, if the tag `v<VERSION>` (from line 1 of `VERSION`, with codename on line 2) does not exist yet, it generates `version.json`, prepends `CHANGELOG.md` via `git-cliff`, and publishes the GitHub Release from `.github/release_body.md`.

Before cutting a new release, verify that `VERSION` is updated, `check_lang_keys.py` passes, `tests/Makefile` (`118/118`), `test_poc_validation.py` (`145/145`), `ppsspp/tests/run_coverage.sh` (`262/262`), and `check_ppsspp_coverage.py` all pass, and `make -C ppsspp` compiles cleanly.

---

## <a id="plugin-details"></a>Plugin Details

The tracking system relies on kernel thread manipulation and syscall hooks to calculate precise uptime accurately.

- **Tracking**: On game boot, the plugin initializes a monitor thread that synchronizes with the `sceKernelGetSystemTime` API, appending delta-time entries to disk upon shutdown or hibernation.
- **Isolation**: All file I/O operations inside `GameDiary.prx` use low-level `sceIo*` functions guarded by thread-safe mutexes to prevent crashes when interacting with active game threads.
- **Limitations**: Some homebrew that aggressively overwrites RAM boundaries or custom interrupts may temporarily pause tracking intervals.

---

## <a id="roadmap"></a>Roadmap

- [x] Background play tracking and database mapping.
- [x] MSDF font rendering with full Latin, Cyrillic, and CJK fallback chains.
- [x] Multi-language support (EN, PT, ES, RU, DE, FR, IT, JP, CN).
- [x] Auto-extraction of `ICON0.PNG` for PS1/POPS Eboots.
- [x] Context-sensitive help and standardized Helper popups.
- [x] Support Homebrew / Ports.
- [x] Beep sound effects.
- [x] Support older CFWs. (Tested in 6.61 PRO C2, 6.60 PRO B9....)
- [x] Official Website for tools.
- [x] Network-based version checker.
- [x] Expand UI features with Dark/Light Theme.
- [x] Export stats to JSON/CSV for external use.
- [x] Direct JSON export and on-screen QR Code synchronization to the official website (gamediary.onimock.com/tools).
- [x] Dedicated PPSSPP emulator support with background tracking plugin (GameDiaryPPSSPP).
- [x] Fix plugin for UMD games (GTA, etc).
- [ ] Ongoing maintenance, fixes, and compatibility improvements.

---

## <a id="contributing"></a>Contributing

We welcome contributions! Please adhere to the following guidelines:

1. **Architecture First**: Respect the separation between `app/` and `plugin/`. Avoid kernel functions in the user-mode app unless specifically bridged.
2. **Memory Mindful**: The PSP has limited RAM (32MB/64MB). Avoid unnecessary deep copies and dynamic allocation (`malloc`). Prefer stack allocation where safe.
3. **No C++**: The project is written in C, not C++. Please keep it that way.
4. **Design**: Design and code must be simple and efficient.
5. **Open a PR**: State clearly what your pull request fixes or implements. Ensure your code merges cleanly and builds under `pspdev`.

---

## <a id="support"></a>Support

If you like this project and want to support its continuous development, consider buying me a coffee or sending a crypto donation!

<table width="100%" cellspacing="0" cellpadding="0">
  <tr>
    <td align="left">
      <strong>Buy Me a Coffee</strong><br><br>
      <img src=".github/sources/qr_coffee.bmp" width="140"/>
    </td>
    <td align="right">
      <strong>Crypto Wallet (EVM)</strong><br><br>
      <img src=".github/sources/qr_wallet.bmp" width="140"/>
    </td>
  </tr>
</table>

## <a id="license"></a>License

This project is licensed under the [MIT License](LICENSE).

---

## <a id="credits"></a>Credits

- [pspdev](https://github.com/pspdev/pspdev) SDK and community for maintaining modern PSP toolchains.
- Developers of PRO / ARK-4 CFW for mapping the boundaries of modern PSP kernel development.
- Members of the Reddit [PSP](https://www.reddit.com/r/PSP/) community for testing, feedback, and support throughout development.
- [Gamebrew](https://www.gamebrew.org/wiki/GameDiary_PSP) and [PSPunk](https://www.pspunk.com/psp-homebrew/) for hosting and showcasing the project within the PSP homebrew scene.

## <a id="author"></a>Author

Developed by [OniMock](https://github.com/OniMock).

---
