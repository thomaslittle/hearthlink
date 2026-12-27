# Third-Party Notices

Hearthlink's own source code is licensed under the MIT License (see [`LICENSE`](LICENSE)).
Compiled binaries of the Hearthlink OBS plugin link dynamically against OBS Studio (GPL-2.0-or-later) and are distributed under **GPL-3.0-or-later** terms (see [`LICENSE-GPL-3.0.txt`](LICENSE-GPL-3.0.txt)).

---

## 1. scrcpy-server (Genymobile/scrcpy)

- **Upstream:** https://github.com/Genymobile/scrcpy
- **Licence:** Apache License 2.0 (full text in [`LICENSE-APACHE-2.0.txt`](LICENSE-APACHE-2.0.txt); `v5.2` has no separate `NOTICE` file)
- **Pinned version:** `v5.2` (released 2026-12-22)
- **Download asset:** `https://github.com/Genymobile/scrcpy/releases/download/v5.2/scrcpy-server-v5.2`
- **Pinned SHA-256:** `24c077cb675b72adfa759e9d46a561585201a999fba172e196de85c71aae7e56`
- **How used:** `scrcpy-server` is an independent Java/DEX program pushed to `/data/local/tmp/` and executed on the Android TV over ADB. It is never compiled or linked into the Hearthlink plugin binary.

```text
Copyright (C) 2018 Genymobile
Copyright (C) 2018-2026 Romain Vimont

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
```

---

## 2. OBS Studio (`libobs`, `obs-frontend-api`)

- **Upstream:** https://github.com/obsproject/obs-studio
- **Licence:** GNU General Public License v2.0 or later (`GPL-2.0-or-later`)
- **How used:** Hearthlink links dynamically against OBS Studio's public plugin headers and libraries (`libobs`, `obs-frontend-api`) at build/runtime. No OBS Studio source code is copied into this repository.

---

## 3. FFmpeg (`libavcodec`, `libavutil`, `libswresample`)

- **Upstream:** https://ffmpeg.org/ (provided at runtime by OBS Studio via `obs-deps`)
- **Licence:** LGPL-2.1-or-later / GPL-2.0-or-later (as built in OBS `obs-deps`)
- **How used:** Dynamically linked via OBS Studio's bundled FFmpeg libraries for video/audio decoding; not redistributed separately by Hearthlink.

---

## 4. Qt 6 (`Qt6::Core`, `Qt6::Widgets`, `Qt6::Gui`)

- **Upstream:** https://www.qt.io/ (provided at runtime by OBS Studio via `obs-deps`)
- **Licence:** LGPL-3.0-only / GPL-3.0-only
- **How used:** Dynamically linked via OBS Studio's bundled Qt 6 libraries for the control dock UI.

---

## 5. Android Debug Bridge (`adb` — NOT redistributed)

- **Upstream:** https://developer.android.com/tools/releases/platform-tools
- **How used:** Hearthlink does **not** bundle or redistribute Google's `adb` binaries. It invokes an `adb` binary already installed by the user.
