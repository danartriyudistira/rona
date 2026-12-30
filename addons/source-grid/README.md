# Source Grid - add-on visual source RONA

Add-on resmi yang menambahkan node **Source Grid** (`addon.source_grid`) ke Node Editor.

## Install melalui Add-on Manager

1. Buka **Preferences > Add-ons**.
2. Pada kartu **Source Grid**, klik **Install**.
3. RONA mengunduh `addons/source-grid-0.1.0.zip` dari repository GitHub, memverifikasi
   ukuran + SHA-256, mengekstraknya ke `<settingsDir>/addons/source-grid/0.1.0/`, lalu
   mendaftarkan node **Source Grid** ke palette Node Editor.
4. Klik **Disable** / **Enable** di kartu untuk mengaktifkan atau menonaktifkan node tanpa
   menghapus file. **Uninstall** menghapus folder add-on dan node dari palette.

Paket ZIP add-on disimpan di repository pada `addons/source-grid-0.1.0.zip` dan tercantum
di `resources/addons/catalog.json`. Install manual tetap tersedia lewat
**Preferences > Add-ons > Install from ZIP...**.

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

## Build ulang paket ZIP

```powershell
powershell -ExecutionPolicy Bypass -File scripts\pack-addon.ps1 addons\source-grid
```

Script menulis `addons/source-grid-0.1.0.zip` dan mencetak SHA-256. Perbarui `size` dan
`sha256` pada `resources/addons/catalog.json` setelah build ulang.
