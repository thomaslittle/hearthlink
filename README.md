# Hearthlink

An open-source OBS Studio plugin that brings Android TV and Google TV into OBS over ADB: screen capture, remote control, app launching, and file transfer.

> **Status:** Early version. Tested on one real TV so far (Android 12) with OBS Studio 33.0.3 on Windows: 1080p picture with hardware decoding, two sources on one connection, a remote key, listing and opening apps, 60 seconds on a still screen, and reconnecting by itself. Not yet checked: how TV sound plays and stays in sync, 60 fps, protected video, text entry, file push, and other TV models.
>
> **Licence:** Source: MIT. A built plugin links to OBS (GPL) and is shared under GPL-3.0-or-later terms. See [`LICENSE`](LICENSE), [`LICENSE-GPL-3.0.txt`](LICENSE-GPL-3.0.txt), and [`THIRD-PARTY.md`](THIRD-PARTY.md).

## Supported OBS Studio Versions

- **OBS Studio `33.0.3` and newer** (Windows x64 built and load-tested in portable OBS 33.0.3; core library and unit tests compile on Windows, Linux, and macOS).
- Uses the OBS 33+ plugin layout (`<plugins>/hearthlink/hearthlink.dll` and `<plugins>/hearthlink/data/manifest.json`).

## What Is Built

### 1. `"TV screen (Hearthlink)"` OBS Source
- **ADB device picker:** Lists Android TV / Google TV devices already connected over `adb` (never kills or restarts your existing `adb` server).
- **Direct `scrcpy-server` v5.2 integration:** Streams raw H.264/H.265 video (and optional Opus/AAC audio) over a per-session forwarded socket directly into OBS via `obs_source_output_video()` / `obs_source_output_audio()` — no extra desktop window to capture.
- **Hardware decoding:** Prefers hardware-accelerated video decoding via OBS's FFmpeg (`D3D11VA` on Windows) with software fallback.
- **Safe, non-surprising defaults:**
  - **TV audio capture is OFF by default.** When enabled, two modes are available:
    - *Keep TV speakers on (`audio_source=playback` + `audio_dup=true`)* — Android 13+ only; apps may opt out of playback capture.
    - *Capture all TV output (`audio_source=output`)* — captures system audio and **mutes the TV's own speakers while capturing**.
  - **TV state is preserved on stop:** `scrcpy-server` is started with `cleanup=true`, `stay_awake=false`, `show_touches=false`, `power_off_on_close=false`, `power_on=false`, and `clipboard_autosync=false`. On Windows, the server process runs inside a Job Object (`KILL_ON_JOB_CLOSE`) so it exits cleanly if OBS closes or crashes.
- **Shared TV connection:** Multiple `"TV screen"` sources and the dock targeting the same TV serial share one `scrcpy-server` session.
- **Idle-safe stream & plain status reporting:** Stays connected on still TV screens (no artificial read timeout after handshake), auto-reconnects if the server exits, and states plainly when the TV is **disconnected**, **not allowed yet (accept ADB prompt on the TV)**, **asleep**, or showing **protected video (`FLAG_SECURE` / DRM)**.

### 2. `"Hearthlink — Android TV"` Control Dock
- **Remote keys:** D-pad (Up, Down, Left, Right, OK), Back, Home, Menu, Settings, Volume Up/Down/Mute, Media Prev/Play-Pause/Next, Power, and text entry.
- **App launcher:** Queries `LEANBACK_LAUNCHER` and `LAUNCHER` activities (including preinstalled TV apps) and launches via `am start`.
- **File push:** Pushes a local file to `/sdcard/Download/` over ADB.

## Requirements

- **OBS Studio 33.0.3 or newer**
- **Android SDK Platform-Tools (`adb`)** — Hearthlink does not redistribute Google's `adb`. Install Platform-Tools from [Google's official Android SDK Platform-Tools page](https://developer.android.com/tools/releases/platform-tools) (or `winget install Google.PlatformTools`) and connect your TV (`adb connect <tv-ip>:5555`). Hearthlink auto-detects `adb` from `PATH`, standard Android SDK locations, WinGet, or a custom path in source properties.
- **`scrcpy-server` (`v5.2`, Apache-2.0)** — Separate program executed on the TV over ADB. Auto-discovered binaries must match the pinned SHA-256 in [`THIRD-PARTY.md`](THIRD-PARTY.md); only a manually selected custom path may bypass the pin (and is marked as unverified in the UI/log).

## Installation (OBS Studio 33.0.3+)

- **Windows (installed OBS):** Copy `hearthlink/` into `C:\ProgramData\obs-studio\plugins\hearthlink\` so `hearthlink.dll` sits directly in `hearthlink\` and `manifest.json` / `locale/` / `scrcpy-server` sit in `hearthlink\data\`.
- **Windows (portable OBS):** Copy `hearthlink/` into `<obs-portable>\plugins\hearthlink\`.

## Building from Source

### Core library and unit tests (no OBS required)

```powershell
cmake --preset windows-x64-tests
cmake --build --preset windows-x64-tests --parallel 4
ctest --preset windows-x64-tests --output-on-failure
```

### Full OBS Studio 33.0.3 Plugin (Windows x64)

```powershell
cmake --preset windows-x64 `
  -DOBS_SDK_DIR="C:/path/to/obs-33.0.3-sdk" `
  -DOBS_DEPS_DIR="C:/path/to/obs-deps-2026-10-23" `
  -DQT6_DIR="C:/path/to/qt6-2026-10-23" `
  -DHEARTHLINK_SCRCPY_SERVER_PATH="C:/path/to/scrcpy-server-v5.2"
cmake --build --preset windows-x64 --config RelWithDebInfo --parallel 4
cmake --install build_x64 --config RelWithDebInfo --prefix dist
```

See [`docs/PROTOCOL.md`](docs/PROTOCOL.md) for contributor notes on the `scrcpy v5.2` wire protocol and OBS 33+ plugin layout.

## Not Yet

The following planned features are **not built yet**:

- **TV as an extra monitor (PC -> TV display / OBS projector receiver):** Requires a companion receiver app running on Android TV.
- **Wireless ADB pairing wizard (Android 11+ pairing code UI inside OBS):** Connect your TV with `adb pair` / `adb connect` first.
- **Linux and macOS OBS 33+ plugin builds:** Core library and unit tests run in CI on Linux and macOS; plugin packaging for Linux/macOS will be added once verified against OBS 33+.
- **OBS Studio 31.x / 32.x legacy builds:** Only OBS Studio `33.0.3` and newer are supported at this time.
