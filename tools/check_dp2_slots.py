#!/usr/bin/env python3
"""Finds the code GCC 13.3's C6x back end could emit before tools/patches/gcc-13.3.0-tic6x-dp2-cost.patch, in a
C6000 object's disassembly. A two-cycle "dp2" instruction (SPDP, float to double, or
RCPDP) writes its result's high register a cycle late; the back end gave it no latency against a later write of
the same register, so it could put that write in the next cycle (two writes of a register in one cycle: undefined),
or put the instruction in a branch's last delay slot, where the late half lands in the code branched to. Exits 1
and lists each if any is found.

    python3 -B tools/check_dp2_slots.py build/firmware/enaga.elf build/apps/*/app.elf
"""
import re
import subprocess
import sys
from pathlib import Path

OBJDUMP = Path(__file__).resolve().parent / "tic6x" / "bin" / "tic6x-elf-objdump"
# GCC's type "dp2" (gcc/config/c6x/c6x.md): SPDP (float to double) and RCPDP, the high register a cycle late
DP2 = {"spdp", "rcpdp"}
BRANCH = re.compile(r"^(?:\[!?[ab]\d+\]\s+)?(b|bnop|bdec|bpos|ret|retp|callret|callnop)\b")   # CALLP: its own nops
LINE = re.compile(r"^\s*([0-9a-f]+):\s+[0-9a-f]{4,8}\s+(\|\|\s*)?(.*)$")


def packets(text):
    """(address, [instructions]) for each execute packet, with `nop N` and `bnop ..., N` giving its cycles."""
    current = None
    for line in text.splitlines():
        m = LINE.match(line)
        if not m:
            continue
        address, parallel = m.group(1), m.group(2)
        insns = [i.strip() for i in m.group(3).split("||") if i.strip()]   # some lines carry a parallel one
        if parallel and current:
            current[1].extend(insns)
        else:
            if current:
                yield current
            current = (int(address, 16), insns)
    if current:
        yield current


def cycles(insns):
    if any(mnemonic(i) == "callp" for i in insns):
        return 6                               # CALLP fills its five delay slots with nops
    for insn in insns:
        m = re.match(r"^nop\s+(\d+)", insn)
        if m:
            return max(1, int(m.group(1)))
        m = re.match(r"^(?:\[!?[ab]\d+\]\s+)?(bnop|addkpc)\b.*,\s*(\d+)\s*$", insn)   # their own nops
        if m:
            return max(1, int(m.group(2)) + (m.group(1) == "addkpc"))
    return 1


def mnemonic(insn):
    return re.sub(r"^\[!?[ab]\d+\]\s+", "", insn).split()[0].split(".")[0].lower() if insn else ""


def dests(insn):
    """The registers an instruction writes: its last operand, a register or a pair (stores write memory)."""
    op = mnemonic(insn)
    if op.startswith("st") or op in ("b", "bnop", "nop", "callp"):
        return set()
    last = insn.split()[-1].split(",")[-1]
    return {r for r in last.split(":") if re.fullmatch(r"[ab]\d+", r)}


def single_cycle(insn):
    """Writes its result in its first cycle, where the dp2 instruction's late half lands. Loads, multiplies and the
    floating-point instructions write later."""
    op = mnemonic(insn)
    return not (op.startswith(("ld", "mpy")) or op.endswith(("dp", "sp", "sp2")) or
                op in ("dpint", "dptrunc", "spint", "sptrunc", "intdpu", "intspu", "dpsp"))


def high(insn):
    """The register of a pair written a cycle late: the high one, first in "a5:a4"."""
    last = insn.split()[-1].split(",")[-1]
    return last.split(":")[0] if ":" in last else None


def check(path):
    run = subprocess.run([str(OBJDUMP), "-d", str(path)], capture_output=True, text=True)
    if run.returncode:
        return None                            # not GCC's (TI's cl6x objects): not this back end's code
    text = run.stdout
    found, pending = [], []                    # cycles left for each branch in flight
    late = set()                               # registers a dp2 instruction in the last cycle still writes
    for address, insns in packets(text):
        n = cycles(insns)
        if late and any(dests(i) & late for i in insns if single_cycle(i)):
            found.append((address, insns))
        late = {high(i) for i in insns if mnemonic(i) in DP2 and high(i)} if n == 1 else set()
        for left in pending:
            # the packet's instructions issue in its first cycle, delay slot 6 - left; the last is slot 5
            if left == 1 and any(mnemonic(i) in DP2 for i in insns):
                found.append((address, insns))
        pending = [left - n for left in pending if left - n > 0]
        for insn in insns:
            if BRANCH.match(insn):
                nops = re.match(r"^(?:\[!?[ab]\d+\]\s+)?bnop\b.*,\s*(\d+)\s*$", insn)
                slots = 5 - (int(nops.group(1)) if nops else 0)
                if slots > 0:
                    pending.append(slots)
    return found


def main(argv):
    bad = skipped = 0
    for path in argv:
        found = check(path)
        if found is None:
            skipped += 1
            continue
        for address, insns in found:
            print(f"{path}: {address:08x}: " + " || ".join(insns))
            bad += 1
    print(f"{len(argv) - skipped} checked, {skipped} not GNU objects, {bad} found")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
