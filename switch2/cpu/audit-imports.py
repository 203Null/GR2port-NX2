#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""List local GR2 ELF relocations and direct calls from the executable entry."""
import argparse
from collections import Counter
import csv
from pathlib import Path
import re
import sys

TOOLS = Path(__file__).resolve().parents[2] / "third_party/recompiler/tools/recomp"
sys.path.insert(0, str(TOOLS))
from ps4elf import module

PRX_PATHS = (
    "sce_module/libc.prx",
    "sce_module/libSceFios2.prx",
    "sce_module/libSceJobManager.prx",
    "sce_module/libSceNpToolkit.prx",
    "sysdata/libSceSecure.prx",
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", type=Path, required=True)
    parser.add_argument("--scan", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--grr-shims", type=Path, help="Generated GRR shim_names.h")
    args = parser.parse_args()
    imports = {
        int(row["stub"], 16): row["name"]
        for row in csv.DictReader((args.scan / "imports.tsv").read_text().splitlines(), delimiter="\t")
    }
    names = dict(re.findall(r'\{"([^"#]+)(?:#[^"]*)?","([^"]+)"\}',
                            (TOOLS / "import_names.inc").read_text()))
    grr = set()
    if args.grr_shims:
        grr = set(re.findall(r"^#define _shim_(\w+) ", args.grr_shims.read_text(), re.M))
    images = {Path(p).name: module(args.game / p) for p in ("eboot.bin", *PRX_PATHS)}
    local = {
        sym["identity"][:2]: image
        for image, data in images.items()
        for sym in data["symbols"]
        if sym["identity"] and sym["section"]
    }
    args.out.mkdir(parents=True, exist_ok=True)
    with (args.out / "relocations.tsv").open("w", newline="") as stream:
        out = csv.writer(stream, delimiter="\t")
        out.writerow(("image", "offset", "type", "nid", "name", "library", "module",
                      "candidate_provider", "grr_shim_name"))
        for image, data in images.items():
            counts = Counter()
            for offset, kind, index, _ in data["relocs"]:
                sym = data["symbols"][index]
                if sym["identity"]:
                    nid, library, mod = sym["identity"]
                    name = names.get(nid, nid)
                    provider = local.get((nid, library), "host")
                    out.writerow((image, hex(offset), kind, nid, name, library[0], mod[0], provider,
                                  int(name in grr)))
                    if not sym["section"]:
                        counts[provider, mod[0]] += 1
                else:
                    out.writerow((image, hex(offset), kind, "", sym["name"], "", "", "", ""))
            segments = [p for p in data["ph"] if p["type"] in (1, 0x61000010)]
            print(image, f"entry={data['header'][4]:#x}",
                  f"segment_end={max(p['vaddr'] + p['memsz'] for p in segments):#x}",
                  f"tls={[(hex(p['vaddr']), p['filesz'], p['memsz'], p['align']) for p in data['ph'] if p['type'] == 7]}",
                  f"relocs={dict(Counter(r[1] for r in data['relocs']))}",
                  f"import_relocs={sum(counts.values())}")
            print("  providers:", ", ".join(f"{p}/{m}={n}" for (p, m), n in counts.most_common()))

    entry = images["eboot.bin"]["header"][4]
    print(f"Direct CALL targets from executable entry {entry:#x}:")
    for row in csv.DictReader((args.scan / "calls.tsv").read_text().splitlines(), delimiter="\t"):
        if int(row["caller"], 16) == entry:
            address = int(row["callee"], 16)
            print(f"  {address:#x} {imports.get(address, '(game function)')}")


if __name__ == "__main__":
    main()
