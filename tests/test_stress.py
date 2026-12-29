"""The stress run's app (tests/apps/stress) on the emulator, short (SMALL.TXT in its folder: a 2 s file, a 6 s
run): both players, the recording, the region loads and the saves must all come out right, every sample. The
emulator's card has no real timing, so underruns, GAP and LAG are only what a unit shows (tests/unit/stress.py).

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_stress
"""
import re
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402

MS = 372_000
WORK = paths.BUILD / "stress"


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class Stress(unittest.TestCase):
    NAME = "STRESS"

    @classmethod
    def setUpClass(cls):
        from emulate import Emulation
        WORK.mkdir(parents=True, exist_ok=True)
        (WORK / "small.txt").write_bytes(b"1")
        files = {f"/ENAGA/DATA/{cls.NAME}/SMALL.TXT": WORK / "small.txt"}
        with Emulation(HERE / "apps" / "stress", card_files=files, card_mib=32, name=cls.NAME) as emu:
            cls.log, cls.error = [], None
            for _ in range(4000):
                for line in emu.report()["log"]:            # the report keeps only the latest lines
                    if line not in cls.log:
                        cls.log.append(line)
                if "ST DONE" in cls.log or cls.error:
                    break
                cls.error = emu.run(20 * MS)["error"]

    def line(self, prefix):
        found = [t for t in self.log if t.startswith(prefix)]
        self.assertEqual(len(found), 1, f"{prefix}: {self.log}")
        return [int(v) for v in re.findall(r"\d+", found[0])]

    def test_it_runs_to_the_end(self):
        self.assertIsNone(self.error)
        self.assertIn("ST DONE", self.log)
        self.assertFalse([t for t in self.log if t.startswith("ST FAIL")])
        self.assertIn("ST RUN 6", self.log)

    def test_every_sample_right(self):
        mism, under, laps = self.line("ST A ")
        self.assertEqual(mism, 0)
        self.assertGreaterEqual(laps, 10)                   # 6 s round a 0.5 s loop
        mism, under, seeks, mean, top = self.line("ST B ")
        self.assertEqual(mism, 0)
        self.assertGreaterEqual(seeks, 4)
        frames, lost = self.line("ST REC ")
        self.assertEqual(lost, 0)
        self.assertGreater(frames, 6 * 48000 - 4800)
        checked, mism = self.line("ST CHECK ")
        self.assertEqual((checked, mism), (frames, 0))

    def test_the_loads_and_saves(self):
        loads, bad, _ = self.line("ST LOAD ")
        self.assertGreaterEqual(loads, 2)
        self.assertEqual(bad, 0)
        saves, bad, _ = self.line("ST SAVE ")
        self.assertGreaterEqual(saves, 1)
        self.assertEqual(bad, 0)

    def test_the_measures_are_there(self):
        self.line("ST GAP ")
        self.line("ST LAG ")
        self.line("ST CALL ")
        self.assertIn("ST MIX -", self.log)


class StressTight(Stress):
    """The T mix (tests/unit/mixes.py): 64 KiB player rings and a 256 KiB recording ring, the rest as STRESS."""
    NAME = "STRESST"

    def test_the_measures_are_there(self):
        self.line("ST CALL ")
        self.assertIn("ST MIX T", self.log)


class StressQuiet(Stress):
    """The S and L mixes together (names stop at 8 letters): no saves, no region loads."""
    NAME = "STRESSSL"

    def test_the_loads_and_saves(self):
        self.assertEqual(self.line("ST LOAD "), [0, 0, 0])
        self.assertEqual(self.line("ST SAVE "), [0, 0, 0])

    def test_the_measures_are_there(self):
        self.line("ST GAP ")
        self.line("ST CALL ")
        self.assertIn("ST MIX SL", self.log)


if __name__ == "__main__":
    unittest.main()
