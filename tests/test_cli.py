"""The `enaga` command (./enaga, tools/enaga_cli.py) in Enaga's repository: the list, what each command runs, how
`enaga test` chooses between an app's PC tests and the suite, and new + build for real. The SDK's own copy is in
test_sdk.py. Host-only, apart from the build (the tic6x toolchain).

    python3 -B -m unittest discover -s tests -p test_cli.py -v
"""
import contextlib
import io
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import enaga_cli  # noqa: E402


@contextlib.contextmanager
def cwd(path):
    old = os.getcwd()
    os.chdir(path)
    try:
        yield
    finally:
        os.chdir(old)


def runs(*argv):
    """What `enaga argv` would run, as paths from the top after the interpreter."""
    cmd = enaga_cli.resolve(list(argv))
    return [str(Path(part).relative_to(ENAGA)) if part.startswith(str(ENAGA)) else part for part in cmd[2:]]


class Cli(unittest.TestCase):
    def test_the_list_names_every_command_and_its_script(self):
        out = subprocess.run([sys.executable, str(ENAGA / "enaga")], capture_output=True, text=True).stdout
        for title in ("Making apps:", "A unit on USB:", "Working on Enaga"):
            self.assertIn(title, out)
        for name in enaga_cli.COMMANDS:
            self.assertRegex(out, rf"(?m)^  {name} ")
        self.assertIn("tools/build_app.py", out)
        self.assertLessEqual(max(len(line) for line in out.splitlines()), 110)

    def test_each_command_runs_its_script(self):
        self.assertEqual(runs("build", "examples/tone"), ["tools/build_app.py", "examples/tone"])
        self.assertEqual(runs("release", "--check"), ["tools/release_app.py", "--check"])
        self.assertEqual(runs("unit", "log"), ["tools/usb_debug.py", "log"])
        self.assertEqual(runs("emulate", "examples/tone", "--cycles", "1"),
                         ["tools/emulate.py", "examples/tone", "--cycles", "1"])
        self.assertEqual(runs("firmware"), ["firmware/build.py"])
        self.assertEqual(runs("sdk", "v9.9.9"), ["tools/make_sdk.py", "v9.9.9"])
        self.assertEqual(runs("unit-test", "--emulator"), ["tools/unit_test.py", "--emulator"])
        self.assertEqual(runs("send", "x.ena"), ["tools/usb_debug.py", "run", "x.ena"])
        self.assertEqual(runs("install", "drums.ena"), ["tools/usb_debug.py", "install", "drums.ena", "DRUMS", "--run"])
        self.assertEqual(runs("install", "drums.ena", "beats"), ["tools/usb_debug.py", "install", "drums.ena", "BEATS",
                                                                 "--run"])

    def test_test_chooses_an_app_or_the_suite(self):
        with cwd(ENAGA):
            self.assertEqual(runs("test"), ["tests/run.py"])
            self.assertEqual(runs("test", "test_cli", "test_e0"), ["tests/run.py", "test_cli", "test_e0"])
            self.assertEqual(runs("test", "examples/sampler"), ["tools/host_test.py", "examples/sampler"])
            self.assertEqual(runs("test", "examples/sampler", "--sanitize"),
                             ["tools/host_test.py", "examples/sampler", "--sanitize"])
        with cwd(ENAGA / "examples" / "sampler"):
            self.assertEqual(runs("test"), ["tools/host_test.py", "."])

    def test_an_unknown_command_says_so(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as stop:
            enaga_cli.resolve(["tset"])
        self.assertIn("no command 'tset'", str(stop.exception))

    @unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
    def test_new_and_build(self):
        with tempfile.TemporaryDirectory() as d:
            app = Path(d) / "loop-box"
            enaga = [sys.executable, str(ENAGA / "enaga")]
            self.assertEqual(subprocess.run(enaga + ["new", str(app)], capture_output=True).returncode, 0)
            self.assertIn('"folder": "LOOP-BOX"', (app / "enaga-app.json").read_text())
            again = subprocess.run(enaga + ["new", str(app)], capture_output=True, text=True)
            self.assertNotEqual(again.returncode, 0)
            self.assertIn("already there", again.stderr)
            built = subprocess.run(enaga + ["build", str(app)], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            self.assertTrue((app / "build" / "APP.ENA").is_file())


if __name__ == "__main__":
    unittest.main()
