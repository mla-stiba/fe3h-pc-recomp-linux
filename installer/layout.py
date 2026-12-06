# From totk-pc-recomp installer/layout.py @ c944f9f94520874f2a669add30dd08d29ee9f7b5 (MIT, Copyright (c) 2026 Valiantsin Dzerakh), renamed to fe3h; FE3H changes are noted where made.
"""Where the installer finds what it runs: the one place that maps the release folder and a repository checkout.

Release (docs/installer.md "Release layout"), root = the unpacked folder:

    python/python.exe       runs every tool (numpy, lz4, cryptography, compression.zstd); its ._pth puts .., ../tools
                            and ../recomp on sys.path, so `python -m installer` imports from the release folder
    recomp/, tools/         the lifter and the scripts; recomp/patches-<v>.txt, tools/data/expected-v<version>.json for
                            each supported update (SUPPORTED)
    llvm/                   llvm-mingw (bin/clang.exe)
    runtime/                libfe3hrt.a, the headers, install-side sources (romfs.c, patches.c, ov_zstd.c) and fe3h.ico; runtime/deps/ holds
                            include/ + lib/ of Vulkan, SDL3, Opus, libvpx and VMA (build_game.py --deps)
    bin/                    fe3h_xlate.exe (+ fe3h_xlate.id), hactool.exe, ninja.exe, SDL3.dll, libopus-0.dll
    data/shader_list.tsv    the MacNativeGames shader list
    fe3h.ini.example
    VERSION                 the release version, one line
    temp/                   the default temp folder (created)

Dev mode, root = a repository checkout (no python/python.exe): build/py314-embed/py/python.exe (the embeddable
Python the release ships, with the same packages), else this Python; toolchain/llvm-mingw-*/ and toolchain/deps-mingw;
runtime/ as the sources with build/install-rtlib/libfe3hrt.a (tools/build_game.py --make-runtime-lib --out
build/install-rtlib); MSYS2 UCRT64 ninja.exe; toolchain/hactool; build/xlate/fe3h_xlate.exe; the shader list from
refs/MacNativeGames; build/install-temp. The version is VERSION with -dev and the commit: 0.1.0-dev+973c626.
"""
import os
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

EXE = '.exe' if os.name == 'nt' else ''
WIN = os.name == 'nt'
UCRT = Path(r'C:\msys64\ucrt64\bin')
# Updates the installer builds; the check identifies the player's by hash. 1.2.0 is the target and the tested one;
# 1.1.1 still installs from its tables (only main differs) but is no longer tested.
SUPPORTED = ('1.2.0', '1.1.1')
# FE3H names a version by its CNMT number (tools/extract_exefs.py): the folder of build_game.py and the patch table.
VERSION_TAGS = {'1.0.0': 'v0', '1.1.1': 'v262144', '1.2.0': 'v327680'}


def version_tag(version):
    """'1.2.0' -> 'v327680': the version name of build_game.py and the patch tables."""
    return VERSION_TAGS[version]


@dataclass(frozen=True)
class Layout:
    root: Path
    dev: bool
    release: str
    python: Path          # runs the tools
    tools: Path
    recomp: Path
    llvm: Path            # llvm-mingw tree
    deps: Path            # include/ and lib/ for the link
    runtime: Path         # runtime headers and install-side sources
    runtime_lib: Path     # libfe3hrt.a
    ninja: Path
    hactool: Path
    xlate: Path           # fe3h_xlate.exe; a fe3h_xlate.id beside it is copied too
    dlls: tuple = field(default_factory=tuple)
    ini_example: Path | None = None
    temp: Path | None = None

    @property
    def clang(self):
        return self.llvm / 'bin' / ('clang' + EXE)

    def patches(self, version):
        """The code patch table for recomp/gen.py."""
        return self.recomp / f'patches-{version_tag(version)}.txt'

    def expected(self, version):
        """The expected hashes of the update."""
        return self.tools / 'data' / f'expected-v{version}.json'

    def missing(self):
        """Paths the steps need that do not exist."""
        need = [self.python, self.tools / 'extract.py', self.tools / 'extract_exefs.py', self.tools / 'extract_romfs.py',
                self.tools / 'build_game.py', self.recomp / 'gen.py',
                self.clang,
                self.deps / 'include', self.deps / 'lib', self.runtime, self.runtime_lib, self.ninja, self.hactool,
                self.xlate, *self.dlls, *(f(v) for v in SUPPORTED for f in (self.patches, self.expected)),
                self.expected('1.0.0')]
        return [str(p) for p in need if not p.exists()]


def is_release(root):
    py = 'python' + EXE if WIN else 'python3'
    sub = '' if WIN else 'bin/'
    return (root / 'python' / sub / py).is_file()


