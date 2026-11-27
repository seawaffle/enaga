"""Atomic read-modify-write on 8- and 16-bit types (runtime/runtime.cpp), on the emulated firmware: tests/apps/atomics
checks every operation in one context, then races audio() against the main loop on a byte and a halfword counter
(fetch_add, and a compare-exchange loop), sharing a word with a byte audio() writes plainly. No update may be lost
and the plain byte must survive; a plain 32-bit counter raced the same way must lose updates, so the race is real.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_atomics
"""
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

MS = 372_000


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class Atomics(unittest.TestCase):
    def test_narrow_atomics_against_the_audio_interrupt(self):
        from emulate import Emulation
        with Emulation(HERE / "apps" / "atomics", "ATOMICS") as emu:
            for _ in range(100):                                  # up to 10 s of emulated time
                self.assertIsNone(emu.run(100 * MS)["error"])
                if "ATOMICS DONE" in emu.report()["log"]:
                    break
            self.assertIn("ATOMICS DONE", emu.report()["log"], emu.report()["log"])
            results = {k: int(v) for k, v in (line.rsplit(" ", 1) for line in
                       emu.card_file("/ENAGA/DATA/ATOMICS/RESULTS.TXT").decode().splitlines())}
        self.assertEqual(results["init_failures"], 0)
        self.assertGreater(results["audio_rounds"], 10_000)       # audio() really ran alongside
        self.assertEqual((results["c8_ok"], results["c16_ok"], results["cx_ok"], results["marker_ok"]), (1, 1, 1, 1))
        self.assertGreater(results["plain_lost"], 0)              # the control: without atomics, updates are lost
        print(f"\natomics: {results['audio_rounds']} audio-side updates; the plain counter lost {results['plain_lost']}")


if __name__ == "__main__":
    unittest.main()
