# Rona Media Library

Demo, tutorial and documentation assets. This is separate from `resources/` (mandatory runtime
assets copied next to `rona.exe`).

```text
audio/      loops, one-shots, instrument demos, demo-project audio
images/     textures, references, demo screenshots
fonts/      extra demo/tutorial fonts with licenses under licenses/
midi/       demo MIDI files
svg/        demo SVG sources
video/      small demo video clips
documents/  credits, licenses, manifests, supporting text files
```

Demo assets are grouped under `<type>/library/nodes/<domain>/<category>/<node-type>/` or
`<type>/library/projects/<project-name>/` so library entries can reference portable bundles.

## Folder asset default/demo (`media/demo/`)

`media/demo/` adalah folder aset default/demo RONA (audio, video, image, gltf, web).
Folder ini diinstal di dalam app bundle (`Contents/Resources/resources/demo/` di macOS,
`resources/demo/` di Windows) — tidak disalin sebagai folder terpisah di luar installer. Aplikasi menemukannya
lewat `Paths::demoAssetsDir()` (`RONA_DEMO_ASSETS_DIR` untuk override) dan menampilkannya
sebagai favorite *Demo Assets* di panel Files.

