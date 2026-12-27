# Hearthlink Protocol & Architecture Notes

## 1. OBS Studio 33+ Plugin Layout & Compatibility

Hearthlink targets **OBS Studio `33.0.3` and newer** using the OBS 33+ third-party plugin layout:

- **Windows (installed):** `C:\ProgramData\obs-studio\plugins\hearthlink\hearthlink.dll` and `...\data\*`
- **Windows (portable):** `<obs-portable>\plugins\hearthlink\hearthlink.dll` and `...\data\*`
- **Data contents:** `manifest.json`, `locale/en-US.ini`, `LICENSE`, `LICENSE-GPL-3.0.txt`, `THIRD-PARTY.md`, and the pinned `scrcpy-server` binary.

OBS 33.0.3 ships `obs-deps 2026-10-23` (FFmpeg `8.1.2` / `avcodec-62`, Qt `6.11.1`) compiled with the MSVC `v143` toolset. Because OBS 32.0+ refuses to load plugins built against a newer OBS release and FFmpeg bumped major DLL versions between OBS 31 (`avcodec-61`) and OBS 33 (`avcodec-62`), Hearthlink builds directly against OBS `33.0.3` and links OBS's own FFmpeg and Qt6 libraries.

## 2. `scrcpy-server` v5.2 Wire Protocol

Hearthlink drives `scrcpy-server` (`v5.2`, Apache-2.0) directly over ADB-forwarded loopback TCP sockets (`tunnel_forward=true`) with a random 31-bit hex `scid` per session so multiple instances never collide.

### Non-Destructive Launch Options

Every launch explicitly enforces:

- `cleanup=true` — server unlinks `/data/local/tmp/hearthlink-scrcpy-server.jar` and restores state
- `stay_awake=false`, `show_touches=false`, `power_off_on_close=false`, `power_on=false` — never wakes a sleeping TV or alters system settings
- `clipboard_autosync=false` — does not push TV clipboard contents to the PC
- `send_dummy_byte=true`, `send_device_meta=true`, `send_stream_meta=true`, `send_frame_meta=true`
- `audio=false` by default (optional `audio_source=playback` + `audio_dup=true` to keep TV speakers on, or `audio_source=output` which mutes TV speakers while capturing)

### Handshake & Framing (`v5.x`)

1. Client connects TCP sockets in strict order: **video**, **audio** (if enabled), **control**.
2. First socket sends 1 dummy byte (`0x00`), then 64-byte null-padded UTF-8 device name.
3. Each media socket sends a 4-byte big-endian codec ID (`0x68323634` = H.264, `0x68323635` = H.265, `0x6f707573` = Opus, `0x00616163` = AAC, `0x00726177` = RAW; `0x00000000` = stream disabled by device, `0x00000001` = config error).
4. After handshake, receive timeouts are **cleared** so an unchanged/still TV home screen never causes a reconnect loop; socket reads poll with `select()` and monitor whether the local `adb shell` server process is still alive.
5. Each packet begins with a 12-byte big-endian header:
   - Bit 63 (`PACKET_FLAG_SESSION = 1ULL << 63`): inline session/resize header `[uint32 flags][uint32 width][uint32 height]`, **0 payload bytes**.
   - Bit 62 (`PACKET_FLAG_CONFIG = 1ULL << 62`): codec extradata (SPS/PPS/VPS or OpusHead), followed by `uint32 size` payload bytes.
   - Bit 61 (`PACKET_FLAG_KEY_FRAME = 1ULL << 61`): keyframe media packet; low 61 bits = PTS in microseconds, followed by `uint32 size` payload bytes.

### Control Socket

- `TYPE_INJECT_KEYCODE (0)`: `[1B 0][1B action (0=DOWN, 1=UP)][4B android_keycode][4B repeat][4B meta_state]` (14 bytes big-endian).
- `TYPE_INJECT_TEXT (1)`: `[1B 1][4B utf8_len][utf8_bytes]` (max 300 bytes).
- `TYPE_SET_DISPLAY_POWER (10)`: `[1B 10][1B on]`.
