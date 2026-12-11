"""The apps of unit session 27 on the emulator: BASICS through its script (tests/unit/benchmark/b9_basics.py), then its
listening mode; and USBHOST, which must not touch the port while a cable is in, and must leave USB working. The emulator
has no USB host mode, so forcing it and starting a session are left out (g_dry_run) and the answer is UNCLEAR.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_session_apps
"""
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402
import unit_test  # noqa: E402
from test_cache import data_symbol  # noqa: E402

MS = 372_000
PHY = 0x01C14184


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class SessionApps(unittest.TestCase):
    def setUp(self):
        self.client, self.emu = unit_test.emulator_client()
        self.addCleanup(self.emu.close)

    def test_basics(self):
        with tempfile.TemporaryDirectory() as folder:
            results = unit_test.run_scripts(self.client, [HERE / "unit" / "benchmark" / "b9_basics.py"],
                                            Path(folder) / "packages", Path(folder) / "out", on_unit=False)
            said = (Path(folder) / "out" / "transcript.txt").read_text()
        self.assertEqual((results[0]["failed"], results[0]["error"]), (0, None), said)
        self.client.turn("A", 12)
        self.client.turn("B", 1)
        self.client.release()
        self.emu.run(50 * MS)
        self.assertEqual([self.emu.cpu.codec_register(0, r) for r in (15, 16)], [24, 24])
        self.assertEqual(self.emu.word("app_frame_ms"), 33)

    def test_usbhost_waits_for_the_cable_and_leaves_usb_working(self):
        built = build_app.build(HERE / "apps" / "usbhost", paths.BUILD / "apps" / "usbhost", "USBHOST")
        self.assertEqual(self.client.send_app(built["package"]), "APP RUNNING")
        read = lambda: int.from_bytes(self.emu.cpu.read(PHY, 4), "little")  # noqa: E731
        before = read()
        self.assertEqual(before >> 13 & 3, 0)
        self.emu.cpu.write(data_symbol(built["elf"], "g_dry_run"), (1).to_bytes(4, "little"))
        self.assertIsNone(self.emu.run(4000 * MS)["error"])
        self.assertEqual(read(), before)                     # the cable is in: nothing done
        self.assertFalse([t for t in self.emu.report()["log"] if t.startswith("UH ")])

        self.emu.cpu.usb_detach()
        self.assertIsNone(self.emu.run(4000 * MS)["error"])
        log = [t for t in self.emu.report()["log"] if t.startswith("UH ")]
        self.assertEqual([t.split()[1] for t in log], ["A", "B", "A2", "C", "D", "UNCLEAR"], log)
        self.assertEqual(read() & ~(1 << 16), before & ~(1 << 16))

        self.emu.cpu.usb_attach()                            # the computer again: the debug port answers
        self.emu.cpu.usb_enumerate()
        status = dict(line.split(" ", 1) for line in self.client.status() if " " in line)
        self.assertEqual((status["APP"], status["CRASH"]), ("USBHOST", "-"))


if __name__ == "__main__":
    unittest.main()
