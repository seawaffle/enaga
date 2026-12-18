#!/usr/bin/env python3
"""Stage the capacity benchmark's unit session (docs/benchmark-plan.md) into build/benchmark/:

    python3 -B tools/benchmark_card.py

packages/   BENCH, BENCHG (tests/apps/bench, the library by cl6x / by GCC), CAPACITY, CAPACG (tests/apps/capacity,
            the same two ways), CARDCAP (tests/apps/cardcap), CARDLOAD (tests/apps/cardload), SEEKBENCH
            (tests/apps/seekbench), MEMCOST (tests/apps/memcost), BASICS (tests/apps/basics), USBHOST (tests/apps/usbhost;
            started on its own, not by a script)
benchmark/  the scripts (tests/unit/benchmark): b1_library, b3_workload, b4_card, b6_memory, b8_card_load, b9_basics,
            b12_seek
unit_test.py, usb_debug.py   to run them: python unit_test.py --scripts benchmark --packages packages
elf/        each package's app.elf, for `usb_debug.py profile --app`

Nothing goes on the card: the apps are sent from RAM. Needs cl6x (tools/paths.py) for the cl6x builds.
"""
import hashlib
import shutil
import sys
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_app  # noqa: E402
import paths  # noqa: E402

OUT = paths.BUILD / "benchmark"
APPS = {"BENCH": ("bench", True), "BENCHG": ("bench", False), "CAPACITY": ("capacity", True),
        "CAPACG": ("capacity", False), "CARDCAP": ("cardcap", True), "CARDLOAD": ("cardload", True),
        "MEMCOST": ("memcost", True), "BASICS": ("basics", True), "USBHOST": ("usbhost", True),
        "SEEKBENCH": ("seekbench", True)}


def main():
    if not build_app.tools_present():
        print("tic6x GCC not built (tools/build_tic6x_*.sh)", file=sys.stderr)
        return 2
    if not paths.ti_present():
        print("cl6x not installed: BENCH and CAPACITY would be GCC builds", file=sys.stderr)
        return 2
    shutil.rmtree(OUT, ignore_errors=True)
    (OUT / "packages").mkdir(parents=True)
    (OUT / "elf").mkdir()
    for name, (app, ti) in APPS.items():
        with mock.patch.object(paths, "TI_CGT", paths.TI_CGT if ti else None):
            built = build_app.build(paths.ROOT / "tests" / "apps" / app, paths.BUILD / "apps" / f"bench-{name.lower()}", name)
        (OUT / "packages" / f"{name}.ENA").write_bytes(built["package"])
        shutil.copy(paths.BUILD / "apps" / f"bench-{name.lower()}" / "app.elf", OUT / "elf" / f"{name}.elf")
    shutil.copytree(paths.ROOT / "tests" / "unit" / "benchmark", OUT / "benchmark",
                    ignore=shutil.ignore_patterns("__pycache__"))
    for tool in ("unit_test.py", "usb_debug.py"):
        shutil.copy(paths.ROOT / "tools" / tool, OUT / tool)
    for path in sorted(p for p in OUT.rglob("*") if p.is_file()):
        data = path.read_bytes()
        print(f"{path.relative_to(OUT)}  {len(data)} bytes  sha256 {hashlib.sha256(data).hexdigest()}")
    print(f"staged in {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
