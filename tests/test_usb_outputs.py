"""Main and Out 1-8 to the computer over USB audio (enaga::usb::send), on the emulator: tests/apps/outs.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_usb_outputs
"""
import struct
import tempfile
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402
from test_usb_audio import BOOT, MS, EP_ALL, EP_IN, EP_OUT, frames, packets  # noqa: E402,F401


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class UsbOutputs(unittest.TestCase):
    """Main and Out 1-8 to the computer (enaga::usb::send, outputs): 18 channels at high speed, Main alone at full
    speed. The app is tests/apps/outs."""
    CHANNELS = 18

    def begin(self, speed):
        from emulate import Emulation
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        settings = Path(folder.name) / "SETTINGS.TXT"
        settings.write_text(f"USB SPEED={speed}\n")
        self.emu = Emulation(HERE / "apps" / "outs", card_files={"/ENAGA/SETTINGS.TXT": settings})
        self.addCleanup(self.emu.close)
        self.assertIsNone(self.emu.run(BOOT)["error"])
        self.emu.cpu.usb_attach()
        return self.emu.cpu.usb_enumerate()

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def string(self, index):
        r = self.emu.cpu.usb_control((0x80, 6, 0x0300 | index, 0x0409), 64)
        self.assertEqual(r["status"], "ok")
        return bytes(r["data"])[2:].decode("utf-16-le")

    def test_eighteen_channels_at_high_speed(self):
        enumeration = self.begin("HIGH")
        eps = [(e["address"], e["max_packet"]) for e in enumeration["endpoints"]]
        self.assertIn((EP_ALL, 252), eps)                                       # 7 frames of 18 channels
        self.assertIn((EP_IN, 28), eps)                                         # and of stereo
        self.assertIn((EP_OUT, 28), eps)                                        # stereo from the computer
        config = enumeration["configuration"]
        self.assertIn(bytes([16, 0x24, 0x01, 7, 0, 1, 1, 0, 0, 0, 18, 0, 0, 0, 0, 4]), config)   # 18, no positions
        self.assertIn(bytes([16, 0x24, 0x01, 5, 0, 1, 1, 0, 0, 0, 2, 3, 0, 0, 0, 0]), config)    # stereo, FL FR
        self.assertEqual([self.string(i) for i in (4, 5, 6, 7, 20, 21)],
                         ["Main L", "Main R", "Out 1 L", "Out 1 R", "Out 8 L", "Out 8 R"])
        self.assertEqual([self.string(i) for i in (22, 23)], ["Main", "Multitrack"])   # the two devices' names
        self.assertIn(bytes([17, 0x24, 0x02, 6, 0x02, 0x06, 0, 1, 18, 0, 0, 0, 0, 4, 0, 0, 23]), config)   # digital
        self.assertIn(bytes([12, 0x24, 0x03, 5, 0x01, 0x01, 0, 4, 1, 0, 0, 22]), config)
        self.run_ms(50)
        self.assertEqual(self.emu.report()["log"][-1], "O0")                    # nobody records yet
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_ALL, 8 * 2000, wait=False)
        self.run_ms(500)
        self.assertEqual(self.emu.report()["log"][-1], "O8")
        self.emu.cpu.usb_iso_collect(EP_ALL)
        isr = (self.emu.word("usb_isr_count"), self.emu.word("usb_isr_us"))
        self.run_ms(500)
        rows = self.emu.cpu.usb_iso_collect(EP_ALL)
        isr = ((self.emu.word("usb_isr_count") - isr[0]), self.emu.word("usb_isr_us") - isr[1])
        self.assertEqual({r["status"] for r in rows}, {"data"})
        self.assertTrue(all(len(r["data"]) % 36 == 0 for r in rows))
        data = b"".join(bytes(r["data"]) for r in rows)
        f = [struct.unpack_from("<18h", data, i) for i in range(0, len(data), 36)]
        self.assertEqual(len(f), 24000)                                         # 0.5 s of frames: none lost
        self.assertEqual({x[0] for x in f}, {int(0.6 * 32768)})                  # Main L
        steps = {(b[1] - a[1]) % 30000 for a, b in zip(f, f[1:])}
        self.assertEqual(steps, {1})                                            # Main R: the counter, in order
        for k in range(1, 9):
            left, right = {x[2 * k] for x in f}, {x[2 * k + 1] for x in f}
            level = 0 if k == 5 else int(0.4 * 32768) if k == 8 else int(struct.unpack("<f", struct.pack("<f", 0.05 * k))[0] * 32768)
            if k == 6:
                self.assertEqual((left, right), ({32767}, {-32768}))            # +-1.5: clipped
                continue
            self.assertTrue(left <= {level - 1, level, level + 1} and len(left) == 1, (k, left))
            if k == 1:
                self.assertEqual([x[3] for x in f], [x[1] for x in f])          # Out 1 R: the counter, aligned
            else:
                self.assertTrue(right <= {-level - 1, -level, -level + 1} and len(right) == 1, (k, right))
        self.assertEqual((self.emu.word("usb_audio_in_late"), self.emu.word("usb_audio_in_underruns")), (0, 0))
        print(f"\nemulator: 18 channels, USB_ISR {isr[0]} in 0.5 s, {isr[1] / max(1, isr[0]):.1f} us each, "
              f"audio load peak {self.emu.word('audio_cycles_peak') * 1000 // 496000} per mille, "
              f"write {self.emu.word('usb_audio_write_peak')} cycles a block, load {self.emu.word('usb_audio_load_peak')} "
              f"cycles a packet (peaks)")
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 0)["status"], "ok")
        self.run_ms(50)
        self.assertEqual(self.emu.report()["log"][-1], "O0")

    def test_stereo_at_high_speed(self):
        """Interface 4, what Windows' shared mode records: Main alone, and outputs() 0."""
        self.begin("HIGH")
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_IN, 8 * 1000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.run_ms(200)
        rows = self.emu.cpu.usb_iso_collect(EP_IN)
        self.assertEqual({len(r["data"]) for r in rows}, {24})                  # 6 frames of Main
        self.assertEqual({fr[0] for fr in frames(rows)}, {int(0.6 * 32768)})
        self.assertEqual({(b[1] - a[1]) % 30000 for a, b in zip(frames(rows), frames(rows)[1:])}, {1})
        log = self.emu.report()["log"]
        self.assertIn("O0", log)
        self.assertNotIn("O8", log)

    def test_stereo_and_eighteen_at_once(self):
        """Both recording devices at once, started and stopped in either order: each stream whole, Main the same
        counter in both, and the other unaffected."""
        self.begin("HIGH")
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_IN, 8 * 3000, wait=False)
        self.run_ms(200)
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 1)["status"], "ok")   # 18 under a running stereo
        self.emu.cpu.usb_iso_stream_in(EP_ALL, 8 * 3000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.emu.cpu.usb_iso_collect(EP_ALL)
        isr, loaded = self.emu.word("usb_isr_count"), self.emu.word("usb_audio_in_packets")
        self.run_ms(500)
        stereo, multi = self.emu.cpu.usb_iso_collect(EP_IN), self.emu.cpu.usb_iso_collect(EP_ALL)
        self.assertEqual(({r["status"] for r in stereo}, {r["status"] for r in multi}), ({"data"}, {"data"}))
        a, b = frames(stereo), frames(multi, 36)
        self.assertEqual((len(a), len(b)), (24000, 24000))                      # 0.5 s each: none lost
        for f in (a, b):
            self.assertEqual({x[0] for x in f}, {int(0.6 * 32768)})
            self.assertEqual({(y[1] - x[1]) % 30000 for x, y in zip(f, f[1:])}, {1})
        self.assertEqual(self.emu.report()["log"][-1], "O8")
        print(f"\nemulator: stereo and 18 channels at once, USB_ISR {self.emu.word('usb_isr_count') - isr} in 0.5 s, "
              f"{self.emu.word('usb_audio_in_packets') - loaded} packets")
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 0)["status"], "ok")   # stereo stops first
        self.run_ms(100)
        self.emu.cpu.usb_iso_collect(EP_ALL)
        self.run_ms(200)
        rows = self.emu.cpu.usb_iso_collect(EP_ALL)
        self.assertEqual(({r["status"] for r in rows}, len(frames(rows, 36))), ({"data"}, 9600))
        self.assertEqual(self.emu.report()["log"][-2:], ["USB AUDIO IN OFF", "USB AUDIO IN L0 U0"])
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 1)["status"], "ok")   # and comes back beside it
        self.emu.cpu.usb_iso_stream_in(EP_IN, 8 * 1000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.run_ms(100)
        rows = self.emu.cpu.usb_iso_collect(EP_IN)
        self.assertEqual({len(r["data"]) for r in rows}, {24})
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 0)["status"], "ok")
        self.run_ms(50)
        self.assertEqual(self.emu.report()["log"][-3:], ["USB AUDIO IN18 OFF", "USB AUDIO IN18 L0 U0", "O0"])
        self.assertEqual((self.emu.word("usb_audio_in_late"), self.emu.word("usb_audio_in_underruns")), (0, 0))

    def test_main_alone_at_full_speed(self):
        self.begin("FULL")
        self.assertEqual(self.emu.cpu.usb_set_interface(3, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_IN, 2000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.run_ms(200)
        rows = self.emu.cpu.usb_iso_collect(EP_IN)
        self.assertEqual({len(r["data"]) for r in rows}, {192})                 # 48 frames of Main
        self.assertEqual({fr[0] for fr in frames(rows)}, {int(0.6 * 32768)})
        log = self.emu.report()["log"]
        self.assertIn("O0", log)
        self.assertNotIn("O8", log)                                             # Outs not taken at full speed


if __name__ == "__main__":
    unittest.main()
