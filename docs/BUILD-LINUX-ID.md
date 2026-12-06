# Panduan Build Native Linux — fe3h-pc-recomp (fork + port Linux ini)

Port Linux ini menambahkan pada repo asli:
- `runtime/platform/` dari totk-pc-recomp@0.5.2 (linux.c/common.c/platform.h) — threads/locks/files/watch
- `runtime/platform/win32_compat.h` + `runtime/linux_inc/windows.h` — shim Win32→Linux
- File SDL: `runtime/gfx_window_sdl.c` (window+swapchain+present, termasuk fix sRGB `FE3H_COLOR`),
  `runtime/input_sdl.c`, `runtime/ui/menu_sdl.cpp`, `runtime/swkbd_sdl.c`
- Semua 39 file inti runtime compile di Linux (clang -fsyntax-only verified per file)

## Persiapan (CachyOS/Arch)
```bash
sudo pacman -S --needed base-devel clang lld ninja make sdl3 opus libvpx zstd \
    vulkan-headers vulkan-icd-loader shaderc spirv-tools dotnet-sdk uv git
# Vulkan Memory Allocator: AUR `vulkan-memory-allocator` atau biarkan build_game.py fetch
```

## Build (butuh dump game sendiri: base XCI/NSP + update NSP 1.2.0 + prod.keys)
```bash
git clone <repo-ini> fe3h-pc-recomp && cd fe3h-pc-recomp
cp config.example.toml config.local.toml   # isi base/updates/keys
uv venv && source .venv/bin/activate && uv pip install -r tools/requirements.txt

python tools/build_hactool.py
python tools/extract_exefs.py <game> --keys <prod.keys> --output build/extracted/v0/exefs
python tools/extract_exefs.py <game> --update --keys <prod.keys> --output build/extracted/v327680/exefs
python tools/extract_romfs.py <game> --keys <keys> --output build/extracted/v327680/romfs

python recomp/gen.py --exefs build/extracted/v327680/exefs --out generated/v327680 \
    --modules main,subsdk0,subsdk1,sdk --patches recomp/patches-v327680.txt
python tools/build_xlate.py    # dotnet run — translator shader
python tools/build_game.py     # Linux: clang/lld/ninja dari PATH, link fe3h (ELF, $ORIGIN rpath)
./build/v327680/fe3h
```
Output yang diharapkan tiap tahap ada di docs/building.md (repo asli) + `rt_log` lines di terminal.

## File yang belum port / next pass (jujur)
1. `audren.c` audio-out SDL (audio_mixer.c sudah SDL3, tinggal jalur audren render thread)
2. Prewarm shader installer (`fe3h --prepare-shaders`) di jalur Linux
3. End-to-end run di hardware nyata dengan dump game asli — link sudah tidak menghalangi (r21),
   installer sudah jalan mulus (r22); ini ujian berikutnya

## Setup via installer CLI (jalur utama, r21+)

Tanpa `config.local.toml` — installer CLI yang memegang semuanya (extract → lift → compile → prepare → DLC):

```fish
# sekali saja: venv + tool lokal
uv venv; source .venv/bin/activate.fish
uv pip install -r tools/requirements.txt
python tools/build_hactool.py        # hactool native
python tools/build_xlate.py          # translator shader (dotnet)

# runtime library (SEKALI per rilis source; jangan diulang tiap install)
python tools/build_game.py --make-runtime-lib --out build/install-rtlib

# install / resume / update — ulangi perintah yang sama kapan pun
python3 -m installer \
  --base   "/path/Fire Emblem Three Houses [010055D009F78000][v0].xci" \
  --update "/path/Fire Emblem Three Houses[010055D009F78800][US][v327680][CR-23].nsp" \
  --keys   "$HOME/.switch/prod.keys" \
  --lang   en-US \
  --dest   "$HOME/Games/FE3H" \
  --dlc    "/path/folder DLC" \
  --dlc-ask
```

r22: crash `PermissionError: /usr/bin/cupsd` sudah tidak ada (fingerprint deps kini selektif), dan
`GetFileSizeEx`/`localtime_s` di header sudah dipulihkan sehingga `--make-runtime-lib` selesai bersih.

## Yang SUDAH terverifikasi di sandbox ini
- 39/39 file inti runtime: `clang -fsyntax-only` bersih di Linux (toolchain clang-19)
- gfx_window_sdl.c / input_sdl.c / swkbd_sdl.c / menu_sdl.cpp: syntax bersih
- Semua patch 0001/0002/0003 (warna sRGB, resolusi PC, DLC NSP) tetap apply
- 3 patch apply bersih berurutan pada tree bersih
- r21: libfe3hrt.a 92 objek 0 error; link smoke 9.8 MB 0 undefined dari kode port
- r22: build library bersih dengan header yang diperbaiki; Compile.key deps=/usr 0.08 s tanpa crash;
  link smoke ulang 9.8 MB PASS
