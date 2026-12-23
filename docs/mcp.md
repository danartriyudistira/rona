# RONA MCP Bridge

RONA includes a dependency-free MCP stdio bridge at `tools/rona_mcp_server.py`.
It reads and updates the machine preferences and `.syntetika`/`.rona` project JSON without
touching the realtime audio callback.

Example MCP client configuration:

```json
{
  "mcpServers": {
    "rona": {
      "command": "python",
      "args": ["C:/path/to/RONA/tools/rona_mcp_server.py"]
    }
  }
}
```

Available tools include audio preference diagnostics, Windows media-device diagnostics, project
routing inspection, and Composition Master output selection. Changes report whether a restart or
project reload is required.

## External SVG editor

The optional SVG-Edit MIT build is kept outside the RONA repository at:

```text
%LOCALAPPDATA%\Rona\svg-editor\svgedit
```

Run `scripts/launch-svg-edit.ps1` to serve the built editor locally and open it in the default
browser. This avoids adding Qt WebEngine/Chromium to the RONA performance build. The node `svg`
node and the Mask effect's **Edit SVG...** button both open this editor through the live bridge
(`scripts/launch-svg-live.ps1`), so drawings are saved live to the node/mask SVG file.

On macOS the same flow uses `scripts/launch-svg-live.sh` / `scripts/launch-svg-edit.sh` and
the SVG-Edit build lives at `~/Library/Application Support/Rona/svg-editor/svgedit`
(override with `RONA_SVG_EDITOR_DIR`).

## Video sharing over MCP (`video.status`, `video.set_output`)

The local JSON-line control endpoint (`127.0.0.1:17890`, override with `RONA_MCP_PORT`)
also reports and configures the video-sharing sender — Spout on Windows, Syphon on macOS —
through the same `SpoutSender` facade:

```json
{"method":"video.status"}
{"method":"video.set_output","enabled":true,"name":"Rona Output"}
```

`video.status` returns `{supported, enabled, active, name, width, height, frames, error,
backend}` where `backend` is `"syphon"` on macOS and `"spout"` elsewhere. `video.set_output`
accepts `enabled` and/or `name`, persists them to `preferences.json` (`video.spoutEnabled`,
`video.spoutSenderName`), reconfigures the sender live, and returns the new status with
`changed` and `saved`.
