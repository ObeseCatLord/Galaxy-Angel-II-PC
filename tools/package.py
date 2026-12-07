#!/usr/bin/env python3
"""Assemble a player-facing folder from a build: the launcher, the five
engines and what they load at run time. No game data is included.

usage: package.py <build-dir> <new-or-empty-out-dir>
Linux builds copy libps2_runtime.so (the launcher puts its own folder on
LD_LIBRARY_PATH); Windows builds copy the .exe files and the DLLs next to them.
"""
import os
import shutil
import sys
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1]
ENGINES = ["ga2_zettai", "ga2_mugen_1", "ga2_mugen_2", "ga2_eigou_1", "ga2_eigou_2"]


def assemble(build, out, bin_dir, windows, suffix):
    for name in ["ga2"] + ENGINES:
        shutil.copy2(bin_dir / (name + suffix), out / (name + suffix))
    if windows:
        for dll in sorted(bin_dir.glob("*.dll")):
            shutil.copy2(dll, out / dll.name)
    else:
        shutil.copy2(build / "ps2xRuntime" / "libps2_runtime.so", out / "libps2_runtime.so")
    shutil.copytree(SOURCE / "native" / "shaders", out / "shaders")
    shutil.copytree(SOURCE / "native" / "buttons", out / "buttons")
    shutil.copytree(SOURCE / "native" / "fonts", out / "fonts")  # the UI font and its licence
    (out / "tools").mkdir()
    shutil.copy2(SOURCE / "tools" / "assets" / "extract_skybox.py", out / "tools" / "extract_skybox.py")
    shutil.copy2(SOURCE / "docs" / "PLAYING.md", out / "README.md")
    shutil.copy2(SOURCE / "docs" / "LANGUAGE_PACKS.md", out / "LANGUAGE_PACKS.md")
    # Language packs shipped with a release (GA2_PACKAGE_MODS: folders holding mod.json).
    for mod in filter(None, os.environ.get("GA2_PACKAGE_MODS", "").split(os.pathsep)):
        shutil.copytree(mod, out / "mods" / Path(mod).name)
    shutil.copy2(SOURCE / "docs" / "STEAM_FRAME.md", out / "STEAM_FRAME.md")
    shutil.copy2(SOURCE / "LICENSE", out / "LICENSE.md")
    shutil.copy2(SOURCE / "VERSION", out / "VERSION")


def package(build, out):
    build = build.resolve()
    if out.is_symlink():
        raise ValueError(f"output must be a directory, not a symlink: {out}")
    out = out.resolve()
    if out == build or out in build.parents or out == SOURCE or out in SOURCE.parents:
        raise ValueError(f"output overlaps the source or build directory: {out}")
    bin_dir = build / "ga2" / "bin"
    if out == bin_dir or out in bin_dir.parents or bin_dir in out.parents:
        raise ValueError(f"output overlaps the build binaries: {out}")
    windows = (bin_dir / "ga2.exe").is_file()
    suffix = ".exe" if windows else ""
    missing = [name + suffix for name in ["ga2", *ENGINES] if not (bin_dir / (name + suffix)).is_file()]
    if not windows and not (build / "ps2xRuntime" / "libps2_runtime.so").is_file():
        missing.append("libps2_runtime.so")
    if missing:
        raise ValueError(f"missing from the build: {', '.join(missing)}")
    if out.exists():
        if not out.is_dir() or any(out.iterdir()):
            raise ValueError(f"output is already in use: {out}. Choose a new or empty directory.")

    out.parent.mkdir(parents=True, exist_ok=True)
    temp = Path(tempfile.mkdtemp(prefix=".ga2-package-", dir=out.parent))
    staged = temp / "package"
    try:
        staged.mkdir()
        assemble(build, staged, bin_dir, windows, suffix)
        # rmdir can only remove an empty destination, including if another process just used it.
        if out.exists():
            out.rmdir()
        staged.rename(out)
    finally:
        shutil.rmtree(temp)
    return windows


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: package.py <build-dir> <new-or-empty-out-dir>")
    build, out = map(Path, sys.argv[1:])
    try:
        windows = package(build, out)
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error
    print(f"packaged {'Windows' if windows else 'Linux'} build in {out}")


if __name__ == "__main__":
    main()
