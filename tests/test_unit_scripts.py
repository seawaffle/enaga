"""The scripts for tests on a unit (tests/unit, tools/unit_test.py) run on the emulator, so each still works
before it is taken to a unit.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_unit_scripts
"""
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402
import unit_test  # noqa: E402


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class UnitScripts(unittest.TestCase):
    def test_every_script_passes_on_the_emulator(self):
        client, emu = unit_test.emulator_client()
        self.addCleanup(emu.close)
        with tempfile.TemporaryDirectory() as folder:
            results = unit_test.run_scripts(client, sorted(unit_test.SCRIPTS.glob("*.py")),
                                            Path(folder) / "packages", Path(folder) / "out", on_unit=False)
            self.assertTrue((Path(folder) / "out" / "transcript.txt").exists())
        self.assertGreaterEqual(len(results), 3)
        for r in results:
            with self.subTest(script=r["script"]):
                self.assertEqual((r["failed"], r["error"]), (0, None))
                self.assertGreater(r["passed"], 0)


if __name__ == "__main__":
    unittest.main()
