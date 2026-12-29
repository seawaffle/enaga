"""The debug port (firmware/usb/usb_debug.c, tools/usb_debug.py) on the emulator: a second USB MIDI cable carrying
Enaga's log, its state, the screen and memory words as SysEx, driven through tools/usb_debug.py's Client over the
emulator's USB host, while cable 0 stays the app's MIDI, intact; and keys, knobs and pads pressed from the computer.
Client's own checks run on a stand-in port without the emulator.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_usb_debug
"""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402
import usb_debug  # noqa: E402
from emulate import EmulatorTransport, firmware_build  # noqa: E402

VERSION = ".".join(map(str, firmware_build.VERSION))

BOOT = 300_000_000
MS = 372_000
STEP1 = 32
EP_OUT, EP_IN = 0x01, 0x81


class Emulated(unittest.TestCase):
    APP = "midi"
    SETTINGS = "USB SPEED=FULL\n"             # SETTINGS.TXT on the card (HIGH is the default)

    def setUp(self):
        from emulate import Emulation
        files = {}
        if self.SETTINGS:
            folder = tempfile.TemporaryDirectory()
            self.addCleanup(folder.cleanup)
            files["/ENAGA/SETTINGS.TXT"] = Path(folder.name) / "SETTINGS.TXT"
            files["/ENAGA/SETTINGS.TXT"].write_text(self.SETTINGS)
        files.update(getattr(self, "extra", {}))
        self.emu = Emulation(HERE / "apps" / self.APP, card_files=files)
        self.addCleanup(self.emu.close)
        self.assertIsNone(self.emu.run(BOOT)["error"])
        self.emu.cpu.usb_attach()
        self.config = self.emu.cpu.usb_enumerate()
        self.transport = EmulatorTransport(self.emu)
        self.client = usb_debug.Client(self.transport, clock=self.transport.clock)

    def press(self, step):
        self.emu.key(STEP1 + step - 1, True)
        self.transport.run_ms(20)
        self.emu.key(STEP1 + step - 1, False)
        self.transport.run_ms(10)


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class UsbDebug(Emulated):
    AHEAD = 128 + 2 * 64                         # DEBUG_SHARE and the FIFO's two packets, in bytes

    def test_two_cables_and_hello(self):
        config = bytes(self.config["configuration"]) if isinstance(self.config, dict) else bytes(self.config)
        self.assertIn(bytes([6, 0x25, 0x01, 2, 1, 5]), config)          # MIDI OUT endpoint: 2 embedded jacks (1, 5)
        self.assertEqual(self.client.hello(), f"ENAGA {VERSION} 11")

    def kept_lines(self):
        lines = []
        while more := self.client.log_lines(0.2):
            lines += more
        return lines

    def test_the_log_kept_and_as_it_happens(self):
        self.client.log(True)
        lines = self.kept_lines()
        log = self.emu.report()["log"]
        self.assertEqual([text for _, text in lines][-len(log):], log[-len(lines):])
        self.assertEqual([s for s, _ in lines], list(range(lines[0][0], lines[0][0] + len(lines))))   # in order
        self.emu.cpu.usb_out(EP_OUT, bytes([0x09, 0x90, 0x3C, 0x64]))  # MIDI in on cable 0: the app logs it
        self.transport.run_ms(10)
        new = self.client.log_lines(0.2)
        self.assertEqual([text for _, text in new], ["M90 3C 64"])
        self.assertEqual(new[0][0], lines[-1][0] + 1)
        self.client.log(False)
        self.emu.cpu.usb_out(EP_OUT, bytes([0x09, 0x90, 0x3D, 0x64]))
        self.transport.run_ms(10)
        self.assertEqual(self.client.log_lines(0.1), [])

    def test_cable_0_stays_intact_while_the_log_streams(self):
        self.client.log(True)
        self.kept_lines()
        self.press(1)                                                    # note on, to USB
        self.press(2)                                                    # a 300-byte SysEx and a clock
        for i in range(20):                                              # MIDI in: log lines, while it goes out
            self.emu.cpu.usb_out(EP_OUT, bytes([0x09, 0x90, i, 0x64]))
            self.transport.run_ms(2)
        lines = self.client.log_lines(0.3)
        self.assertEqual([t for _, t in lines if t.startswith("M90")], [f"M90 {i:02X} 64" for i in range(20)])
        midi = self.transport.midi
        packets = [midi[i:i + 4] for i in range(0, len(midi), 4)]
        self.assertEqual(packets[0], bytes([0x09, 0x90, 60, 100]))
        sysex = usb_debug.Unpacker().feed(midi).get(0, [])
        self.assertEqual(sysex, [bytes([0xF0] + [i & 0x7F for i in range(298)] + [0xF7])])
        self.assertIn(bytes([0x0F, 0xF8, 0, 0]), packets)

    def test_midi_waits_behind_little_debug_data(self):
        """During a screen (about 23 KB on the debug cable), a note on cable 0 waits behind at most DEBUG_SHARE bytes
        of it in TinyUSB's buffer and the FIFO's two packets, not the whole buffer."""
        self.client.ask(usb_debug.SCREEN)
        self.transport.run_ms(5)                                         # the screen starts going
        self.press(1)                                                    # a note on, while nobody reads
        data = b""
        for _ in range(4000):
            r = self.emu.cpu.usb_in(EP_IN, self.transport.packet, timeout_ms=1)
            if r["status"] == "ok" and r["data"]:
                data += bytes(r["data"])
            if bytes([0x09, 0x90, 60, 100]) in [data[i:i + 4] for i in range(0, len(data), 4)]:
                break
        packets = [data[i:i + 4] for i in range(0, len(data), 4)]
        ahead = packets.index(bytes([0x09, 0x90, 60, 100]))
        self.assertGreater(ahead, 0)                                     # the screen was going
        self.assertLessEqual(ahead, self.AHEAD // 4)

    def test_status(self):
        status = dict(line.split(" ", 1) for line in self.client.status())
        self.assertEqual(status["VERSION"], VERSION)
        self.assertEqual(status["BUILD"], self.emu.firmware["build_id"])          # the commit, from git
        self.assertRegex(status["BUILD"], r"^([0-9a-f]{7}\+?|unknown)$")
        self.assertEqual(status["APP_STATUS"], "APP RUNNING")
        self.assertEqual(int(status["LOG_COUNT"]), self.emu.word("log_count"))
        self.assertIn("USB_AUDIO_IN", status)
        self.assertRegex(status["BACKSTOP"], r"^ON KICKS \d+$")
        self.assertRegex(status["CARD_PAUSES"], r"^\d+$")
        self.assertRegex(status["CARD_SPACE"], r"^0 FREE_KIB [1-9]\d* TOTAL_KIB [1-9]\d* COUNT_MS \d+ COUNTS [1-9]\d*$")
        self.assertRegex(status["CARD_MAP"], r"^\d+ US \d+ MAX_US \d+$")
        self.assertRegex(status["CARD_TIME"], r"^RUN_US \d+ WAIT_US \d+ PAUSED_US \d+ AWAY_US \d+$")

    def test_screen(self):
        from display import pixels
        frame = self.client.screen()
        shown = pixels(self.emu.cpu.oled_frame()[0])
        self.assertEqual([g for row in frame for g in row], [p // 17 for p in shown])
        self.assertTrue(usb_debug.png(frame).startswith(b"\x89PNG"))

    def test_only_changed_rows_cross_the_cable(self):
        from display import pixels
        shown = lambda: [p // 17 for p in pixels(self.emu.cpu.oled_frame()[0])]  # noqa: E731
        sent = []
        decode = usb_debug.decode
        self.addCleanup(setattr, usb_debug, "decode", decode)
        usb_debug.decode = lambda sysex: sent.append(decode(sysex)) or sent[-1]

        def rows():
            sent.clear()
            frame = self.client.screen()
            self.assertEqual([g for row in frame for g in row], shown())
            return sum(c == usb_debug.SCREEN_CHANGED and len(d) == 129 for c, d in sent)
        self.assertEqual(rows(), 128)                                    # the first is whole
        self.transport.run_ms(60)                                        # (the app draws the same again)
        self.assertEqual(rows(), 0)
        self.client.key("F1", True)                                      # the menu, over the app's screen
        for down in (True, False):
            self.client.key("POWER", down)
        self.client.key("F1", False)
        self.client.release()
        self.transport.run_ms(100)
        self.assertGreater(rows(), 5)
        self.client.turn("VALUE", 1)                                     # the menu's line moves, if it has two
        self.client.release()
        self.transport.run_ms(100)
        self.assertLess(rows(), 128)
        self.client.shown_number = 100                                   # not the last one sent: all of it
        self.assertEqual(rows(), 128)
        self.client.ask(usb_debug.SCREEN)                                # another program's whole screen between
        self.client.answer(usb_debug.SCREEN, lambda got: len(got) >= 128)
        self.assertEqual(rows(), 128)

    def test_peek(self):
        address = usb_debug.elf_symbol(paths.BUILD / "firmware" / "enaga.elf", "log_count")
        self.assertEqual(self.client.peek(address), [self.emu.word("log_count")])
        words = self.client.peek(address, 3)
        self.assertEqual(len(words), 3)
        expected = [0x55550000 + i for i in range(32)]                   # the most one PEEK may ask for
        self.emu.cpu.write(0xC7000000, struct.pack("<32I", *expected))
        self.assertEqual(self.client.peek(0xC7000000, 32), expected)
        with self.assertRaisesRegex(RuntimeError, "NOT ALLOWED"):
            self.client.peek(0x01E00400)                                 # the USB core: reads clear its interrupts
        with self.assertRaisesRegex(RuntimeError, "UNKNOWN"):
            self.client.ask(0x33)
            self.client.answer(0x33, lambda got: got)

    def test_a_computer_that_stops_reading_does_not_hold_midi(self):
        self.client.log(True)
        for i in range(40):                                              # lines pile up; nobody reads
            self.emu.cpu.usb_out(EP_OUT, bytes([0x09, 0x90, i, 0x64]))
            self.transport.run_ms(5)
        self.transport.run_ms(2500)                                      # past the debug port's patience
        self.transport.receive(0.05)                                     # the computer reads again
        self.transport.midi = b""
        self.press(1)
        self.transport.receive(0.05)
        self.assertIn(bytes([0x09, 0x90, 60, 100]), self.transport.midi)
        self.client.log_lines(0.1)                                       # whatever was under way
        self.emu.cpu.usb_out(EP_OUT, bytes([0x09, 0x90, 0x7F, 0x64]))    # the app logs a new line ...
        self.transport.run_ms(10)
        self.assertEqual(self.client.log_lines(0.1), [])                 # ... which does not come: the log stopped
        self.assertIn("M90 7F 64", self.emu.report()["log"])
        self.assertEqual(self.client.hello(), f"ENAGA {VERSION} 11")           # and the port still answers

    def test_a_remote_key_is_a_key(self):
        """STEP 1 pressed from the computer sends the app's note, as the unit's own key does."""
        self.client.press("STEP1")
        self.transport.receive(0.05)
        self.assertIn(bytes([0x09, 0x90, 60, 100]), [self.transport.midi[i:i + 4]
                                                     for i in range(0, len(self.transport.midi), 4)])


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class RemoteInput(Emulated):
    """Keys, knobs and pads from the debug port, seen by tests/apps/keys, which logs every event."""
    APP = "keys"

    def log(self):
        return self.emu.report()["log"]

    def marked(self):
        """The mark on the display (not on the canvas, which SCREEN shows)."""
        from display import pixels
        self.transport.run_ms(5)                                         # the frame's DMA
        shown = pixels(self.emu.cpu.oled_frame()[0])
        return all(shown[128 * y + x] == 255 for y in range(3) for x in range(125, 128))

    def test_keys_and_the_mark(self):
        self.client.key("STEP1", True)
        self.assertEqual(self.log()[-1], "K32 1")
        self.assertTrue(self.marked())                                   # the answer came after a frame
        frame = self.client.screen()
        self.assertFalse(all(frame[y][x] == 15 for y in range(3) for x in range(125, 128)))   # the app's frame
        self.client.key(32, False)
        self.assertEqual(self.log()[-1], "K32 0")
        self.client.press("F2", "F3")
        self.assertEqual(self.log()[-4:], ["K26 1", "K20 1", "K20 0", "K26 0"])
        self.client.release()
        self.assertFalse(self.marked())
        with self.assertRaisesRegex(KeyError, "not a key"):
            self.client.key("STEP17", True)

    def test_knobs(self):
        self.client.turn("VALUE", -3)
        self.client.turn("A", 200)
        self.assertEqual(self.log()[-2:], ["E4 -3", "E0 200"])

    def test_pads_and_pressure(self):
        self.client.pad(5, 90)
        self.client.pressure(5, 40)
        self.client.pad(5, 0)
        self.assertEqual(self.log()[-3:], ["P5 90", "A5 40", "P5 0"])
        with self.assertRaisesRegex(RuntimeError, "NOT ALLOWED"):
            self.client.pressure(5, 40)                                  # not held
        self.client.pad(14, 127)
        self.client.release()
        self.assertEqual(self.log()[-2:], ["P14 127", "P14 0"])

    def test_power_only_opens_the_menu(self):
        with self.assertRaisesRegex(RuntimeError, "NOT ALLOWED"):
            self.client.key("POWER", True)                               # alone it would switch the unit off
        self.client.key("F1", True)
        self.client.key("POWER", True)
        self.assertEqual(self.emu.word("menu_active"), 1)
        self.assertEqual(self.log()[-2:], ["K19 1", "K19 0"])            # the app let go of F1 as the menu opened
        self.transport.run_ms(1500)                                      # POWER held: still on
        self.assertEqual(self.emu.word("menu_active"), 1)
        self.client.release()
        self.client.press("F1", "POWER")
        self.assertEqual(self.emu.word("menu_active"), 0)

    def test_the_unit_takes_over(self):
        self.client.key("STEP1", True)
        self.client.pad(3, 64)
        self.emu.key(STEP1 + 1, True)                                    # STEP 2 on the unit
        self.transport.run_ms(30)
        self.assertEqual(self.log()[-3:], ["P3 0", "K32 0", "K33 1"])
        self.assertEqual(self.emu.word("remote_active"), 0)
        self.emu.key(STEP1 + 1, False)
        self.transport.run_ms(30)

    def test_what_the_unit_holds(self):
        """INPUT reports the unit's own keys, pads and knobs, and not what the computer holds."""
        self.assertEqual(self.client.input(), {"keys": [], "pads": [], "knobs": dict.fromkeys(usb_debug.ENCODERS, 0)})
        self.emu.key(STEP1 + 1, True)                                    # STEP 2 and F2 on the unit
        self.emu.key(26, True)
        for value in (6000, 6000):                                       # pad 4: two readings over the press level
            self.emu.cpu.uart_receive(1, bytes([0xB0 | 4, value & 0x7F, value >> 7]))
            self.transport.run_ms(4)
        self.emu.turn(0, 3)                                              # A three detents up, VALUE one down
        self.emu.turn(4, -1)
        self.transport.run_ms(30)
        held = self.client.input()
        self.assertEqual(held["keys"], ["F2", "STEP2"])
        self.assertEqual(held["pads"], [4])
        self.assertEqual(held["knobs"], {"A": 3, "B": 0, "C": 0, "D": 0, "VALUE": 0x3FFF})   # -1 in 14 bits
        self.emu.key(STEP1 + 1, False)
        self.emu.key(26, False)
        for value in (0, 0):
            self.emu.cpu.uart_receive(1, bytes([0xB0 | 4, 0, 0]))
            self.transport.run_ms(4)
        self.transport.run_ms(30)
        self.client.key("STEP5", True)                                   # held from here: not the unit's own
        held = self.client.input()
        self.assertEqual((held["keys"], held["pads"]), ([], []))
        self.client.release()

    def test_a_hold_lasts_while_the_computer_asks(self):
        """A program killed while holding a key never lets go, and Windows keeps reading the port (unit session,
        2026-11-25): the unit lets go after 5 s without a request. Client.wait keeps a hold going."""
        self.client.key("STEP1", True)
        self.client.wait(7)                                              # HELLO each second
        self.assertEqual(self.log()[-1], "K32 1")
        self.assertEqual(self.emu.word("remote_active"), 1)
        self.client.messages(0)                                          # the HELLO answers are not left waiting
        self.transport.run_ms(3500)                                      # the last HELLO up to 1.25 s before: < 5 s
        self.assertEqual(self.log()[-1], "K32 1")
        self.transport.run_ms(2000)                                      # 5 s without a request: let go
        self.assertEqual(self.log()[-1], "K32 0")
        self.assertEqual(self.emu.word("remote_active"), 0)

    def test_a_computer_gone_quiet_lets_go(self):
        self.client.key("STEP1", True)
        self.client.log(True)
        for i in range(10):                                              # log lines pile up; nobody reads
            self.client.ask(usb_debug.STATUS)
            self.transport.run_ms(5)
        self.transport.run_ms(2500)
        self.assertIn("K32 0", self.log())
        self.assertEqual(self.emu.word("remote_active"), 0)


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class UsbDebugHighSpeed(UsbDebug):
    """The same at high speed (USB SPEED HIGH): MIDI's bulk packets are up to 512 bytes, so STATUS, the screen and
    the log come in large packets."""
    SETTINGS = "USB SPEED=HIGH\n"
    AHEAD = 1024 + 2 * 512

    def test_status(self):
        super().test_status()
        self.assertEqual(self.emu.cpu.usb_state()["speed"], "high")
        status = dict(line.split(" ", 1) for line in self.client.status())
        self.assertEqual(status["USB_SPEED"], "HIGH")


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class SendApps(Emulated):
    """Apps sent from the computer (APP_BEGIN, APP_DATA, APP_END; usb_debug.py run / install), with the midi test
    app running first."""

    def package(self, app="tone", name="TONE"):
        source = ENAGA / "examples" / app if (ENAGA / "examples" / app).exists() else HERE / "apps" / app
        return build_app.build(source, paths.BUILD / "apps" / f"sent-{app}", name)["package"]

    def test_run_from_ram(self):
        package = self.package()
        self.assertEqual(self.client.send_app(package), "APP RUNNING")
        self.assertEqual(self.emu.report()["log"][-2:], ["tone ready", "TONE"])
        self.assertEqual(self.emu.text("app_folder", 32), "")                # no folder, so no boot record:
        self.assertNotIn(b"TONE", self.emu.card_file("/ENAGA/LAST.TXT") or b"")   # not again at power-on
        status = dict(line.split(" ", 1) for line in self.client.status() if " " in line)
        self.assertEqual((status["APP"], status["APP_STATUS"]), ("TONE", "APP RUNNING"))

    def test_install_and_run(self):
        package = self.package()
        self.assertEqual(self.client.send_app(package, folder="TONE2"), "APP RUNNING")
        self.assertEqual(self.emu.card_file("/ENAGA/APPS/TONE2/APP.ENA"), package)
        self.assertIsNone(self.emu.card_file("/ENAGA/APPS/TONE2/APP.NEW"))
        self.assertIsNone(self.emu.card_file("/ENAGA/APPS/TONE2/APP.OLD"))
        self.assertEqual(self.emu.text("app_folder", 32), "TONE2")           # started from the card, as the menu does
        self.transport.run_ms(2100)
        self.assertEqual(self.emu.card_file("/ENAGA/LAST.TXT"), b"TONE2\nRUNNING\n")

    def test_a_card_app_replaced_before_it_settled_is_not_blamed(self):
        """Installed and run, then replaced from RAM within its first 2 s (as unit_test.py's send_apps and the next
        script do): it stopped, it didn't fail, so the record says RUNNING, not STARTING (unit session 19)."""
        self.assertEqual(self.client.send_app(self.package(), folder="TONE2"), "APP RUNNING")
        self.assertEqual(self.emu.card_file("/ENAGA/LAST.TXT"), b"TONE2\nSTARTING\n")
        self.assertEqual(self.client.send_app(self.package()), "APP RUNNING")
        self.transport.run_ms(2100)
        self.assertEqual(self.emu.card_file("/ENAGA/LAST.TXT"), b"TONE2\nRUNNING\n")

    def test_drive_on_and_off(self):
        """USB DRIVE opened over a running app, again once open, ended, and opened from the menu and a page of it."""
        self.client.drive(True)
        self.assertEqual(self.emu.word("menu_drive"), 1)
        self.client.drive(True)                                              # open already: left alone
        self.assertEqual((self.emu.word("menu_drive"), self.emu.log().count("USB DRIVE ON")), (1, 1))
        self.client.drive(False)
        self.assertEqual((self.emu.word("menu_drive"), self.emu.text("menu_message", 40)), (0, "USB DRIVE ENDED"))
        self.client.drive(False)
        self.client.turn(4, 60)
        self.client.press("OK")                                              # the STATUS page, no app running
        self.client.drive(True)
        self.assertEqual(self.emu.word("menu_drive"), 1)
        self.client.drive(False)
        self.assertEqual(self.client.send_app(self.package()), "APP RUNNING")
        self.client.press("F1", "POWER")                                     # the menu open over an app
        self.client.drive(True)
        self.assertEqual(self.emu.word("menu_drive"), 1)

    def test_install_in_a_31_character_folder(self):
        """Folders up to 31 characters (kernel.h APPS_FOLDER): installed, started, remembered, and its data folder
        named after it (the battery app saves STOP.TXT there when it stops)."""
        folder = "A_LONG_FOLDER_NAME_OF_31_CHARS1"
        self.assertEqual(len(folder), 31)
        package = self.package("battery", "BATTERY")
        self.assertEqual(self.client.send_app(package, folder=folder), "APP RUNNING")
        self.assertEqual(self.emu.card_file(f"/ENAGA/APPS/{folder}/APP.ENA"), package)
        self.assertEqual(self.emu.text("app_folder", 32), folder)
        self.transport.run_ms(2100)
        self.assertEqual(self.emu.card_file("/ENAGA/LAST.TXT"), f"{folder}\nRUNNING\n".encode())
        self.assertEqual(self.client.send_app(self.package()), "APP RUNNING")      # stops it: it saves STOP.TXT
        self.transport.run_ms(500)
        self.assertEqual(self.emu.card_file(f"/ENAGA/DATA/{folder}/STOP.TXT"), b"STOPPED")

    def test_data_folder_from_ram(self):
        """An app run from memory saves in /ENAGA/DATA/TRY/<its name>: never in an installed app's folder, nor a
        folder every such app shares (the review of 2026-12-17: /ENAGA/DATA/APP was every one's)."""
        self.assertEqual(self.client.send_app(self.package("battery", "BATTERY")), "APP RUNNING")
        self.assertEqual(self.client.send_app(self.package()), "APP RUNNING")      # stops it: it saves STOP.TXT
        self.transport.run_ms(500)
        self.assertEqual(self.emu.card_file("/ENAGA/DATA/TRY/BATTERY/STOP.TXT"), b"STOPPED")
        self.assertIsNone(self.emu.card_file("/ENAGA/DATA/BATTERY/STOP.TXT"))
        self.assertIsNone(self.emu.card_file("/ENAGA/DATA/APP/STOP.TXT"))

    def test_the_apps_installed(self):
        """APPS (protocol 9): each installed folder with its package's name and payload CRC, which the Apps page
        compares with its own build's to say an app has a newer one."""
        package = self.package()
        self.client.send_app(package, folder="TONE3", run=False)
        apps = {a["folder"]: a for a in self.client.apps()}
        self.assertEqual(apps["TONE3"], {"folder": "TONE3", "name": "TONE",
                                         "crc": f"{int.from_bytes(package[28:32], 'little'):08x}"})
        self.assertTrue(all(a["crc"] and len(a["crc"]) == 8 for a in apps.values()), apps)
        self.assertGreaterEqual(int(self.client.hello().split()[-1]), 9)

    def test_install_only(self):
        package = self.package()
        self.assertIsNone(self.client.send_app(package, folder="TONE3", run=False))
        self.assertEqual(self.emu.card_file("/ENAGA/APPS/TONE3/APP.ENA"), package)
        self.assertEqual(self.emu.text("app_status", 32), "APP INSTALLED")
        self.assertEqual(self.emu.word("app_current"), 0)                    # the midi app stopped, nothing started

    def test_refusals(self):
        package = bytearray(self.package())
        package[100] ^= 0xFF                                                  # a payload byte: the CRC catches it
        with self.assertRaisesRegex(RuntimeError, "APP CRC ERROR"):
            self.client.send_app(package)
        with self.assertRaisesRegex(RuntimeError, "BAD FOLDER"):
            self.client.send_app(self.package(), folder="no/good")
        with self.assertRaisesRegex(RuntimeError, "NOT AN APP"):
            self.client.send_app(b"x" * 200)
        self.client.ask(usb_debug.APP_BEGIN, usb_debug.number(len(package), 5) + usb_debug.pack8(bytes(package[:64])))
        self.client.answer(usb_debug.APP_BEGIN, lambda got: got)
        with self.assertRaisesRegex(RuntimeError, "OUT OF ORDER"):           # it must start right after the header
            self.client.ask(usb_debug.APP_DATA, usb_debug.number(65, 5) + usb_debug.pack8(b"\0"))
            self.client.answer(usb_debug.APP_DATA, lambda got: got)
        self.assertEqual(self.client.send_app(self.package()), "APP RUNNING")   # and after all that, one that works

    def test_an_installed_app_that_refuses_to_start(self):
        """Installed and run, it starts from the card, so its refusal names its folder, as the menu says it: send_app
        must see that as a refusal, not wait for it to run."""
        with self.assertRaisesRegex(RuntimeError, "NOPE FAILED TO START"):
            self.client.send_app(self.package("refuse", "REFUSE"), folder="NOPE")


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class CutShortInstall(Emulated):
    """An install cut short by a power cut between its renames leaves APP.OLD and no APP.ENA: the old package goes
    back as soon as the apps are looked at (the menu, APPS) or the app is started (the review of 2026-12-17: the
    old APP.ENA was removed first, so a cut there lost the app)."""
    def setUp(self):
        self.package = build_app.build(ENAGA / "examples" / "tone", paths.BUILD / "apps" / "sent-tone", "TONE")["package"]
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        (Path(folder.name) / "APP.OLD").write_bytes(self.package)
        (Path(folder.name) / "APP.NEW").write_bytes(self.package[:100])     # the new one, half written
        self.extra = {"/ENAGA/APPS/TONE/APP.OLD": Path(folder.name) / "APP.OLD",
                      "/ENAGA/APPS/TONE/APP.NEW": Path(folder.name) / "APP.NEW"}
        super().setUp()

    def test_the_old_package_comes_back(self):
        apps = {a["folder"]: a for a in self.client.apps()}
        self.assertEqual(apps["TONE"]["name"], "TONE")
        self.assertEqual(self.emu.card_file("/ENAGA/APPS/TONE/APP.ENA"), self.package)
        self.assertIsNone(self.emu.card_file("/ENAGA/APPS/TONE/APP.OLD"))


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class DataFiles(Emulated):
    """Data files from the computer (FILE_INFO, FILE_BEGIN, FILE_DATA, FILE_END; firmware/kernel/card_files.c): only
    under /ENAGA/DATA/<folder>/, whole or not at all."""

    def test_a_file_goes_to_the_data_folder(self):
        data = bytes(range(256)) * 9 + b"tail"          # several chunks and a short one
        self.assertEqual(self.client.file_info("/ENAGA/DATA/DRUMS/KITS/Kick 1.wav"), (False, 0))
        self.client.send_file(data, "/ENAGA/DATA/DRUMS/KITS/Kick 1.wav")
        self.assertEqual(self.client.file_info("/ENAGA/DATA/DRUMS/KITS/Kick 1.wav"), (True, len(data)))
        self.assertEqual(self.emu.card_file("/ENAGA/DATA/DRUMS/KITS/Kick 1.wav"), data)
        self.assertIsNone(self.emu.card_file("/ENAGA/RECEIVE.NEW"))
        self.client.send_file(b"new", "/ENAGA/DATA/DRUMS/KITS/Kick 1.wav")    # sent again: replaced
        self.assertEqual(self.emu.card_file("/ENAGA/DATA/DRUMS/KITS/Kick 1.wav"), b"new")
        self.client.send_file(b"", "/ENAGA/DATA/DRUMS/EMPTY.TXT")
        self.assertEqual(self.emu.card_file("/ENAGA/DATA/DRUMS/EMPTY.TXT"), b"")
        self.assertIsNone(self.emu.card_file("/ENAGA/RECEIVE.OLD"))

    def test_a_file_named_like_the_temporary_one_is_kept(self):
        """KIT.BIN.NEW is a file like any other: sending KIT.BIN leaves it (the review of 2026-12-17: it was taken
        for the temporary file and lost)."""
        self.client.send_file(b"mine", "/ENAGA/DATA/DRUMS/KIT.BIN.NEW")
        self.client.send_file(b"kit", "/ENAGA/DATA/DRUMS/KIT.BIN")
        self.assertEqual(self.emu.card_file("/ENAGA/DATA/DRUMS/KIT.BIN.NEW"), b"mine")
        self.assertEqual(self.emu.card_file("/ENAGA/DATA/DRUMS/KIT.BIN"), b"kit")

    def test_only_under_the_data_folder(self):
        for path in ("/ENAGA/APPS/X/APP.ENA", "/ENAGA/DATA/drums/A", "/ENAGA/DATA/DRUMS/../APPS/A", "/ENAGA/DATA/DRUMS",
                     "/ENAGA/DATA/DRUMS/", "/ENAGA/DATA/DRUMS//A", "/ENAGA/DATA/DRUMS/./A", "/SAMPLES/A.WAV",
                     "/ENAGA/DATA/" + "X" * 32 + "/A"):
            with self.subTest(path=path):
                with self.assertRaisesRegex(RuntimeError, "BAD PATH"):
                    self.client.send_file(b"x", path)
                with self.assertRaisesRegex(RuntimeError, "BAD PATH"):
                    self.client.file_info(path)

    def test_a_wrong_crc_leaves_nothing(self):
        data = b"abcdef" * 100
        self.client.ask(usb_debug.FILE_BEGIN, usb_debug.number(len(data), 5) + usb_debug.number(1234, 5)
                        + b"/ENAGA/DATA/DRUMS/BAD.BIN")
        self.client.answer(usb_debug.FILE_BEGIN, lambda got: got)
        for at in range(0, len(data), 256):
            self.client.ask(usb_debug.FILE_DATA, usb_debug.number(at, 5) + usb_debug.pack8(data[at:at + 256]))
            self.client.answer(usb_debug.FILE_DATA, lambda got: got)
        self.client.ask(usb_debug.FILE_END)
        with self.assertRaisesRegex(RuntimeError, "FILE CRC ERROR"):
            self.client.answer(usb_debug.FILE_END, lambda got: got)
        self.assertIsNone(self.emu.card_file("/ENAGA/DATA/DRUMS/BAD.BIN"))
        self.assertIsNone(self.emu.card_file("/ENAGA/RECEIVE.NEW"))

    def test_the_running_app_stops_first(self):
        self.assertEqual(dict(line.split(" ", 1) for line in self.client.status() if " " in line)["APP_STATUS"],
                         "APP RUNNING")
        self.client.send_file(b"x", "/ENAGA/DATA/MIDI/X.TXT")
        self.assertEqual(self.emu.word("app_current"), 0)
        status = dict(line.split(" ", 1) for line in self.client.status() if " " in line)
        self.assertEqual(status["APP_STATUS"], "RECEIVING FILES")


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class Profile(Emulated):
    """The PC sampler (firmware/kernel/profile.c) through PROFILE: an app whose audio() spins for about a third of
    each block (tests/apps/profile_spin) is found there, nested inside the audio interrupt."""
    APP = "profile_spin"

    def test_the_samples_find_the_app_where_it_spends_its_time(self):
        state = self.client.profile()
        self.assertEqual((state["running"], state["capacity"]), (False, 8192))
        samples = self.client.profile_samples(1.0, 500)
        self.assertGreater(len(samples), 1900)    # 1 s at 500 us, and the requests' USB time, which the clock leaves out
        self.assertFalse(self.client.profile()["running"])
        elf = self.emu.app_elf
        table = {name: share for _, share, name in usb_debug.profile_table(samples, [elf, self.emu.firmware["elf"]])}
        audio = sum(share for name, share in table.items() if "BlockTime::audio" in name)
        self.assertGreater(audio, 0.2, table)                        # about 30 % of the time is the spin
        self.assertLess(audio, 0.45, table)
        self.assertGreater(table.get("(idle)", 0), 0.3, table)      # the rest mostly asleep in the main loop

    def test_the_interval(self):
        start = self.client.profile(1, 500)["samples"]
        cycles = self.emu.cpu.state()["cycles"]
        self.transport.run_ms(1000)
        taken = self.client.profile(0)["samples"]
        elapsed_ms = (self.emu.cpu.state()["cycles"] - cycles) / MS
        self.assertEqual(start, 0)
        self.assertAlmostEqual(taken, elapsed_ms * 2, delta=elapsed_ms * 0.02)

    def test_the_buffer_fills_and_stops(self):
        self.client.profile(1, 50)                                   # 8192 samples in 0.41 s
        self.transport.run_ms(600)
        state = self.client.profile()
        self.assertEqual((state["running"], state["samples"]), (False, 8192))


class FakeTransport:
    """Messages handed out a batch per receive; what was sent is kept, and RELEASE answered."""

    def __init__(self, batches):
        self.batches, self.sent = list(batches), []

    def send(self, sysex):
        self.sent.append(bytes(sysex))
        if usb_debug.decode(sysex)[0] == usb_debug.RELEASE:
            self.batches.append([usb_debug.request(usb_debug.RELEASE)])

    def receive(self, timeout):
        return self.batches.pop(0) if self.batches else []


class ClientChecks(unittest.TestCase):
    def test_a_unit_without_screen_changed_sends_whole_screens(self):
        refusal = [usb_debug.request(usb_debug.ERROR, bytes([usb_debug.SCREEN_CHANGED]) + b"UNKNOWN")]
        rows = [usb_debug.request(usb_debug.SCREEN, bytes([y]) + bytes([y % 16]) * 128) for y in range(128)]
        client = usb_debug.Client(FakeTransport([refusal, rows, rows]))
        for _ in range(2):
            self.assertEqual(client.screen(), [[y % 16] * 128 for y in range(128)])
        self.assertTrue(client.whole_screens)

    def test_hello_from_protocol_9_means_whole_screens(self):
        hello = [usb_debug.request(usb_debug.HELLO, b"ENAGA 0.6.0 9")]
        rows = [usb_debug.request(usb_debug.SCREEN, bytes([y]) + bytes([y % 16]) * 128) for y in range(128)]
        transport = FakeTransport([hello, rows])
        client = usb_debug.Client(transport)
        client.hello()
        self.assertEqual(client.screen(), [[y % 16] * 128 for y in range(128)])
        self.assertEqual([usb_debug.decode(s)[0] for s in transport.sent], [usb_debug.HELLO, usb_debug.SCREEN])
        client.heard("ENAGA 0.7.0 10")
        self.assertFalse(client.whole_screens)

    def test_log_lines_keep_reading_past_other_messages(self):
        log = [usb_debug.request(usb_debug.LOG, usb_debug.number(n, 3) + f"LINE {n}".encode()) for n in range(3)]
        status = usb_debug.request(usb_debug.STATUS, b"X")
        client = usb_debug.Client(FakeTransport([[log[0], status], [log[1]], [log[2]]]))
        self.assertEqual(client.log_lines(0), [(0, "LINE 0")])
        self.assertEqual(client.log_lines(0), [(1, "LINE 1")])
        self.assertEqual(client.log_lines(0), [(2, "LINE 2")])
        self.assertEqual(client.waiting, [(usb_debug.STATUS, b"X")])

    def test_out_of_range_arguments_are_refused_before_sending(self):
        transport = FakeTransport([])
        client = usb_debug.Client(transport)
        for call in (lambda: client.turn("VALUE", 8192), lambda: client.turn("A", -8193),
                     lambda: client.peek(0x80000000, 33), lambda: client.peek(0x80000000, 0),
                     lambda: client.peek(1 << 32)):
            with self.assertRaises(ValueError):
                call()
        with self.assertRaises(KeyError):
            client.press("300")
        with self.assertRaises(KeyError):
            client.key(128, True)
        self.assertEqual(transport.sent, [])

    def test_a_short_peek_answer_is_an_error(self):
        answer = usb_debug.request(usb_debug.PEEK, usb_debug.number(0x80000000, 5) + usb_debug.number(7, 5) * 2)
        client = usb_debug.Client(FakeTransport([[answer]]))
        with self.assertRaisesRegex(RuntimeError, "2 of the 3 words"):
            client.peek(0x80000000, 3)

    def test_the_command_line_says_what_is_wrong(self):
        import contextlib
        import io
        client = usb_debug.Client(FakeTransport([]))
        for argv, message in ((["turn", "VALUE", "10000"], "-8192 to 8191"), (["peek", "0x80000000", "200"], "1 to 32"),
                              (["press", "300"], "not a key")):
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                original, usb_debug.open_port = usb_debug.open_port, lambda port: client
                try:
                    self.assertEqual(usb_debug.main(argv), 1)
                finally:
                    usb_debug.open_port = original
            self.assertIn(message, err.getvalue())


if __name__ == "__main__":
    unittest.main()
