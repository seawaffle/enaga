#!/usr/bin/env python3
"""Assemble a PRU program into a C header of 32-bit words, as Hako commits its PRU keeper
(https://github.com/chalkwalk/hako, stock/keeper.h), so building Enaga never needs the PRU assembler.

    python3 -B tools/pru_asm.py firmware/pru/pru_script.S         # writes firmware/pru/pru_script.h

Needs GNU binutils built for the PRU (pru-as, pru-ld, pru-objcopy) on PATH or in PRU_BINUTILS (their bin folder):
configure binutils with --target=pru (2.42 checked; it assembles Hako's keeper.S to the same words) and build
all-gas all-ld all-binutils (MAKEINFO=true if makeinfo is missing). The C6748's PRUs are PRUv1: use none of the
later cores' instructions (MAC, XFR, LMBD, the scratchpad)."""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def tool(name):
    folder = os.environ.get("PRU_BINUTILS")
    path = Path(folder) / name if folder else shutil.which(name)
    if not path or not Path(path).exists():
        sys.exit(f"{name} not found: put binutils built for --target=pru on PATH or set PRU_BINUTILS")
    return str(path)


def assemble(source):
    with tempfile.TemporaryDirectory() as work:
        obj, elf, raw = (Path(work) / n for n in ("p.o", "p.elf", "p.bin"))
        subprocess.run([tool("pru-as"), str(source), "-o", str(obj)], check=True)
        subprocess.run([tool("pru-ld"), str(obj), "-o", str(elf)], check=True)
        subprocess.run([tool("pru-objcopy"), "-O", "binary", "-j", ".text", str(elf), str(raw)], check=True)
        data = raw.read_bytes()
    if not data or len(data) % 4 or len(data) > 4096:
        sys.exit(f"{source}: {len(data)} bytes of code (a PRU holds 4096)")
    return struct.unpack(f"<{len(data) // 4}I", data)


def header(source, words, name):
    rows = [", ".join(f"0x{w:08x}" for w in words[i:i + 6]) for i in range(0, len(words), 6)]
    body = "".join(f"    {row},\n" for row in rows)
    return (f"/* SPDX-License-Identifier: MIT */\n/* {source.name} assembled by tools/pru_asm.py (binutils --target=pru); "
            f"do not edit */\n#include <stdint.h>\nstatic const uint32_t {name}[] = {{\n{body}}};\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("source", type=Path)
    ap.add_argument("--name", help="the array's name (default: the file's stem + _code)")
    args = ap.parse_args()
    words = assemble(args.source)
    out = args.source.with_suffix(".h")
    out.write_text(header(args.source, words, args.name or args.source.stem + "_code"))
    print(f"wrote {out}: {len(words)} instructions")


if __name__ == "__main__":
    main()
