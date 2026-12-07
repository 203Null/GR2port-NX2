#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Prepare local clear GR2 code/data and relocation records for the Switch 2 loader."""
import argparse
from pathlib import Path
import struct
import sys

from importlib import import_module

TOOLS = Path(__file__).resolve().parents[2] / "third_party/recompiler/tools/recomp"
sys.path.insert(0, str(TOOLS))
ps4elf = import_module("ps4elf")

IMAGE_PATHS = (
    "eboot.bin", "sce_module/libc.prx", "sce_module/libSceFios2.prx",
    "sce_module/libSceJobManager.prx", "sce_module/libSceNpToolkit.prx",
    "sysdata/libSceSecure.prx",
)
IMAGE_RECORD = struct.Struct("<24sQQQQQQQQQQ")
IMPORT_RECORD = struct.Struct("<12s40s40sHHI")
RELOC_RECORD = struct.Struct("<QqII")
MAGIC = b"GR2IMG1\0"
ALIGNMENT = 0x4000
LIBC_INTERNAL_ALIASES = {
    "eLdDw6l0-bU",  # snprintf
    "-hn1tcVHq5Q",  # sceLibcMspaceCreate
    "OJjm-QOIHlI",  # sceLibcMspaceMalloc
}


def cstr(value, maximum):
    encoded = value.encode("ascii")
    if len(encoded) >= maximum:
        raise ValueError(f"field too long for boot image: {value}")
    return encoded


def aligned(value):
    return (value + ALIGNMENT - 1) & -ALIGNMENT


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    contents = bytearray()
    records = []
    modules = []
    exports = {}
    for path in IMAGE_PATHS:
        name = Path(path).name
        mod = ps4elf.module(args.game / path)
        loads = [p for p in mod["ph"] if p["type"] in (1, 0x61000010)]
        span = max(p["vaddr"] + p["memsz"] for p in loads)
        if span > 128 * 1024 * 1024:
            raise ValueError(f"{name}: module virtual span exceeds 128 MiB")
        base = len(contents)
        contents.extend(bytes(aligned(span)))
        for p in loads:
            if p["filesz"] > p["memsz"]:
                raise ValueError(f"{name}: segment file size exceeds memory size")
            start = base + p["vaddr"]
            contents[start:start + p["filesz"]] = ps4elf.span(mod["elf"], p["offset"], p["filesz"])
        executable = [p for p in loads if p["flags"] & 1]
        if len(executable) != 1:
            raise ValueError(f"{name}: expected one executable segment")
        code = executable[0]
        tls = next((p for p in mod["ph"] if p["type"] == 7), {})
        records.append(IMAGE_RECORD.pack(
            cstr(name, 24), base, span, mod["header"][4] if name == "eboot.bin" else mod["tags"].get(12, 0),
            code["vaddr"], code["filesz"], tls.get("vaddr", 0), tls.get("filesz", 0),
            tls.get("memsz", 0), tls.get("align", 0), mod["tags"].get(13, 0),
        ))
        modules.append((mod, base, loads))
        for sym in mod["symbols"]:
            if sym["identity"] and sym["section"] and sym["binding"] in (1, 2):
                key = (*sym["identity"], sym["type"])
                if key not in exports or sym["binding"] == 1:
                    exports[key] = base + sym["value"]

    external = {}
    relocations = []
    for modid, (mod, base, loads) in enumerate(modules, start=1):
        for dest, kind, index, signed_addend in mod["relocs"]:
            if not any(p["vaddr"] <= dest <= p["vaddr"] + p["memsz"] - 8 for p in loads):
                raise ValueError(f"relocation outside mapped segments: {dest:#x}")
            if kind == 8:
                record = (base + dest, base + signed_addend, 0, 0)
            elif kind == 16:
                record = (base + dest, modid, 1, 0)
            elif kind in (1, 6, 7):
                sym = mod["symbols"][index]
                addend = signed_addend if kind == 1 else 0
                if sym["section"]:
                    record = (base + dest, base + sym["value"] + addend, 0, 0)
                else:
                    identity = sym["identity"]
                    key = (*identity, sym["type"])
                    nid, library, module = identity
                    if (sym["type"] == 2 and nid in LIBC_INTERNAL_ALIASES
                            and library == ("libSceLibcInternal", 1)
                            and module == ("libSceLibcInternal", 257)):
                        key = (nid, ("libc", 1), ("libc", 257), 2)
                    if key in exports:
                        record = (base + dest, exports[key] + addend, 0, 0)
                    else:
                        slot = external.setdefault((*identity, sym["type"]), len(external))
                        record = (base + dest, addend, 2, slot)
            else:
                raise ValueError(f"unsupported x86-64 relocation {kind}")
            relocations.append(RELOC_RECORD.pack(*record))

    refs = [
        IMPORT_RECORD.pack(cstr(nid, 12), cstr(lib[0], 40), cstr(mod[0], 40),
                           lib[1], mod[1], symtype)
        for nid, lib, mod, symtype in external
    ]
    args.out.parent.mkdir(parents=True, exist_ok=True)
    part = args.out.with_suffix(args.out.suffix + ".partial")
    with part.open("wb") as stream:
        stream.write(struct.pack("<8sQIIII", MAGIC, len(contents), len(records), len(refs),
                                 len(relocations), 0))
        stream.writelines(records)
        stream.writelines(refs)
        stream.writelines(relocations)
        stream.write(contents)
    part.replace(args.out)
    print(f"{args.out}: {len(records)} images, {len(contents):,} image bytes, "
          f"{len(relocations):,} relocations, {len(refs):,} unique external imports")


if __name__ == "__main__":
    main()
