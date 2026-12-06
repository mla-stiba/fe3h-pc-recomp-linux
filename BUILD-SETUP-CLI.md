# Build dari Source + Setup CLI — FE3H Linux Port r21

AppImage dibatalkan. Ini proyek **source-first**: Anda build sendiri di CachyOS, setup berjalan
sebagai **CLI murni** (`python3 -m installer`), dan hasilnya binary `fe3h` native Linux.

## 1. Persiapan (CachyOS / Arch)

```bash
sudo pacman -S --needed base-devel clang lld ninja python git sdl3 \
    vulkan-headers vulkan-tools opus libvpx zstd   # libvpx, bukan vpx (catatan fish Anda)
# paket Python untuk pipeline lifter:
python -m venv .venv; and .venv/bin/pip install numpy lz4 cryptography   # venv Anda sudah ada — lewati
```

Vulkan 1.3 wajib (RADV di Ryzen 7 4750U Anda sudah 1.3 — `vulkaninfo | grep apiVersion`).

## 2. Bangun komponen lokal (sekali saja)

```fish
source .venv/bin/activate.fish   # venv Anda sudah ada

# hactool → toolchain/hactool/hactool  (sudah ada di mesin Anda — lewati kalau masih ada)
python tools/build_hactool.py

# translator shader → build/xlate/fe3h_xlate  (sudah ada — lewati)
python tools/build_xlate.py

# libfe3hrt.a → build/install-rtlib/libfe3hrt.a
# r21: TANPA --deps /usr, TANPA symlink deps-mingw (layout kini default ke /usr sendiri)
python tools/build_game.py --make-runtime-lib --out build/install-rtlib
```

**r21 — perbaikan yang bikin build Anda lanjut:**

| Masalah Anda kemarin | Fix r21 |
|---|---|
| `check.release_incomplete: toolchain/deps-mingw/include` | `layout.py` kini pakai `/usr` di Linux; **hapus symlink `toolchain/deps-mingw` Anda** (`rm toolchain/deps-mingw`) |
| `main_0074.c` 21 menit tak selesai di `-O1` | per-file: hanya file patologis (`main_0074`) di-`-O0`, **sisanya tetap `-O1`** — kembalikan `sed` Anda: `git checkout tools/build_game.py` dulu sebelum dipakai (atau ekstra file: `set -x FE3H_GEN_O0 main_0074,main_0081`) |
| `unable to find library -l:libopus.a` (3x) | rewrite ke lib statis kini hanya kalau `.a`-nya benar-benar ada; tanpa itu link pakai `.so` sistem |
| 20 undefined symbols (prof_*, perf_*, input_*, rdoc, rumble, FindFirstFileA, dll) | **semua terimplementasi** (prof_sdl.c, input_sdl_extra.c, rdoc_sdl.c, probe_sdl.c, FindFirstFileA di shim) — terverifikasi: library build 92 objek, link smoke menghasilkan binary 9,8 MB **tanpa satu pun undefined symbol** |

```fish
# 3. Setup CLI — sama seperti kemarin, resume otomatis (extract & lift tidak diulang):
python3 -m installer \
  --base   "/mnt/ssd/Games/ROMs/Fire Emblem Three Houses [010055D009F78000][v0].xci" \
  --update "/mnt/ssd/Games/ROMs/Fire Emblem Three Houses[010055D009F78800][US][v327680][CR-23].nsp" \
  --keys   "$HOME/.switch/prod.keys" \
  --lang   en-US \
  --dest   "$HOME/Games/FE3H" \
  --dlc    "/mnt/ssd/Games/ROMs/Fire Emblem Three Houses (NSP)(6 DLCs)" \
  --dlc-ask
```

Catatan: objek game (192 file .o, termasuk main_0074.o hasil `-O0` Anda) **sudah tersimpan** di
`build/install-temp/FE3H-*/build/obj/` — installer hanya akan mengulang **link** saja, bukan compile.
Kalau Anda sudah menjalankan `sed -O0` global di `tools/build_game.py`, kembalikan dulu dengan
`git diff tools/build_game.py` → `git checkout tools/build_game.py`, lalu taruh zip r21 ini di atasnya
(framework -O0 per-file sudah built-in).

## 4. Apa yang r20 bawa dari riset fefw kita (bukan ulang dari nol)

| Temuan riset | Implementasi di fe3h |
|---|---|
| fefw-r19: GPU-bound 77%, semua nunggu di fence age 2 | `runtime/host_driver_profile.c`: `RADV_PERFTEST=localbos` + `mesa_no_dither=1` dipasang **sebelum** `vkCreateInstance` (env Anda selalu menang; `mesa_profile = 0` untuk matikan) |
| fefw-r19: game 30fps + panel 60Hz non-VRR = FIFO | `pick_present_mode` default **FIFO** (mailbox jadi opt-in eksplisit) |
| fefw-r17: game clock 0.97x/0.557x vs device real-time | `ring_pull` rate control: ring dijaga 25–75% (replay frame terakhir <0,5% saat kosong, drop stale saat penuh); `audio_rate = off` untuk kembali ke perilaku lama |
| fefw-r18: "kanti config gak tau yg mana" | `cfg_load` kini: backup `fe3h.ini.bak-<timestamp>` (maks 20) tiap load + identitas ini (FNV hash + mtime) di baris log pertama — log vs config gak akan ketuker lagi |

## 5. Uji cepat di T14 Anda

```bash
cd ~/Games/FE3H && ./fe3h
grep -E "driver profile|fe3h.ini [0-9a-f]{16}" fe3h.log   # bukti r20 aktif
```

Kalau ada masalah, kirim `fe3h.log` + `install-*.log` (di `<repo>/build/install-temp/<dest>-*/logs/`).

## Status jujur

- Semua komponen ter-build & teruji compile di sandbox; pipeline CLI teruji sampai tahap
  `check` (hostcheck ter-compile & jalan; sandbox tanpa GPU berhenti di `vulkan_no_device`,
  di T14 Anda lolos).
- **Build game lengkap (extract→lift→compile) belum bisa diuji tanpa file game Anda** —
  itu langkah berikutnya di mesin Anda.
