# RONA Public Release Checklist

Versi: 0.2.13 (Early Alpha) - RONA Live VJ Mixer

## Sudah diverifikasi otomatis / lokal

- [x] `LICENSE` GPL-3.0 ditambahkan.
- [x] `THIRD_PARTY_NOTICES.md` + `licenses/` lengkap dan ikut masuk paket ZIP.
- [x] `README.md`, `docs/user-guide.md`, dan `THIRD_PARTY_NOTICES.md` memuat
      requirements, quick start, known limitations, privacy, dan path cache/log.
- [x] Path personal dan referensi repo private/token dihapus dari source/dokumen utama.
- [x] `src/rona.rc` memuat version info (ProductName RONA, FileVersion 0.2.13 / numeric 0,2,13,0).
- [x] `scripts/package-release.ps1` membuat installer Inno Setup bersih + SHA-256, menolak build dengan
      Steinberg ASIO SDK secara default, mendukung signing opsional.
- [ ] Installer `dist/Rona-v0.2.13-win64-setup.exe` dibangun & diuji di mesin Windows (headless
      OBS smoke + open demo project + trigger + output frames advance + upgrade dari installer
      sebelumnya). Aset Windows terakhir di GitHub Release masih v0.2.0 (ZIP portable);
      v0.2.1-v0.2.8 belum punya paket Windows. Mulai v0.2.10 Windows memakai installer
      Inno Setup, bukan ZIP portable.
- [x] Keputusan bundling: OBS runtime dan FFmpeg CLI 9.1 (GPLv3, pinned SHA-256)
      disertakan langsung bersama lisensi/notices.
- [x] Hak aset demo dikonfirmasi project owner; sample 808 diatribusikan ke
      Syntetika Engine -> Bespoke Synth (GPL-3.0) di `THIRD_PARTY_NOTICES.md` dan
      `licenses/BespokeSynth-NOTICE.txt`.
- [x] Autosave/recovery, crash log, update checker publik, server lokal `127.0.0.1`.

## Verifikasi manual sebelum upload / publish

1. **Windows VM bersih** (Windows 11 x64 baru, tanpa MSVC/Qt/OBS/Python):
   - Jalankan `Rona-v0.2.13-win64-setup.exe` (per-user, tanpa admin).
   - Upgrade test: jalankan installer versi lebih baru di atas instalasi lama; cek file
     terganti dan shortcut/uninstaller tetap satu entri.
   - Jalankan `rona.exe`.
   - Buka `Project\Rona Demo V020.rona`.
   - Trigger video clip dan column; cek output monitor/fullscreen.
   - Cek audio device di Preferences; test audio clip.
   - Buka `Convert to Node` → `Edit Nodes...`; drop video/audio; trigger ulang.
   - Save As project baru, tutup, buka ulang.
   - Aktifkan Spout (jika ada receiver), cek frame.
   - Pastikan tidak ada error missing DLL/plugin/data.
2. **CPU non-AVX2** (jika mendukung): build dengan `-DRONA_NATIVE_OPT=OFF` atau jelaskan
   requirement AVX2 di halaman rilis.
3. **Code signing** (jika punya sertifikat):
   ```powershell
   .\scripts\package-release.ps1 -BuildDir build-release -Version 0.2.13 `
     -SignPfx C:\path\cert.pfx -SignPassword <secret>
   ```
   atau `-SignThumbprint <sha1>`.
4. **Kanal distribusi**:
   - Upload installer `Rona-v0.2.13-win64-setup.exe` + `.sha256` ke GitHub Releases (`gh release upload v0.2.13 ... --clobber`).
   - Jangan upload `build/`, `build-release/`, `dist/Rona-v0.2.13-win64/` stage folder,
     atau binary test.
   - Cara cepat (Windows, dari commit rilis di `main`):
     `.\scripts\release-windows.ps1` (tambah `-Upload` untuk langsung unggah ke release
     `v<versi>`; versi dibaca otomatis dari `CMakeLists.txt`).
5. **Repository GitHub**:
   - Pastikan repo/public release tidak berisi `vendor/` unduhan besar (sudah di-ignore,
     kecuali miniz/nlohmann/catch2 yang memang dibutuhkan build/CI).
   - Pastikan branch `main` sudah berisi commit ini dan CI hijau.
6. **ASIO**:
   - Jangan distribusikan build dengan `RONA_ASIO_SDK` kecuali ada lisensi Steinberg.
     `scripts/package-release.ps1` akan menolak build seperti itu by default.
7. **Update checker**:
   - Pastikan repo GitHub dapat diakses publik agar splash update check bekerja tanpa
     autentikasi.
