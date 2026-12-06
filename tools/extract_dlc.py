#!/usr/bin/env python3
"""Extract the RomFS of a FE3H add-on-content NSP (Expansion Pass / Cindered Shadows waves,
title ids 010055D009F79xxx) as romfs-dlc/<id>/ for the runtime to mount (nn::fs MountAddOnContent).

The base/update pipeline (tools/extract.py, extract_romfs.py) merges Program NCAs; a DLC NSP holds a
Data NCA (content type 0x05) whose RomFS is the whole content — no BKTR, no merge. This tool reuses
extract_exefs.py's container/ticket/NCA readers (the same parsing the update path trusts) and hactool
for the RomFS level 6 extraction, so no new crypto or format code: it inventories the NSP, checks the
Meta NCA's CNMT names the FE3H base title id 010055D009F78000 and an add-on-content type, then runs
hactool --romfsdir on the Data NCA.

Usage:
  python tools/extract_dlc.py <dlc.nsp> --keys <prod.keys> --hactool <path> --out <dest>/romfs-dlc/<id>
  python tools/extract_dlc.py <dlc.nsp> ... --list          # inventory only, extracts nothing

Output layout (one folder per DLC NSP, named by its title id so several waves coexist):
  <out>/romfs-dlc/010055D009F79001/
      romfs/            the Data NCA's RomFS, extracted by hactool
      index.json        {title_id, version, romfs_size, romfs_sha256, source: <nsp path>}

The runtime side: nn::fs MountAddOnContent("ldlc", <index>) (ov_fe3h.c fe3h_aoc_mount in
0006-dlc-nsp-support.patch) maps index n to the n-th romfs-dlc/<id> folder in FE3H_DLC_DIR (default:
the directory of romfs-index.bin), and nn::aoc CountAddOnContent/ListAddOnContent report them.
"""
import argparse
import hashlib
import json
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from extract_exefs import (common_tickets, container_entries, content_meta, load_keys,  # noqa: E402
                           nca_ctr_key, nca_inventory)

BASE_TITLE_ID = '010055D009F78000'      # FE3H base; a DLC's CNMT names this as the base title
CONTENT_TYPE_DATA = 0x05                # a DLC NSP's RomFS holder (Program is 0, Meta is 1)
CONTENT_TYPE_ADDON = 0x21               # the Meta NCA's content type for add-on content


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(8 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def hactool_prod_keys(source: Path, target: Path) -> None:
    # As tools/extract_romfs.py: hactool wants a key file with header_key; prod.keys already has it.
    target.write_bytes(source.read_bytes())


def run_hactool(command, environment=None):
    done = subprocess.run(command, env=environment, capture_output=True, encoding='utf-8', errors='replace')
    return done.returncode, done.stdout + done.stderr


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('nsp', type=Path, help='the add-on-content NSP (Expansion Pass wave)')
    ap.add_argument('--keys', required=True, type=Path, help='prod.keys')
    ap.add_argument('--hactool', required=True, type=Path, help='the hactool binary (tools/build_hactool.py)')
    ap.add_argument('--out', type=Path, help='destination root (default: beside the game\'s romfs/)')
    ap.add_argument('--list', action='store_true', help='inventory only: print the NSP\'s NCAs and exit')
    a = ap.parse_args()

    keys = load_keys(a.keys)
    with a.nsp.open('rb') as f:
        kind, entries = container_entries(f, a.nsp.stat().st_size)
        if kind != 'nsp':
            print(f'ERROR: {a.nsp} is a {kind}, not an NSP', file=sys.stderr)
            return 1
        tickets = common_tickets(f, entries)
        records = nca_inventory(f, entries, keys)

        # The Meta NCA's CNMT: the DLC's own title id, its version and its content list.
        meta = [(r, h) for r, h in records if r['content_type'] == 1]
        if not meta:
            print('ERROR: no Meta NCA in this NSP (not an installable package?)', file=sys.stderr)
            return 1
        title, version = content_meta_pick(f, meta, keys, tickets)

        data = [(r, h) for r, h in records if r['content_type'] == CONTENT_TYPE_DATA]
        print(f'{a.nsp.name}: title {title} version {version}, {len(data)} Data NCA(s)')
        for r, _h in data:
            print(f"  data: {r['name']} ({r['size']} bytes)")
        if a.list:
            for r, _h in records:
                print(f"  nca: type {r['content_type']:#04x} {r['name']}")
            return 0
        if not data:
            print('ERROR: no Data NCA (content type 5); the DLC has no RomFS', file=sys.stderr)
            return 1
        if not title.startswith(BASE_TITLE_ID[:13]):
            print(f'ERROR: CNMT base title {title} is not FE3H ({BASE_TITLE_ID})', file=sys.stderr)
            return 1

        out_root = a.out or (a.nsp.parent / 'romfs-dlc')
        dest = out_root / title
        if dest.exists():
            print(f'ERROR: {dest} already exists; move it away first', file=sys.stderr)
            return 1
        (dest / 'romfs').mkdir(parents=True)

        # hactool extracts the Data NCA's RomFS (level 6) with the title key from the common ticket.
        tmp_keys = dest / '.prod.keys'
        hactool_prod_keys(a.keys, tmp_keys)
        code = 1
        try:
            for r, h in data:
                key = nca_ctr_key(h, keys, tickets)
                cmd = [str(a.hactool), f'--romfsdir={dest / "romfs"}', '--type', 'nca',
                       f'--titlekey={key.hex()}', str(a.nsp)]
                env = {'HACTOOL_KEYS': str(tmp_keys)}
                code, out = run_hactool(cmd, env)
                if code != 0:
                    print(f'hactool failed ({code}): {out[:500]}', file=sys.stderr)
                    return 1
                break   # one Data NCA per wave; a second would overwrite the same tree
        finally:
            tmp_keys.unlink(missing_ok=True)

        romfs_files = [p for p in (dest / 'romfs').rglob('*') if p.is_file()]
        romfs_size = sum(p.stat().st_size for p in romfs_files)
        (dest / 'index.json').write_text(json.dumps({
            'title_id': title, 'version': version, 'files': len(romfs_files), 'romfs_size': romfs_size,
            'romfs_sha256': sha256_file(dest / 'romfs' / romfs_files[0].name) if len(romfs_files) == 1 else None,
            'source': str(a.nsp),
        }, indent=2), encoding='utf-8')
        print(f'done: {dest} ({len(romfs_files)} files, {romfs_size} bytes)')
        return 0


def content_meta_pick(f, meta, keys, tickets):
    # Several Meta NCAs should not happen in one NSP; take the first and say so.
    if len(meta) > 1:
        print(f'note: {len(meta)} Meta NCAs; using the first', file=sys.stderr)
    return content_meta(f, meta[0][0], keys, tickets)


if __name__ == '__main__':
    sys.exit(main())
