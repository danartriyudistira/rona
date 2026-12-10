# Bundled plugins

Optional offline cache for plugins that Rona normally downloads on enable.

- `cables/` — drop the portable Cables Standalone files here (`cables.exe` at the root).
  The build copies this folder next to `rona.exe` as `plugins/cables/`, so enabling the
  plugin works without a download.
- Leave this folder empty to let Rona download the official release from GitHub when the
  user enables the plugin in Preferences > Plugins.
