"""The audio load figures apps get (enaga::audio_load_average, audio_load_max, audio_overruns; the host table's
last entries), on the emulator with tests/apps/load: a callback whose work is set, then about tripled (STEP 1),
then 20 blocks far over budget (STEP 2).

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest discover -s tests -p test_load.py -v
"""
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402
from emulate import MS, Emulation  # noqa: E402
from test_cache import data_symbol  # noqa: E402

BOOT = 2500 * MS


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
@unittest.skipUnless(paths.emulator_present(), "ENAGA_EMULATOR not set to the SmplTrek emulator directory")
class Load(unittest.TestCase):
    def test_average_window_and_overruns_follow_a_known_load(self):
        with Emulation(HERE / "apps" / "load") as emu:
            def read(name):
                return int.from_bytes(emu.cpu.read(data_symbol(emu.app_elf, name), 4), "little")
            self.assertIsNone(emu.run(BOOT)["error"])
            self.assertTrue(emu.word("app_current"), emu.log())
            light = read("g_last")
            self.assertGreater(light, 20)
            self.assertAlmostEqual(read("g_average"), light, delta=light * 0.1 + 2)   # steady: the average is the load
            self.assertAlmostEqual(read("g_max"), light, delta=light * 0.1 + 2)
            self.assertEqual(read("g_overruns"), 0)

            emu.key(32, True); emu.run(20 * MS); emu.key(32, False)
            emu.run(30 * MS)                          # a few blocks into the heavier load
            heavy = read("g_last")
            self.assertGreater(heavy, 2.5 * light)
            self.assertLess(read("g_average"), (light + heavy) / 2)   # still rising: smoothed over 0.34 s
            self.assertAlmostEqual(read("g_max"), heavy, delta=heavy * 0.1 + 2)
            emu.run(1500 * MS)
            self.assertAlmostEqual(read("g_average"), heavy, delta=heavy * 0.1 + 2)
            self.assertEqual(read("g_overruns"), 0)

            emu.key(33, True); emu.run(20 * MS); emu.key(33, False)
            emu.run(500 * MS)
            self.assertGreaterEqual(read("g_overruns"), 20)
            self.assertGreater(read("g_peak"), 1000)
            self.assertAlmostEqual(read("g_max"), heavy, delta=heavy * 0.1 + 2)   # the window was reset since
            self.assertGreater(read("g_updates"), 100)


if __name__ == "__main__":
    unittest.main()
