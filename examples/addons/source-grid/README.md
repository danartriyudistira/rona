# Source Grid — contoh add-on visual source RONA

Add-on contoh yang menambahkan node **Source Grid** (`addon.source_grid`) ke Node Editor
setelah di-install/enable dari **Preferences > Add-ons > Install from ZIP...**.

## Format ZIP add-on lokal

ZIP harus memiliki `rona-addon.json` di root (atau di dalam satu folder teratas):

```text
source-grid/
  rona-addon.json
  README.md
```

Minimal manifest:

```json
{
  "schemaVersion": 1,
  "id": "source-grid",
  "name": "Source Grid",
  "version": "0.1.0",
  "kind": "addon-content",
  "apiVersion": 1,
  "provides": {
    "visualSources": [
      {
        "id": "source_grid",
        "type": "addon.source_grid",
        "label": "Source Grid",
        "renderer": "grid",
        "params": [
          { "key": "cells", "label": "Cells", "type": "float", "min": 2, "max": 64, "default": 8 },
          { "key": "background", "label": "Background", "type": "color", "default": "#080B0F" }
        ]
      }
    ]
  }
}
```

- `id` add-on: huruf kecil/angka/`.`/`_`/`-`.
- `type` node wajib diawali `addon.` dan unik.
- `renderer` yang didukung saat ini: `grid`.
- Tipe parameter: `float`, `color`, `choice`, `bool`, `text`.
- Node muncul di palette **Visual Source** Node Editor selama add-on terpasang dan enabled.
  Disable/uninstall menghapus node dari palette; graph lama tetap tersimpan.

Buat ZIP:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\pack-addon.ps1 examples\addons\source-grid
```
