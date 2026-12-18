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
