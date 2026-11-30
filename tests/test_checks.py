"""build_app.py --checks on the emulator: an app built with it is stopped at a null or misaligned pointer, the reason
naming the file and line; built without, a misaligned read goes on (it returns the aligned word below: the C674x
does not fault on it, nor on a null read, which the emulator stops at instead of returning garbage).

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_checks
"""
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

BOOT = 300_000_000
MS = 372_000
STEP1 = 32
APP = HERE / "apps" / "checks"


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class Checks(unittest.TestCase):
    def run_app(self, checks, key):
        from emulate import Emulation
        out = paths.BUILD / "apps" / ("checks-on" if checks else "checks-off")
        package = out / "APP.ENA"
        out.mkdir(parents=True, exist_ok=True)
        package.write_bytes(build_app.build(APP, out, "CHECKS", checks=checks)["package"])
        with Emulation(card_files={"/ENAGA/APPS/CHECKS/APP.ENA": package}) as emu:   # the only app: it starts
            self.assertIsNone(emu.run(BOOT)["error"])
            self.assertTrue(emu.report()["app_running"])
            emu.key(key, True)
            self.assertIsNone(emu.run(30 * MS)["error"])
            emu.key(key, False)
            self.assertIsNone(emu.run(30 * MS)["error"])
            r = emu.report()
            self.assertEqual(emu.word("kernel_crashed"), 0)
            return r

    def test_a_null_pointer_stops_a_checked_app(self):
        r = self.run_app(True, STEP1)
        self.assertEqual((r["app_running"], r["crash_reason"]), (False, "NULL POINTER app.cpp:15"))

    def test_a_misaligned_pointer_stops_a_checked_app(self):
        r = self.run_app(True, STEP1 + 1)
        self.assertEqual((r["app_running"], r["crash_reason"]), (False, "MISALIGNED app.cpp:16"))

    def test_unchecked_a_misaligned_read_goes_on(self):   # (the emulator stops at a null read, which the chip does not)
        r = self.run_app(False, STEP1 + 1)
        self.assertTrue(r["app_running"])
        self.assertEqual(r["log"][-1], "MISALIGNED READ")


if __name__ == "__main__":
    unittest.main()
