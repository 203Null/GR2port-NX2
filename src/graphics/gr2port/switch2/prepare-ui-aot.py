# SPDX-License-Identifier: GPL-2.0-or-later
"""Insert opt-in UI observers around the existing GR2 1.11 AOT indirect call."""
import argparse
from pathlib import Path
import re


PROTOTYPES = """\
#ifdef GR2_AOT_UI_ITEM_WALK
#include <stdint.h>
extern void gr2_aot_ui_item_begin(uint64_t image_base, uint64_t item);
extern void gr2_aot_ui_item_end(uint64_t image_base, uint64_t item);
#endif
"""
SITE = re.compile(r"^L_44d1fc: /\* hook point \*/ .*\n", re.M)
RETURN = re.compile(r"^L_44d202:", re.M)


def transformed(source):
    if "extern void gr2_aot_ui_item_begin(" in source:
        return source, source.count("    gr2_aot_ui_item_begin(B, r[3]);")
    current = 0
    parts = [PROTOTYPES]
    count = 0
    for match in SITE.finditer(source):
        end = RETURN.search(source, match.end())
        if end is None:
            raise ValueError("Existing UI item call has no expected continuation")
        call = source[match.end():end.start()]
        if "0x1050ffdf8948ull" not in match.group() or not call.startswith("r[7] = (r[3]);\n") or \
                "rc_ld((0x10ull + r[0]), 8)" not in call or "B + 0x44d202ull" not in call:
            raise ValueError("Generated site differs from the checked 1.11 UI item call")
        parts.extend((source[current:match.end()],
                      "#ifdef GR2_AOT_UI_ITEM_WALK\n    gr2_aot_ui_item_begin(B, r[3]);\n#endif\n",
                      call,
                      "#ifdef GR2_AOT_UI_ITEM_WALK\n    gr2_aot_ui_item_end(B, r[3]);\n#endif\n"))
        count += 1
        current = end.start()
    return ("".join(parts) + source[current:], count) if count else (source, 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("generated", type=Path, help="directory containing main executable recomp*.c")
    parser.add_argument("--apply", action="store_true", help="modify only the matched generated C files")
    args = parser.parse_args()
    found = 0
    updates = []
    for path in sorted(args.generated.glob("recomp*.c")):
        original = path.read_text()
        if "L_44d1fc:" not in original:
            continue
        prepared, count = transformed(original)
        if count:
            print(f"{path.name}: {count} UI item call site(s)")
            found += count
            if args.apply and prepared != original:
                updates.append((path, prepared))
    if not found:
        raise SystemExit("No known UI item call site. Regenerate the main executable with the upstream hooks.txt")
    for path, prepared in updates:
        path.write_text(prepared, newline="\n")


if __name__ == "__main__":
    main()
