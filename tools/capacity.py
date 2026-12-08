#!/usr/bin/env python3
"""Capacity benchmark B3 on the emulator (docs/benchmark-plan.md): runs tests/apps/capacity, a workload the size of
the stock SmplTrek engine's block, at several sizes, and prints the cycles each part takes per 64-frame block.

    ENAGA_EMULATOR=/path/to/emulator python3 -B tools/capacity.py [--gcc-only] [--json FILE] [--sizes 10x4,16x8]

Each size is TRACKSxVOICES (voices a track). The default build has the DSP library compiled by cl6x (when it is
installed) and the app by GCC; --gcc-only builds both with GCC, as an SDK without cl6x would. The emulator models
no caches or bus waits, so the figures are the core's work alone: compare them with each other and with the stock
engine's on the same emulator, not with a unit's load. The budget is 496,000 cycles a block (372 MHz, 64 frames).
"""
import argparse
import json
import sys
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ENAGA / "tests"))

import paths  # noqa: E402
from emulate import MS, Emulation  # noqa: E402
from test_cache import data_symbol  # noqa: E402

APP = ENAGA / "tests" / "apps" / "capacity"
BUDGET = 496_000
PARTS = ("voices", "eq", "insert", "mix", "send", "master", "player", "record")
DEFAULT_SIZES = ("10x4", "10x0", "10x2", "10x8", "10x16", "4x4", "16x4", "16x16")


def word(emu, sym, index=0):
    return int.from_bytes(emu.cpu.read(sym + 4 * index, 4), "little")


def start(step_ms):
    emu = Emulation(APP)
    sym = {name: data_symbol(emu.app_elf, name) for name in
           ("g_tracks", "g_voices", "g_parts", "g_mean", "g_total", "g_worst", "g_windows", "g_ready")}
    waited = 0
    while not word(emu, sym["g_ready"]):
        error = emu.run(step_ms * MS)["error"]
        waited += step_ms
        if error or waited > 20_000:
            raise RuntimeError(f"capacity app did not start: {error} {emu.log()[-5:]}")
    return emu, sym


def measure(sizes, step_ms=50, limit_ms=4000):
    """{size: {"parts": {...}, "total": mean cycles, "worst": cycles, "enaga_peak": cycles}}, or {"over": True} for
    a size that ran past the budget until Enaga dropped the app (the next size then gets a fresh emulation)."""
    results = {}
    emu = None
    try:
        for size in sizes:
            if emu is None:
                emu, sym = start(step_ms)
            tracks, voices = (int(x) for x in size.split("x"))
            emu.cpu.write(sym["g_tracks"], tracks.to_bytes(4, "little"))
            emu.cpu.write(sym["g_voices"], voices.to_bytes(4, "little"))
            first = word(emu, sym["g_windows"])
            waited = 0
            while word(emu, sym["g_windows"]) < first + 2:     # the first window may straddle the change
                error = emu.run(step_ms * MS)["error"]
                waited += step_ms
                if error:
                    raise RuntimeError(f"{size}: {error}")
                if not emu.word("app_current") or waited > limit_ms:
                    break
            report = emu.report()
            if not emu.word("app_current") or word(emu, sym["g_windows"]) < first + 2:
                results[size] = {"over": True, "overruns": report["audio_overruns"], "log": emu.log()[-2:]}
                emu.close()
                emu = None
                continue
            results[size] = {"parts": {p: word(emu, sym["g_mean"], i) for i, p in enumerate(PARTS)},
                             "total": word(emu, sym["g_total"]), "worst": word(emu, sym["g_worst"]),
                             "enaga_peak": report["audio_cycles_peak"], "overruns": report["audio_overruns"]}
    finally:
        if emu is not None:
            emu.close()
    return results


def table(results):
    head = f"{'size':>6} " + " ".join(f"{p:>7}" for p in PARTS) + f" {'total':>8} {'worst':>8} {'budget':>7}"
    lines = [head]
    for size, r in results.items():
        if r.get("over"):
            lines.append(f"{size:>6} over the budget: Enaga dropped the app ({' '.join(r['log'])})")
            continue
        cells = " ".join(f"{r['parts'][p]:7}" for p in PARTS)
        lines.append(f"{size:>6} {cells} {r['total']:8} {r['worst']:8} {100 * r['total'] / BUDGET:6.1f}%")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--gcc-only", action="store_true", help="the library built by GCC as well as the app")
    parser.add_argument("--sizes", default=",".join(DEFAULT_SIZES), help="TRACKSxVOICES, comma-separated")
    parser.add_argument("--json", type=Path, help="also write the figures here")
    args = parser.parse_args()
    if not paths.emulator_present():
        sys.exit("ENAGA_EMULATOR is not set to the SmplTrek emulator directory")
    sizes = [s.strip() for s in args.sizes.split(",") if s.strip()]
    if args.gcc_only:
        with mock.patch.object(paths, "TI_CGT", None):
            results = measure(sizes)
    else:
        results = measure(sizes)
    build = "gcc-only" if args.gcc_only or not paths.ti_present() else "cl6x library"
    print(f"cycles per 64-frame block, {build}, emulator (no cache costs); budget {BUDGET:,}")
    print(table(results))
    if args.json:
        args.json.write_text(json.dumps({"build": build, "budget": BUDGET, "results": results}, indent=1))


if __name__ == "__main__":
    main()
