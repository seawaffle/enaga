"""The screen page's protocol client (tools/screen/debug_port.js) against the firmware's debug port on the emulator:
tests/screen_client.js runs the client under Node, and this relays its SysEx to and from the emulator's USB host,
with the emulator's clock as its time. Hello, screens whole, input queued before a waiting screen, a refused
request, what the unit holds, the menu opened with F1 + POWER, a knob, and an app sent and started from RAM.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_screen_page
"""
import json
import os
import select
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402
from test_usb_debug import Emulated  # noqa: E402


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present() and shutil.which("node"),
                     "needs ENAGA_EMULATOR, the toolchain and Node")
class ScreenPage(Emulated):
    def drive(self, env=None):
        """Runs tests/screen_client.js, relaying its SysEx to the emulator on its clock; its result."""
        node = subprocess.Popen(["node", str(HERE / "screen_client.js")], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, text=True, bufsize=1, env={**os.environ, **(env or {})})
        self.addCleanup(node.kill)
        result, sent = None, 0
        while result is None and self.transport.emulated_ms < 40_000:
            while select.select([node.stdout], [], [], 0.05 if sent else 0.5)[0]:
                m = json.loads(node.stdout.readline())
                self.assertNotIn("error", m, m.get("error"))
                if "send" in m:
                    self.transport.send(bytes(m["send"]))
                    sent += 1
                if "result" in m:
                    result = m["result"]
                    break
            if result is not None:
                break
            self.transport.run_ms(5)
            for sysex in self.transport.receive(0):
                node.stdin.write(json.dumps({"recv": list(sysex)}) + "\n")
            node.stdin.write(json.dumps({"now": self.transport.emulated_ms}) + "\n")
        self.assertIsNotNone(result, "the client did not finish")
        self.assertRegex(result["hello"], r"^ENAGA \d+\.\d+\.\d+ \d+$")
        return result

    def test_the_page_client_sends_an_app(self):
        package = paths.BUILD / "apps" / "screen-page-tone" / "TONE.ENA"
        package.parent.mkdir(parents=True, exist_ok=True)
        package.write_bytes(build_app.build(HERE.parent / "examples" / "tone", package.parent, "TONE")["package"])
        self.assertEqual(self.drive({"SEND_APP": str(package)})["sent"], "APP RUNNING")
        self.assertEqual(self.emu.report()["log"][-2:], ["tone ready", "TONE"])

    def test_the_page_client_sees_an_installed_app_refuse(self):
        """Installed and run, an app starts from the card, and a refusal names its folder ("NOPE FAILED TO START"):
        the Apps page must report it at once, not wait 15 s for the app to run."""
        package = paths.BUILD / "apps" / "screen-page-refuse" / "REFUSE.ENA"
        package.parent.mkdir(parents=True, exist_ok=True)
        package.write_bytes(build_app.build(HERE / "apps" / "refuse", package.parent, "REFUSE")["package"])
        result = self.drive({"SEND_APP": str(package), "SEND_FOLDER": "NOPE"})
        self.assertEqual(result.get("refused"), "NOPE FAILED TO START", result)   # not "... not running after 15 s"

    def test_the_page_client_lists_the_apps_installed(self):
        apps = self.drive({"LIST_APPS": "1"})["apps"]
        self.assertTrue(apps, apps)
        for a in apps:
            self.assertEqual(sorted(a), ["crc", "folder", "name"])
            self.assertRegex(a["crc"], r"^[0-9a-f]{8}$")

    def test_the_page_client_reads_what_the_unit_holds(self):
        self.emu.key(33, True)                                     # STEP 2 and OK on the unit, VALUE turned twice
        self.emu.key(23, True)
        self.emu.turn(4, 2)
        self.transport.run_ms(30)
        self.assertEqual(self.drive({"UNIT_INPUT": "1"})["input"], {"keys": [23, 33], "pads": [], "knobs": [0, 0, 0, 0, 2]})

    def test_the_page_client_sends_a_data_file(self):
        data = bytes(range(256)) * 5 + b"end"
        local = paths.BUILD / "screen-page-file.bin"
        local.write_bytes(data)
        result = self.drive({"SEND_FILE": str(local)})
        self.assertEqual((result["before"], result["after"]), ({"there": False, "size": 0},
                                                               {"there": True, "size": len(data)}))
        self.assertEqual(self.emu.card_file("/ENAGA/DATA/DRUMS/KITS/Kick 1.wav"), data)

    def test_the_page_client_with_an_enaga_before_screen_changed(self):
        result = self.drive({"OLD_UNIT": "1"})
        self.assertEqual(result["repeat"], {"whole": 128, "rows": 128, "same": True, "old": True})
        self.assertGreater(result["changed"], 1000)

    def test_the_page_client_goes_by_the_protocol_in_hello(self):
        """Session 27's test build said protocol 9 and took SCREEN_CHANGED's number for something else, answering it
        with no rows: a client that asked for changed rows waited for ever."""
        result = self.drive({"TEST_BUILD": "1"})
        self.assertEqual(result["repeat"], {"whole": 128, "rows": 128, "same": True, "old": True})

    def test_the_page_client_against_the_firmware(self):
        result = self.drive()
        self.assertEqual(result["repeat"], {"whole": 128, "rows": 0, "same": True, "old": False})
        self.assertEqual(result["first"]["length"], 128 * 128)
        self.assertLessEqual(result["first"]["max"], 15)
        self.assertEqual(result["order"], ["screen", "key", "screen"])             # the input before the next screen
        self.assertRegex(result["refused"], "NOT ALLOWED")
        self.assertEqual(self.emu.word("menu_active"), 1)                           # F1 + POWER opened the menu
        self.assertGreater(result["changed"], 100)
        from display import pixels
        shown = [p // 17 for p in pixels(self.emu.cpu.oled_frame()[0])]
        self.assertEqual(result["menu"], shown)                                    # the screen as the unit shows it
        self.assertEqual(result["turned"], 0)                                      # TURN answered (no data)


if __name__ == "__main__":
    unittest.main()
