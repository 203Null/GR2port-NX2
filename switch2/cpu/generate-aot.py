#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the original GR2 generator before compiling its output for Switch 2."""
import argparse
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2] / "src/core/recompiled"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("--work", required=True, type=Path)
    parser.add_argument("--cc", default=os.getenv("CLANG") or "clang",
                        help="Host clang, or a GCC compatibility wrapper")
    parser.add_argument("--ar", default=os.getenv("AR") or "ar")
    args = parser.parse_args()
    for command in (args.cc, args.ar):
        if shutil.which(command) is None:
            parser.error(f"Compiler tool is unavailable: {command}")
    spec = importlib.util.spec_from_file_location("upstream_build_library", ROOT / "build-library.py")
    upstream = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(upstream)

    toolchain = upstream.Toolchain.__new__(upstream.Toolchain)
    toolchain.clang = Path(shutil.which(args.cc)).resolve()
    toolchain.ar = Path(shutil.which(args.ar)).resolve()
    toolchain.version = subprocess.check_output(
        [toolchain.clang, "--version"], text=True
    ).splitlines()[0]
    game = args.game.resolve()
    work = args.work.resolve()
    inputs = ROOT / "inputs"
    paths = [game / "eboot.bin"] + [game / record[1] for record in upstream.MODULES]
    if any(not path.is_file() for path in paths):
        parser.error("Missing one or more local eboot/PRX files: " +
                     ", ".join(str(path) for path in paths if not path.is_file()))
    deps = upstream.zydis(work, toolchain)
    decoder = [deps / "lib/libZydis.a", deps / "lib/libZycore.a"]
    tools, tools_digest = upstream.build_tools(work, toolchain, [deps / "include"], decoder)
    patches = [inputs / p for p in ("patches-all.xml", "hooks.txt", "hookdump.bin", "hookdump.txt")]
    key = {
        "format": upstream.FORMAT,
        "tools": tools_digest,
        "game": upstream.files_digest(paths),
        "inputs": upstream.files_digest([path for path in patches if path.is_file()]),
        "scripts": upstream.files_digest(sorted(upstream.TOOLS.glob("*.py"))),
        "image_base": 0,
    }
    upstream.generate(work / "build", game, inputs, tools, key, 0)


if __name__ == "__main__":
    main()
