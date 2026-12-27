# Hearthlink

An open-source OBS Studio plugin that brings Android TV and Google TV into OBS over ADB: screen capture, remote control, app launching, and file transfer.

![OBS Studio 33.0.3 capturing live Big Buck Bunny video from an Android TV with the Hearthlink control dock open beside it](docs/images/obs-hero.png)

*Live TV playback shown above and below: [Big Buck Bunny](https://studio.blender.org/films/big-buck-bunny/) © 2008 Blender Foundation ([CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)), captured live in OBS from an Android 12 TV.*

> **Video capture caveat:** Video in some apps comes through black, including the built-in media player on the one TV we tested (which draws video on a hardware layer outside Android screen capture) and DRM/protected streaming apps (`FLAG_SECURE`, where Hearthlink shows a status card instead of a picture). Ordinary video apps that draw through Android's normal display layer — tested with YouTube playback in a streaming app on the TV — come through live. `scrcpy-server` v5.2 has no supported option that can capture hardware-plane or DRM video.
>
> **Status:** Early version (`0.1.0`). Tested by us on one real TV so far (Android 12) with OBS Studio 33.0.3 on Windows: 1080p moving video playback with D3D11VA hardware decoding (tested with YouTube playback in a streaming app on the TV; delivered frame rate not yet reliably measured), two sources on one connection, remote keys, listing and opening apps, pushing and removing files in `/sdcard/Download/`, 60 seconds on a still screen, 32 seconds of `output` TV audio capture on menu navigation clicks, automatic reconnect, and clean exit with zero memory leaks. **Not yet checked:** delivered frame rate on sustained moving video (including 60 fps), TV sound quality and picture/sound sync offset on sustained video/music, live protected/DRM apps (status card is implemented, not live-tested), text entry on a real TV text field, Android 11+ Wireless debugging (`adb pair`), and other TV models.
>
> **How this was made:** Most of Hearthlink's code and documentation was written by AI coding tools, directed by `thomaslittle`. It has automated tests and has been run against one real TV, but no one has reviewed every line by hand. Read the code before you rely on it.
>
> **Licence:** Source: MIT. A built plugin links to OBS (GPL) and is shared under GPL-3.0-or-later terms. See [`LICENSE`](LICENSE), [`LICENSE-GPL-3.0.txt`](LICENSE-GPL-3.0.txt), [`LICENSE-APACHE-2.0.txt`](LICENSE-APACHE-2.0.txt), and [`THIRD-PARTY.md`](THIRD-PARTY.md).

![Live Android TV source playing Big Buck Bunny framed inside an OBS scene with a border and title](docs/images/obs-scene.png)

## Supported OBS Studio Versions

- **OBS Studio `33.0.3` and newer** (Windows x64 built and load-tested in portable OBS 33.0.3; core library and unit tests compile on Windows, Linux, and macOS).
- Uses the OBS 33+ plugin layout (`<plugins>/hearthlink/hearthlink.dll` and `<plugins>/hearthlink/data/manifest.json`).

## Installation (Windows x64)

Hearthlink does not have an installer yet; you unpack one folder into OBS Studio's plugins directory.

1. **Download the release zip** from [GitHub Releases](https://github.com/thomaslittle/hearthlink/releases): `hearthlink-0.1.0-windows-x64.zip` (you can also download `hearthlink-0.1.0-windows-x64.zip.sha256` to verify the download).
   - **Unsigned download notice:** The plugin binary is **not code-signed**. Your browser or Windows may warn about an unrecognized download, and on Windows 11 PCs with **Smart App Control** enabled, Windows may block an unsigned DLL from loading. Do not disable Windows security features to work around a block; if Smart App Control blocks it, wait for a signed build or build from source yourself.
2. **Close OBS Studio** completely (make sure it is not still running in the system tray).
3. **Open OBS's plugins folder in File Explorer:**
   - `C:\ProgramData` is a hidden folder by default. Open File Explorer, click the **address bar** at the top, paste the path below, and press **Enter**:
     ```text
     C:\ProgramData\obs-studio\plugins\
     ```
   - If Windows says the `plugins` folder does not exist yet, open `C:\ProgramData\obs-studio\` and create a new folder named `plugins`.
   - *(Portable OBS users: use `<your-obs-portable-folder>\plugins\` instead.)*
4. **Unzip the release** into that `plugins\` folder so you have a single `hearthlink` folder directly inside it:
   ```text
   C:\ProgramData\obs-studio\plugins\hearthlink\hearthlink.dll
   C:\ProgramData\obs-studio\plugins\hearthlink\INSTALL.txt
   C:\ProgramData\obs-studio\plugins\hearthlink\data\manifest.json
   C:\ProgramData\obs-studio\plugins\hearthlink\data\scrcpy-server
   C:\ProgramData\obs-studio\plugins\hearthlink\data\locale\en-US.ini
   ```
5. **Install `adb` separately** (Hearthlink does not bundle Google's `adb`): download [Android SDK Platform-Tools](https://developer.android.com/tools/releases/platform-tools) (or run `winget install Google.PlatformTools`).
6. **Start OBS Studio:**
   - **Add the TV screen source:** In the **Sources** panel, click **+** and choose **TV screen (Hearthlink)**.
   - **Open the remote control dock:** In the top menu bar, click **Docks → Hearthlink — Android TV**.

### Updating Hearthlink

1. Close OBS Studio.
2. Delete the existing `C:\ProgramData\obs-studio\plugins\hearthlink\` folder.
3. Unzip the new release zip into `C:\ProgramData\obs-studio\plugins\`.
4. Start OBS Studio.

### Removing Hearthlink

1. Close OBS Studio.
2. Delete the `C:\ProgramData\obs-studio\plugins\hearthlink\` folder.
3. Start OBS Studio (your scenes remain intact; remove any leftover **TV screen (Hearthlink)** source entries if desired).

---

## Connect Your TV

You can open these same steps inside OBS at any time from the **How to connect your TV** button in the Hearthlink dock or in the source settings.

![Hearthlink in-app setup guide dialog showing safety warning, TV menu switcher, step-by-step instructions, and turn-off steps](docs/images/setup-dialog.png)

### Safety

Anyone on your network whose PC you allow can control the TV, install apps, and read files.

- Use ADB debugging **only on a trusted home network**.
- **Never** forward the ADB port on your router.
- **Never** allow an unknown PC when the TV asks.
- **Turn debugging off** when you are not using it.

### Step-by-Step Setup

1. **Turn on Developer options on your TV:**
   - **Google TV / Sony:** Open **Settings → System → About → Android TV OS build** (or **Build**) and press **OK / Select** seven times until *"You are now a developer!"* appears.
   - **Other Android TV:** Open **Settings → Device Preferences → About → Build** (or **Android TV OS build**) and press **OK / Select** seven times until *"You are now a developer!"* appears.
2. **Turn on debugging and connect with `adb`:**
   - Go back one screen and open **Developer options**.
   - Turn on **USB debugging**, **Network/ADB debugging**, or **Wireless debugging** — depending on the TV and Android version, some sets offer only one of these.
   - **Android 11+ with Wireless debugging:** Open **Pair device with pairing code**, run `adb pair <tv-ip>:<pair-port>` and enter the code, then run `adb connect <tv-ip>:<port>`.
   - **Older Android TV or port 5555 network debugging:** Run `adb connect <tv-ip>:5555`.
3. **Put TV and PC on the same home network:**
   - Connect both your TV and PC to the same home network (guest Wi-Fi and VPNs block `adb`).
   - Find the TV's IP address under **Settings → Network & Internet → (your network)** (or **Settings → System / Device Preferences → About → Status → IP address**).
4. **Allow the prompt on the TV:**
   - Watch the TV for **"Allow USB debugging?"** (or **"Allow debugging?"**) showing your PC's RSA key fingerprint.
   - Confirm it is your own PC, and tick **Always allow from this computer** only on your own PC.
   - If the prompt does not appear, turn debugging off and back on (or choose **Revoke USB/adb debugging authorizations**), then run `adb connect` again.
5. **Add the TV in OBS:**
   - Click **Refresh** in the **Hearthlink — Android TV** dock or source settings, pick your TV, and add a **TV screen (Hearthlink)** source.

### Turning Off Debugging

1. On the TV, open **Developer options**.
2. Choose **Revoke USB debugging authorizations** (or **Revoke adb debugging authorizations**).
3. Turn **USB / Network / Wireless debugging** off.
4. Turn **Developer options** off.
5. On your PC, run `adb disconnect <tv-ip>`.

*Tested by us: `adb connect <tv-ip>:5555` on one Android 12 TV. Android 11+ Wireless debugging (`adb pair`), other menu names, and turn-off paths follow the official Android, Google TV, and Sony guides below.*

### Official Guides

- [Android SDK Platform-Tools (`adb`)](https://developer.android.com/tools/releases/platform-tools)
- [Android Developers — Configure on-device developer options](https://developer.android.com/studio/debug/dev-options)
- [Android Developers — Android Debug Bridge (`adb`) & Wireless debugging](https://developer.android.com/tools/adb)
- [Android Developers — Create and run a TV app](https://developer.android.com/training/tv/get-started/create)
- [Sony Help Guide — System settings](https://helpguide.sony.net/tv/naep3/v1/en/contents/TP1002274403.html)
- [Google TV Help — Settings & troubleshooting](https://support.google.com/googletv/answer/10070482?hl=en)

---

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
- **Idle-safe stream & plain status reporting:** Stays connected on still TV screens (no artificial read timeout after handshake), auto-reconnects if the server exits, and states plainly when the TV is **disconnected**, **not allowed yet (accept ADB prompt on the TV)**, **asleep**, or showing **protected video (`FLAG_SECURE` / DRM — protected apps show a status card, not a picture)**.

### 2. `"Hearthlink — Android TV"` Control Dock

![Hearthlink Android TV control dock with remote buttons, app launcher, file push, and setup guide button](docs/images/dock-remote.png)

- **Connection hints & in-app guide:** Shows the next step when no TV is found, not allowed yet, or asleep, with a **How to connect your TV** button (never pops up automatically).
- **Remote keys:** D-pad (Up, Down, Left, Right, OK), Back, Home, Menu, Settings, Volume Up/Down/Mute, Media Prev/Play-Pause/Next, Power, and text entry.
- **App launcher:** Queries `LEANBACK_LAUNCHER` and `LAUNCHER` activities (including preinstalled TV apps) and launches via `am start`.
- **File push:** Pushes a local file to `/sdcard/Download/` over ADB on a dedicated transfer worker so remote keys stay responsive.

## Requirements

- **OBS Studio 33.0.3 or newer** (Windows x64)
- **Microsoft Visual C++ Redistributable (x64) 14.44 or newer** — The Windows release DLL is built with the Visual Studio 2022 (`v143` / MSVC 14.44) toolset to match OBS Studio 33.0.3. Because OBS 33.0.3's own startup check allows `14.40+`, users on `14.40`–`14.43` should install the latest x64 Visual C++ Redistributable from [Microsoft](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist) (or [obsproject.com/visual-studio-2022-runtimes](https://obsproject.com/visual-studio-2022-runtimes)) if the plugin does not load.
- **Android SDK Platform-Tools (`adb`)** — Hearthlink does not redistribute Google's `adb`. Install Platform-Tools from [Google's official Android SDK Platform-Tools page](https://developer.android.com/tools/releases/platform-tools) (or `winget install Google.PlatformTools`). Hearthlink auto-detects `adb` from `PATH`, standard Android SDK locations, WinGet, or a custom path in source properties.
- **`scrcpy-server` (`v5.2`, Apache-2.0)** — Bundled inside the release zip as a separate program executed on the TV over ADB. Auto-discovered binaries must match the pinned SHA-256 in [`THIRD-PARTY.md`](THIRD-PARTY.md); only a manually selected custom path may bypass the pin (and is marked as unverified in the UI/log).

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
