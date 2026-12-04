"""tools/build_app.py's object cache, sources in subfolders, per-file flags from enaga-app.json and the --loops
report (tests/apps/subfolders), and the same cache in firmware/build.py. Needs the tic6x toolchain; the loop report
also needs TI's cl6x. No emulator.

    python3 -B -m unittest discover -s tests -p test_build_tools.py -v
"""
import json
import shutil
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import objcache  # noqa: E402
import paths  # noqa: E402

APP = HERE / "apps" / "subfolders"
WORK = paths.BUILD / "test-build-tools"


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
class BuildTools(unittest.TestCase):
    def setUp(self):
        shutil.rmtree(WORK, ignore_errors=True)
        objcache.compiled.clear()

    def build(self, out="a", app=APP, **options):
        return build_app.build(app, WORK / out, "SUBFOLDR", **options)

    def test_sources_in_subfolders_build_with_their_own_flags(self):
        built = self.build()
        names = sorted(Path(source).name for source in objcache.compiled)
        self.assertEqual(names, ["app.cpp", "gain.cpp", "mix.ti.c", "runtime.cpp"])
        key = json.loads((WORK / "a" / "dsp__gain.cpp.o.key").read_text())
        self.assertIn("-DGAIN=3", key["command"])
        self.assertIn(f"-I{APP}", key["command"])
        if paths.ti_present():
            self.assertIn("--opt_for_speed=5", json.loads((WORK / "a" / "dsp__mix.ti.c.o.key").read_text())["command"])
            self.assertEqual(built["ti_sources"], ["dsp/mix.ti.c"])
        self.assertGreater(built["payload_size"], 0)

    def test_a_second_build_compiles_nothing_and_gives_the_same_bytes(self):
        first = self.build()["package"]
        objcache.compiled.clear()
        second = self.build()["package"]
        self.assertEqual(objcache.compiled, [])
        self.assertEqual(first, second)
        fresh = self.build("b")["package"]           # nothing cached there: every file compiled again
        self.assertEqual(len(objcache.compiled), 4)
        self.assertEqual(fresh, first)

    def test_a_changed_header_recompiles_only_what_reads_it(self):
        app = WORK / "app"
        shutil.copytree(APP, app)
        self.build(app=app)
        objcache.compiled.clear()
        header = app / "dsp" / "gain.hpp"
        header.write_text(header.read_text() + "\n// changed\n")
        self.build(app=app)
        self.assertEqual(sorted(Path(source).name for source in objcache.compiled), ["app.cpp", "gain.cpp"])

    def test_flags_for_a_file_that_isnt_a_source_are_refused(self):
        app = WORK / "app"
        shutil.copytree(APP, app)
        manifest = json.loads((app / "enaga-app.json").read_text())
        manifest["apps"][0]["build"]["gcc"]["dsp/gian.cpp"] = ["-O3"]
        (app / "enaga-app.json").write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError, "dsp/gian.cpp"):
            self.build(app=app)

    @unittest.skipUnless(paths.ti_present(), "TI's cl6x not installed")
    def test_the_loop_report_names_each_loop(self):
        loops = self.build(loops=True)["loops"]
        self.assertEqual([(loop["file"], loop["line"], loop["pipelined"]) for loop in loops],
                         [("dsp/mix.ti.c", 7, True), ("dsp/mix.ti.c", 11, False)])
        self.assertIn("Loop contains a call", loops[1]["why"])
        self.assertGreaterEqual(loops[0]["ii"], 1)


if __name__ == "__main__":
    unittest.main()
