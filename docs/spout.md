# Spout output

Rona can publish the final composed program frame (after layer blend, group and
composition effects) as a [Spout2](https://github.com/leadedge/Spout2) sender so OBS,
Resolume, TouchDesigner or any Spout receiver on the same PC can pick it up as a texture.

Spout runs **beside** the existing paths. Preview, `OutputWindow`, WASAPI and ASIO monitoring
are unchanged, and a Spout receiver never affects the composition.

## Build (optional SDK)

Spout2 is BSD-2-Clause and, like the ASIO SDK, is kept outside the repository:

```powershell
git clone --depth 1 https://github.com/leadedge/Spout2 "$env:LOCALAPPDATA\Rona\spout-sdk\Spout2"
cmake -S . -B build "-DRONA_SPOUT_SDK=$env:LOCALAPPDATA/Rona/spout-sdk/Spout2"
cmake --build build --config Release --target rona
```

Without `RONA_SPOUT_SDK` Rona builds and runs normally; the Video preferences page then
reports that Spout is unavailable. The pinned upstream commit used during integration is
`2bd42d2` (SpoutDX static library: `SpoutDX_static` + `Spout_static`).

## Use

1. Open **Preferences → Video**.
2. Tick **Enable Spout output**.
3. Optionally change **Sender name** (default `Rona Output`; must be unique per sender).
4. Click **OK** or **Apply**.

The sender opens on the next rendered composition frame. The status line shows:

```text
Spout: active — 1920x1080 as "Rona Output" (1234 frames).
```

The default composition resolution is 1920x1080 and the sender always matches the current
composition size; changing the composition size recreates the sender automatically.

Settings live in `%APPDATA%\Rona\preferences.json`:

```json
"video": {
  "spoutEnabled": true,
  "spoutSenderName": "Rona Output"
}
```

## Implementation notes

- `src/rona/platform/spout_sender.{h,cpp}` — optional wrapper around `spoutDX`. All DirectX/Spout
  calls happen on the render thread inside `send()`; the UI thread only sets the requested
  state and reads `status()`.
- `src/rona/engine/composition_source.cpp` — `renderCanvas()` calls
  `SpoutSender::send(texture, canvasW, canvasH)` once per rendered composition frame, right
  after the composition effect chain.
- `src/rona/ui/preferences_dialog.cpp` — the **Video** tab (enable, sender name, live status).
- `src/main.cpp` — applies saved video preferences at startup.

The composition texture is an OBS `gs_texture_t`; `gs_texture_get_obj()` and
`gs_get_device_obj()` provide the D3D11 texture and device for SpoutDX.

## macOS: Syphon

macOS builds replace the Spout2 sender with **Syphon** (`src/platform/spout_sender.mm`,
`SyphonMetalServer` from the Syphon framework staged with OBS). The same
**Preferences → Video** page is used and labelled "Syphon"; the preference keys remain
`video.spoutEnabled` / `video.spoutSenderName`. Frames are published from the Metal
composition texture, unflipped, at the current composition size. Set `RONA_SYPHON_DEBUG=1`
for sender diagnostics on stderr.
