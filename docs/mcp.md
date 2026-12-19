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
browser. This avoids adding Qt WebEngine/Chromium to the RONA performance build.

On macOS the same flow uses `scripts/launch-svg-live.sh` / `scripts/launch-svg-edit.sh` and
the SVG-Edit build lives at `~/Library/Application Support/Rona/svg-editor/svgedit`
(override with `RONA_SVG_EDITOR_DIR`).
