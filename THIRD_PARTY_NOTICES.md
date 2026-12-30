# Third-Party Notices for RONA

RONA itself is licensed under the GNU General Public License v3.0 (`LICENSE`,
`licenses/GPL-3.0.txt`).

RONA builds on and redistributes components from the following projects. Full license
texts are bundled in `licenses/` and are also copied into every release package.

## Bundled runtime components

### OBS Studio 33.0.3
- Project: https://github.com/obsproject/obs-studio
- License: GPL-2.0-or-later (`licenses/GPL-2.0.txt`)
- RONA hosts libobs (`obs.dll`) and bundles the official Windows x64 runtime modules
  required for media, capture and browser sources, including `obs-ffmpeg`, `obs-x264`,
  `obs-qsv11`, `obs-browser`, `win-dshow`, `win-wasapi`, `win-capture`, `image-source`, etc.
- OBS Studio includes additional third-party components (CEF/Chromium Embedded Framework,
  FFmpeg libraries, Lua 5.1, libcurl, librist, SRT, libdatachannel, zlib, x264, and
  others). Their notices are covered by the OBS Studio distribution and the license texts
  included here; see https://github.com/obsproject/obs-studio/blob/master/COPYING and
  the component upstream pages.

### FFmpeg
- Standalone CLI `ffmpeg.exe`: FFmpeg 9.1 full build by gyan.dev (includes libsnappy for HAP encoding)
  - License: GPL-3.0 (`licenses/GPL-3.0.txt`, build details in
    `licenses/FFmpeg-BUILD-INFO.txt`)
  - Build page: https://www.gyan.dev/ffmpeg/builds/
  - Upstream source: https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz
  - Pinned download and SHA-256 verification: `scripts/fetch-ffmpeg.ps1`
- OBS runtime also ships its own FFmpeg shared libraries (`avcodec-62.dll`,
  `avformat-62.dll`, `avutil-60.dll`, `swscale-9.dll`, `swresample-6.dll`, etc.) as part of
  the OBS Studio distribution.

### Qt 6
- RONA Qt 6.8.3 runtime and OBS Qt 6.11.x runtime (`Qt6Core/Gui/Widgets/Network/Svg/Xml`
  and plugins).
- License: LGPL-3.0 (`licenses/LGPL-3.0.txt`, notice in `licenses/Qt-NOTICE.txt`)
- Source: https://download.qt.io/official_releases/qt/6.8/6.8.3/submodules/ and
  https://code.qt.io/

### Chromium Embedded Framework (CEF) via obs-browser
- License: BSD-3-Clause (`licenses/CEF-LICENSE.txt`)
- Project: https://github.com/chromiumembedded/cef

### 808 drum samples (`resources/drums/808kit/`)
- Provenance: sourced from **Syntetika Engine**, which obtained the kit from
  **Bespoke Synth** (BespokeSynth).
- Bespoke Synth project: https://github.com/BespokeSynth/BespokeSynth
- License: GPL-3.0 (`licenses/GPL-3.0.txt`), compatible with RONA's GPL-3.0 license;
  attribution notice in `licenses/BespokeSynth-NOTICE.txt`.

### Fonts
- Inter — SIL Open Font License 1.1 (`licenses/fonts/Inter-OFL.txt`)
- Zen Dots — SIL Open Font License 1.1 (`licenses/fonts/ZenDots-OFL.txt`)

### openVJ (projection mapping algorithms adapted)
- Project: https://github.com/openwave-studio/openvj (GPL-3.0-or-later, via the
  `syntetika-engine` fork under `src/openvj`)
- RONA Stage Mapping adapts the output-mapping soft-edge model (`soft_edge_ramp` and
  overlap-driven `soft_edges()` width calculation) and warp-grid point interpolation
  (linear, Bezier bicubic/Catmull-Rom fallback) from `crates/openvj-core/src/output.rs`
  and `crates/openvj-render/src/mapping.wgsl`.
- License: GPL-3.0-or-later, compatible with RONA's GPL-3.0 license.

## Statically compiled open-source components

These are compiled into RONA or its build; their license texts are included for attribution:

- **Bungee** audio stretcher — MPL-2.0 (`licenses/MPL-2.0.txt`),
  https://github.com/bungee-audio-stretch/bungee
- **Eigen 3.4** — MPL-2.0 / BSD-3-Clause (`licenses/MPL-2.0.txt`,
  `licenses/BSD-3-Clause-Eigen.txt`), https://gitlab.com/libeigen/eigen
- **PFFFT** — FFTPACK/BSD-style license (`licenses/PFFFT-LICENSE.txt`),
  https://bitbucket.org/jpommier/pffft
- **Catch2** (test binary only, not shipped in release package) — BSL-1.0
  (`licenses/BSL-1.0.txt`), https://github.com/catchorg/Catch2
- **miniz** — MIT (`licenses/MIT-miniz.txt`), https://github.com/richgel999/miniz
- **nlohmann/json** — MIT (`licenses/MIT-nlohmann.txt`), https://github.com/nlohmann/json
- **Spout2** (if built with `-DRONA_SPOUT_SDK`) — BSD-2-Clause
  (`licenses/BSD-2-Clause-Spout.txt`), https://github.com/leadedge/Spout2

## Optional external SDKs (not part of public release builds)

- **Steinberg ASIO SDK** — proprietary; must not be redistributed with public RONA builds
  unless the distributor holds a valid Steinberg license. Public release builds via
  `scripts/package-release.ps1` are built without `RONA_ASIO_SDK`.
- **Spout2 SDK** — BSD-2-Clause when included.

## Demo media and audio samples

- `Project/Rona Demo.rona` and the media assets packaged inside it are included with
  permission of / owned by the RONA project owner (confirmed for distribution with the
  public release).
- The 808 drum samples under `resources/drums/808kit/` originate from **Syntetika Engine**,
  which took them from **Bespoke Synth**; attribution and GPL-3.0 notice are in
  `licenses/BespokeSynth-NOTICE.txt`.

## Privacy / network behavior

- RONA's splash/About update check contacts the GitHub API
  (`https://api.github.com/repos/danartriyudistira/rona/commits?per_page=1`) to compare the
  latest commit with the build commit. It sends no project or personal data. It runs only
  when the splash/update UI is opened; set `RONA_NO_SPLASH=1` to skip the splash check.
- Optional local services bound to `127.0.0.1` only:
  - HTML/browser-source server (`rona-html`), random local port;
  - Dashboard server (when enabled in UI), random local port;
  - MCP local control endpoint, default `127.0.0.1:17890` (override `RONA_MCP_PORT`).
  None of these bind to external network interfaces.
- RONA does not include telemetry or analytics uploads. Settings, logs, autosave and crash
  logs stay in `%APPDATA%\Rona` and `%LOCALAPPDATA%\Rona\Cache` unless the user changes
  the environment overrides.
