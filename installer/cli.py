# From totk-pc-recomp installer/cli.py @ c944f9f94520874f2a669add30dd08d29ee9f7b5 (MIT, Copyright (c) 2026 Valiantsin Dzerakh), renamed to fe3h; FE3H changes are noted where made.
"""Command line: python -m installer --base FILE --update FILE --keys FILE --lang CODE --dest DIR [--root DIR]
                                     [--temp DIR] [--verify]

A first install needs every option. On a folder with fe3h-install.json (resume after a cancel or failure, or update
with a newer release) only --dest is needed: --lang defaults to the recorded language, and the game files are needed
only when the extraction has to run again. Prints JSON events on stdout (events.py). Exit code: 0 done, 1 failed,
2 bad command line, 3 cancelled (Ctrl+C or Ctrl+Break).

FE3H Linux additions: --dlc FILE (repeatable: one Expansion Pass / Cindered Shadows wave NSP each), or --dlc DIR /
--dlc-ask to list every FE3H add-on-content NSP in a folder and pick several (comma numbers, 'a' = all, Enter = skip).
"""
import argparse
import hashlib
import signal
import sys
import time
from pathlib import Path

from . import layout as layouts
from . import state as statefile
from .events import Reporter
from .runner import Context, run_steps
from .steps import all_steps

EXIT = {'ok': 0, 'failed': 1, 'cancelled': 3}


class Parser(argparse.ArgumentParser):
    def error(self, message):
        Reporter().error('cli.usage', {'detail': message})
        sys.exit(2)


def temp_folder(base, dest):
    """One temp folder per install folder, so two installs never share generated files."""
    tag = hashlib.sha256(str(dest).lower().encode()).hexdigest()[:8]
    return base / f'{dest.name or "root"}-{tag}'


def cancel(signum, frame):
    raise KeyboardInterrupt


def resolve_dlc(args, rep):
    """--dlc inputs to a list of NSP paths. Direct files pass through; folders are searched for FE3H add-on-content
    NSPs (title id 010055D009F79xxx, tools/extract_dlc.py's rule). With --dlc-ask each folder's finds are listed and
    the user picks several by number ('1,3', 'a' = all, Enter = none); without it a folder's finds are all taken."""
    import re

    def is_dlc_nsp(p):
        # Cheap pre-filter on the name; extract_dlc.py inventories the container and checks the real title id.
        return p.suffix.lower() == '.nsp' and re.search(r'010055D009F79[0-9A-Fa-f]{3}', p.stem) is not None

    files = []
    for d in args.dlc or []:
        if d.is_file():
            files.append(d.resolve())
            continue
        if not d.is_dir():
            rep.error('cli.dlc_not_found', {'path': str(d)})
            raise SystemExit(1)
        found = sorted(p for p in d.iterdir() if is_dlc_nsp(p))
        if not found:
            rep.error('dlc.none_found', {'path': str(d)})
            raise SystemExit(1)
        if args.dlc_ask and sys.stdin.isatty():
            print(f'FE3H add-on-content NSPs in {d}:')
            for i, p in enumerate(found, 1):
                print(f'  {i}. {p.name}  ({p.stat().st_size / 1e6:.0f} MB)')
            pick = input('Install which? (e.g. 1,3 / a = all / Enter = skip): ').strip().lower()
            chosen = found if pick == 'a' else [found[int(n) - 1] for n in re.findall(r'\d+', pick)
                                                if 0 < int(n) <= len(found)] if pick else []
        else:
            chosen = found
        rep.emit('dlc_picked', folder=str(d), files=[str(p) for p in chosen])
        files.extend(p.resolve() for p in chosen)
    return files


def main(argv=None):
    ap = Parser(prog='python -m installer', description=__doc__.splitlines()[0])
    ap.add_argument('--base', type=Path, help='base game, XCI or NSP')
    ap.add_argument('--update', type=Path, help='1.2.1 or 1.4.3 update NSP')
    ap.add_argument('--keys', type=Path, help='prod.keys')
    ap.add_argument('--dlc', type=Path, action='append', metavar='FILE_OR_DIR',
                    help='add-on-content NSP (repeat for several), or a folder to search; combine with --dlc-ask to pick')
    ap.add_argument('--dlc-ask', action='store_true',
                    help='list the FE3H add-on-content NSPs under each --dlc folder and choose interactively')
    ap.add_argument('--lang', help='game language, a Switch language code (en-US, en-GB, ja, de, ru, ...)')
    ap.add_argument('--dest', type=Path, required=True, help='install folder')
    ap.add_argument('--root', type=Path, help='release folder or repository (default: the folder above installer/)')
    ap.add_argument('--temp', type=Path, help='temp folder (default: temp/ of the release, build/install-temp in a '
                                              'repository)')
    ap.add_argument('--verify', action='store_true', help='hash every kept file, also those this release made')
    args = ap.parse_args(argv)

    # The window cancels with Ctrl+Break to the installer's process group (CREATE_NEW_PROCESS_GROUP), which also reaches
    # the tools it runs; Python's default for it ends the process without recording anything.
    for name in ('SIGBREAK', 'SIGTERM'):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), cancel)
    layout = layouts.find(args.root)
    dest = args.dest.resolve()
    temp = temp_folder((args.temp or layout.temp).resolve(), dest)
    log = temp / 'logs' / time.strftime('install-%Y%m%d-%H%M%S.log')
    rep = Reporter(log_path=log)
    t0 = time.monotonic()
    try:
        state = statefile.load(dest)
    except statefile.StateError as e:
        rep.error(e.id, {'path': str(e.path)})
        rep.emit('end', result='failed', seconds=0)
        return 1
    # Resume/update of an existing install: said plainly (the JSON 'start' event carries the mode too, but the
    # user asked for it visible like other recomps' installers do).
    if state is not None:
        note = 'resuming' if state.get('release') == layout.release else 'updating'
        print(f'fe3h-setup: existing install found at {dest} — {note} it (finished steps are kept; '
              f'pass --base/--update/--keys only if the extraction must run again).')
    args.dlc = resolve_dlc(args, rep)
    ctx = Context(layout, dest, temp, rep, args, state=state, verify=args.verify)
    steps = all_steps()
    rep.emit('start', release=layout.release, mode=ctx.mode, dev=layout.dev, dest=str(dest), log=str(log),
             steps=[s.id for s in steps])
    result = run_steps(steps, ctx)
    rep.emit('end', result=result, seconds=round(time.monotonic() - t0, 1))
    rep.close()
    return EXIT[result]
