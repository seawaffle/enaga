"""The caches, on the emulator's data cache model (smpltrek-re, "Data cache model"): it counts the misses the C6748's
L1D (32 KiB, 2 ways, 64-byte lines) and L2 (256 KiB, 4 ways, 128-byte lines) would have, and charges no cycles, so
a layout that thrashes the unit's cache is seen here although the emulator's loads don't show it.

- The app heap staggers large blocks across L2's sets (runtime/runtime.cpp): eight 64 KiB rings allocated one by
  one start in eight different sets.
- tests/apps/rings: eight rings 64 KiB apart, written and read together, thrash L2 (STRATA's HALL reverb, which
  cost about 40 points of load on a unit and 4-5 on the emulator); the same rings from the heap don't.
- Enaga's own effects (the synth example's reverb and stereo delay) stay under the docs' budget of 2 L2 misses an
  audio frame for the whole firmware and app.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest discover -s tests -p test_cache.py -v
"""
import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402
from emulate import MS, Emulation  # noqa: E402

BOOT = 2500 * MS                       # Enaga up and the app started
L2_SETS, L2_LINE = 512, 128            # 256 KiB, 4 ways: 64 KiB a way


def l2_misses(counts):
    return counts["l2_load_misses"] + counts["l2_store_misses"]


def data_symbol(elf, name):
    out = subprocess.run([str(paths.tool("nm")), str(elf)], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    raise KeyError(name)


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
@unittest.skipUnless(paths.emulator_present(), "ENAGA_EMULATOR not set to the SmplTrek emulator directory")
class Cache(unittest.TestCase):
    def test_rings_64_kib_apart_thrash_l2_and_the_heaps_dont(self):
        with Emulation(HERE / "apps" / "rings") as emu:
            self.assertIsNone(emu.run(BOOT)["error"])
            self.assertTrue(emu.word("app_current"), emu.log())
            at = data_symbol(emu.app_elf, "g_apart")
            rings = [int.from_bytes(emu.cpu.read(at + 4 * i, 4), "little") for i in range(8)]
            self.assertEqual(len({(ring // L2_LINE) % L2_SETS for ring in rings}), 8, [hex(r) for r in rings])
            emu.cache_start()
            self.assertIsNone(emu.run(200 * MS)["error"])
            counts = emu.cache_counts()
            together = l2_misses(counts["functions"]["rings_together"])
            apart = l2_misses(counts["functions"]["rings_apart"])
            print(f"\nL2 misses an audio frame: rings 64 KiB apart {together:.2f}, from the heap {apart:.2f}")
            self.assertGreater(together, 4.0)      # about one a ring a frame: every write head evicts another
            self.assertLess(apart, 1.0)         # each ring starts a new line every 32 frames: 0.5

    def test_enagas_effects_stay_in_the_budget(self):
        with Emulation(ENAGA / "examples" / "synth") as emu:
            self.assertIsNone(emu.run(BOOT)["error"])
            emu.cache_start()
            self.assertIsNone(emu.run(200 * MS)["error"])
            counts = emu.cache_counts()
            print("\n" + emu.cache_text(top=8))
            for name in ("reverb_chunk", "stereo_delay_chunk"):
                with self.subTest(function=name):
                    self.assertIn(name, counts["functions"])
                    self.assertLess(l2_misses(counts["functions"][name]), 0.5)
            self.assertLess(l2_misses(counts["total"]), 2.0)


if __name__ == "__main__":
    unittest.main()
