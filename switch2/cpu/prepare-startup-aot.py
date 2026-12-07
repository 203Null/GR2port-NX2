# SPDX-License-Identifier: GPL-2.0-or-later
"""Trace the checked GR2 1.11 startup object and its first mutex operations."""

import argparse
from pathlib import Path
import re


DECLARATION = "extern void gr2_aot_startup_step(uint32_t rva, uint64_t object, uint64_t value);"
FIRST_STORE = "r[0] = ((B + 0x16a9b78ull) & 0xffffffffffffffffull);\nrc_st((0x0ull + r[3]), 8, (r[0]));"
CALL_RETURNS = (0x447535, 0x447542, 0x447554, 0x44755C, 0x447564, 0x44757A, 0x4475B8, 0x44760E)
CALL = re.compile(r"^.* B \+ (0x447[0-9a-f]+)ull.*$", re.M)
END = re.compile(r"^.* B \+ 0x44760eull.*$", re.M)
SUBSYSTEM_TLS = "L_33a30: r[0] = c->tcb;"
SUBSYSTEM_TRACE = "gr2_aot_startup_step(0x33a30,"
SUBSYSTEM_CALL = re.compile(r"^.* B \+ (0x33a52|0x33aaf)ull.*$", re.M)


def observer(rva, value, object_expr="r[3]"):
    return (f"#ifdef GR2_AOT_STARTUP_TRACE\n"
            f"    gr2_aot_startup_step({rva:#x}, {object_expr}, {value});\n#endif\n")


def transform(source):
    count = source.count("\nL_4474bb:")
    if not count or DECLARATION in source:
        return source, count
    pieces = source.split("\nL_4474bb:")
    for i in range(1, len(pieces)):
        end = END.search(pieces[i])
        if end is None:
            raise ValueError("Missing final original startup call")
        body, suffix = pieces[i][:end.end()], pieces[i][end.end():]
        if body.count(FIRST_STORE) != 1:
            raise ValueError("Expected one original startup vtable write in each AOT variant")
        prefix = FIRST_STORE.split("\n", 1)[0]
        body = body.replace(FIRST_STORE, prefix + "\n" + observer(0x4474E4, "r[0]") + FIRST_STORE[len(prefix) + 1:])
        seen = set()

        def instrument(match):
            rva = int(match[1], 16)
            if rva not in CALL_RETURNS:
                return match[0]
            if rva in seen:
                raise ValueError(f"Duplicate startup call returning to {rva:#x}")
            seen.add(rva)
            return observer(rva | 0x80000000, "r[RDI]") + match[0] + "\n" + observer(rva, "r[RAX]").rstrip()

        pieces[i] = CALL.sub(instrument, body) + suffix
        if seen != set(CALL_RETURNS):
            raise ValueError(f"Startup AOT variant has unexpected call sites {seen}")
    header = "#ifdef GR2_AOT_STARTUP_TRACE\n#include <stdint.h>\n" + DECLARATION + "\n#endif\n"
    return header + "\nL_4474bb:".join(pieces), count


def transform_subsystem(source):
    if SUBSYSTEM_TRACE in source:
        return source, 1
    count = source.count(SUBSYSTEM_TLS)
    if not count:
        return source, 0
    if count != 1:
        raise ValueError("Expected one descriptor-list exit in the subsystem AOT function")
    start = source.index(SUBSYSTEM_TLS)
    end = source.index("\nL_33ac2:", start)
    body = source[start:end]
    call_rvas = set()

    def instrument(match):
        rva = int(match[1], 16)
        call_rvas.add(rva)
        argument = "r[RDI]" if rva == 0x33a52 else "r[3]"
        return (observer(rva | 0x80000000, "r[RAX]", argument) + match[0] + "\n"
                + observer(rva, "r[RAX]", argument).rstrip())

    body = SUBSYSTEM_CALL.sub(instrument, body)
    if call_rvas != {0x33a52, 0x33aaf}:
        raise ValueError(f"Unexpected subsystem AOT call sites {call_rvas}")
    body = body.replace(SUBSYSTEM_TLS, "L_33a30:\n"
                        + observer(0x33a30, "r[1]", "c->tcb") + "r[0] = c->tcb;")
    header = ""
    if DECLARATION not in source:
        header = "#ifdef GR2_AOT_STARTUP_TRACE\n#include <stdint.h>\n" + DECLARATION + "\n#endif\n"
    return header + source[:start] + body + source[end:], count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("generated", type=Path)
    parser.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    updates = []
    startup_found = False
    subsystem_found = False
    for path in sorted(args.generated.glob("recomp*.c")):
        original = path.read_text()
        prepared, count = transform(original)
        prepared, subsystem_count = transform_subsystem(prepared)
        if count:
            startup_found = True
            print(f"{path.name}: {count} startup function variant(s)")
        if subsystem_count:
            subsystem_found = True
            print(f"{path.name}: {subsystem_count} subsystem function(s)")
        if prepared != original:
            updates.append((path, prepared))
    if not startup_found:
        raise SystemExit("No checked GR2 1.11 startup code found")
    if not subsystem_found:
        raise SystemExit("No checked GR2 1.11 subsystem code found")
    if args.apply:
        for path, prepared in updates:
            path.write_text(prepared, newline="\n")


if __name__ == "__main__":
    main()
