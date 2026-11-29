"""High speed (docs/design.md "High speed"): the USB SPEED setting. HIGH, the default, lets the core chirp, and a
high-speed port gets the high-speed configuration: MIDI and the drive with 512-byte bulk packets, and UAC2 audio
(tests/test_usb_audio.py); FULL keeps HSENAB off. The device qualifier and the other speed's configuration at both
speeds; MIDI at high speed; MIDI's FIFO single-buffered there and the drive's double; changing the setting on the
SETTINGS page reconnects at the new speed. The drive and the debug port at high speed: test_usb_drive.py and
test_usb_debug.py.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_usb_high_speed
"""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

BOOT = 300_000_000
MS = 372_000
F1, OK, RIGHT, DOWN = 19, 23, 18, 25
MIDI_OUT, MIDI_IN, DRIVE_OUT, DRIVE_IN = 0x01, 0x81, 0x02, 0x82


def interfaces(config):
    """(number, alternate, class, subclass) of each interface descriptor."""
    found, at = [], 0
    while at + 2 <= len(config) and config[at]:
        if config[at + 1] == 4:
            found.append(tuple(config[at + 2:at + 4]) + tuple(config[at + 5:at + 7]))
        at += config[at]
    return found


def endpoints(config):
    """(address, type, max packet) of each endpoint descriptor."""
    found, at = [], 0
    while at + 2 <= len(config) and config[at]:
        if config[at + 1] == 5:
            found.append((config[at + 2], config[at + 3] & 3, struct.unpack_from("<H", config, at + 4)[0]))
        at += config[at]
    return found


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class UsbHighSpeed(unittest.TestCase):
    def start(self, speed="HIGH"):                     # None: no SETTINGS.TXT, the default
        from emulate import Emulation
        files = {}
        if speed:
            self.folder = tempfile.TemporaryDirectory()
            self.addCleanup(self.folder.cleanup)
            files["/ENAGA/SETTINGS.TXT"] = Path(self.folder.name) / "SETTINGS.TXT"
            files["/ENAGA/SETTINGS.TXT"].write_text(f"USB SPEED={speed}\n")
        self.emu = Emulation(HERE / "apps" / "battery", "BATTERY", card_files=files)
        self.addCleanup(self.emu.close)
        self.assertIsNone(self.emu.run(BOOT)["error"])
        self.emu.cpu.gpio_input(3, 0, True)            # POWER up (active low)
        self.emu.cpu.usb_attach()
        return self.emu.cpu.usb_enumerate()

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def press(self, key):
        self.emu.key(key, True)
        self.run_ms(30)
        self.emu.key(key, False)
        self.run_ms(30)

    def menu(self):                                    # F1 + POWER: the menu (app, SETTINGS, USB DRIVE)
        self.emu.key(F1, True)
        self.run_ms(30)
        self.emu.cpu.gpio_input(3, 0, False)
        self.run_ms(60)
        self.emu.cpu.gpio_input(3, 0, True)
        self.emu.key(F1, False)
        self.run_ms(30)

    def descriptor(self, kind, length):
        r = self.emu.cpu.usb_control((0x80, 6, kind << 8, 0), length)
        self.assertEqual(r["status"], "ok")
        return bytes(r["data"])

    def test_high_speed_configuration(self):
        r = self.start()
        self.assertEqual(self.emu.cpu.usb_state()["speed"], "high")
        self.assertEqual(interfaces(r["configuration"]), [(0, 0, 1, 1), (1, 0, 1, 3),      # MIDI
                                                         (2, 0, 1, 1), (3, 0, 1, 2), (3, 1, 1, 2),   # UAC2
                                                         (4, 0, 1, 2), (4, 1, 1, 2), (5, 0, 1, 2), (5, 1, 1, 2),
                                                         (6, 0, 8, 6)])  # the drive
        self.assertEqual(endpoints(r["configuration"]), [(MIDI_OUT, 2, 512), (MIDI_IN, 2, 512), (0x03, 1, 28),
                                                        (0x83, 1, 28), (0x84, 1, 252), (DRIVE_OUT, 2, 512), (DRIVE_IN, 2, 512)])
        fifos = {e["number"]: (e["tx_fifo"]["packets"], e["rx_fifo"]["packets"])
                 for e in self.emu.cpu.usb_state()["endpoints"]}
        self.assertEqual((fifos[1], fifos[2]), ((1, 1), (2, 2)))   # MIDI single, the drive double
        s = self.emu.cpu.usb_state()
        self.assertEqual((s["configuration"], s["stalls"], s["errors"]), (1, 0, 0))

    def test_qualifier_and_other_speed_at_high_speed(self):
        self.start()
        qualifier = self.descriptor(6, 10)
        self.assertEqual(qualifier, bytes([10, 6, 0x00, 0x02, 0, 0, 0, 64, 1, 0]))
        total = struct.unpack_from("<H", self.descriptor(7, 9), 2)[0]
        other = self.descriptor(7, total)
        self.assertEqual(other[1], 7)
        self.assertEqual(len(interfaces(other)), 7)                # full speed: MIDI, audio both ways, the drive
        self.assertEqual([e[2] for e in endpoints(other)], [64, 64, 196, 196, 64, 64])

    def test_high_speed_by_default(self):
        self.start(None)
        self.assertEqual(self.emu.cpu.usb_state()["speed"], "high")

    def test_full_speed_offers_high_speed_as_the_other(self):
        self.start("FULL")
        self.assertEqual(self.emu.cpu.usb_state()["speed"], "full")
        self.assertEqual(self.emu.cpu.read(0x01E00401, 1)[0] & 0x20, 0)   # HSENAB off
        total = struct.unpack_from("<H", self.descriptor(7, 9), 2)[0]
        other = self.descriptor(7, total)
        self.assertEqual(other[1], 7)
        self.assertEqual([e[2] for e in endpoints(other)], [512, 512, 28, 28, 252, 512, 512])
        qualifier = self.descriptor(6, 10)
        self.assertEqual(qualifier[4:7], bytes([0xEF, 2, 1]))      # high speed groups its functions

    def test_midi_in_at_high_speed(self):
        self.start()
        self.assertEqual(self.emu.cpu.usb_out(MIDI_OUT, bytes([0x09, 0x90, 60, 100]))["status"], "ok")
        self.run_ms(20)
        self.assertEqual(self.emu.word("midi_messages_in"), 1)
        self.assertEqual(self.emu.cpu.usb_state()["errors"], 0)

    def test_changing_the_setting_reconnects_at_the_new_speed(self):
        self.start("FULL")
        self.menu()
        self.press(DOWN)                               # SETTINGS
        self.press(OK)
        for _ in range(15):                            # the last line: USB SPEED
            self.press(DOWN)
        self.press(RIGHT)                              # HIGH
        self.run_ms(50)
        self.assertFalse(self.emu.cpu.read(0x01E00401, 1)[0] & 0x40)    # SOFTCONN off: unplugged
        self.run_ms(400)
        self.assertEqual(self.emu.cpu.read(0x01E00401, 1)[0] & 0x60, 0x60)   # connected again, HSENAB on
        r = self.emu.cpu.usb_enumerate()
        self.assertEqual(self.emu.cpu.usb_state()["speed"], "high")
        self.assertEqual(r["configuration"][4], 7)     # seven interfaces: MIDI, UAC2, the drive
        self.press(OK)                                 # the page closes: saved
        self.assertIn(b"USB SPEED=HIGH", self.emu.card_file("/ENAGA/SETTINGS.TXT"))


if __name__ == "__main__":
    unittest.main()