def release_layout(root):
    version = root / 'VERSION'
    py = root / 'python' / ('python' + EXE) if WIN else root / 'python' / 'bin' / 'python3'
    return Layout(
        root=root, dev=False,
        release=version.read_text(encoding='utf-8').strip() if version.is_file() else 'unknown',
        python=py,
        tools=root / 'tools', recomp=root / 'recomp',
        llvm=root / 'llvm', deps=root / 'runtime' / 'deps', runtime=root / 'runtime',
        runtime_lib=root / 'runtime' / 'libfe3hrt.a',
        ninja=root / 'bin' / ('ninja' + EXE), hactool=root / 'bin' / ('hactool' + EXE),
        xlate=root / 'bin' / ('fe3h_xlate' + EXE),
        # Linux: no DLL copying; the game's rpath $ORIGIN finds libSDL3.so* and libopus next to it
        # (bin/ ships them), the system's Vulkan loader serves libvulkan.
        dlls=() if not WIN else (root / 'bin' / 'SDL3.dll', root / 'bin' / 'libopus-0.dll'),
        ini_example=root / 'fe3h.ini.example', temp=root / 'temp')


def dev_layout(root):
    commit = subprocess.run(['git', '-C', str(root), 'rev-parse', '--short', 'HEAD'], capture_output=True,
                            text=True).stdout.strip()
    # Linux dev: the toolchain on PATH (CachyOS: pacman -S clang lld ninja); hactool from toolchain/hactool
    # (tools/build_hactool.py builds it natively on Linux)
    embed = root / 'build' / 'py314-embed' / 'py' / ('python' + EXE)
    if not WIN:
        # A Linux LLVM tree beats everything: toolchain/llvm (this repo's staged one), else the system's.
        staged = root / 'toolchain' / 'llvm'
        which = shutil.which('clang')
        llvm = staged if (staged / 'bin' / 'clang').is_file() else (Path(which).resolve().parent.parent
                                                                   if which else root / 'toolchain' / 'llvm-missing')
        nwhich = shutil.which('ninja')
        ninja = Path(nwhich) if nwhich else root / 'toolchain' / 'ninja-missing'
        # deps: the bundled headers (runtime/deps) when present, else the distro's own tree (/usr has the
        # headers and the .so libs the link needs; the Arch/CachyOS source build). toolchain/deps-mingw is the
        # Windows layout's and never right here - it used to make check.release_incomplete ask for it.
        deps = root / 'runtime' / 'deps' if (root / 'runtime' / 'deps' / 'include').is_dir() else Path('/usr')
        version_file = root / 'VERSION'
        semver = version_file.read_text(encoding='utf-8').strip() if version_file.is_file() else '0.0.0'
        return Layout(
            root=root, dev=True, release=f'{semver}-dev+{commit or "unknown"}',
            python=embed if embed.is_file() else Path(sys.executable),
            tools=root / 'tools', recomp=root / 'recomp',
            llvm=llvm, deps=deps,
            runtime=root / 'runtime', runtime_lib=root / 'build' / 'install-rtlib' / 'libfe3hrt.a',
            ninja=ninja, hactool=root / 'toolchain' / 'hactool' / 'hactool',
            xlate=root / 'build' / 'xlate' / 'fe3h_xlate', dlls=(),
            ini_example=root / 'fe3h.ini.example', temp=root / 'build' / 'install-temp')
    trees = sorted(p.parent.parent for p in (root / 'toolchain').glob('llvm-mingw-*/llvm-mingw-*/bin/clang' + EXE))
    deps = root / 'toolchain' / 'deps-mingw'
    # FE3H: without the release toolchain, the MSYS2 UCRT64 tree the usual build uses (tools/build_game.py): its
    # bin/clang.exe, include/ and lib/, and the DLLs the exe loads from its bin/.
    if not trees and (UCRT / ('clang' + EXE)).is_file():
        trees = [UCRT.parent]
    if not deps.is_dir() and (UCRT.parent / 'include').is_dir():
        deps = UCRT.parent
    version_file = root / 'VERSION'
    semver = version_file.read_text(encoding='utf-8').strip() if version_file.is_file() else '0.0.0'
    return Layout(
        root=root, dev=True, release=f'{semver}-dev+{commit or "unknown"}',
        python=embed if embed.is_file() else Path(sys.executable),
        tools=root / 'tools', recomp=root / 'recomp',
        llvm=trees[-1] if trees else root / 'toolchain' / 'llvm-mingw-missing', deps=deps,
        runtime=root / 'runtime', runtime_lib=root / 'build' / 'install-rtlib' / 'libfe3hrt.a',
        ninja=UCRT / ('ninja' + EXE), hactool=root / 'toolchain' / 'hactool' / ('hactool' + EXE),
        xlate=root / 'build' / 'xlate' / ('fe3h_xlate' + EXE),
        dlls=tuple(deps / 'bin' / n for n in ('SDL3.dll', 'libopus-0.dll', 'libiconv-2.dll') if (deps / 'bin' / n).is_file())
        if deps == UCRT.parent else tuple(sorted((deps / 'bin').glob('*.dll'))),
        ini_example=root / 'fe3h.ini.example', temp=root / 'build' / 'install-temp')


def find(root=None):
    """The layout of root (default: the folder above this package)."""
    root = Path(root or Path(__file__).resolve().parent.parent).resolve()
    return release_layout(root) if is_release(root) else dev_layout(root)
