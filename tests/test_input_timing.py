"""Input timing on the emulator: pad presses and DIN MIDI notes carry the time they arrived (enaga::event_ms()),
not the time a busy main loop got to them. tests/apps/padtime spins 20 ms in each update(), so events wait up to 20
ms; a press's time must still be within a channel's report (3.8 ms) and an audio block of the hit, a note's within
a block of its last byte.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_input_timing
"""
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

BOOT = 300_000_000
MS = 372_000


def enaga_ms(emu):
    """Enaga's ms() as last computed: the audio interrupt brings it up to date each block (uart1_mark)."""
    return emu.word("ms_count")


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
@unittest.skipUnless(paths.emulator_present(), "ENAGA_EMULATOR not set to the SmplTrek emulator directory")
class InputTiming(unittest.TestCase):
    def reports(self, emu, tag):
        return [tuple(map(int, line.split()[1:])) for line in emu.log() if line.startswith(tag + " ")]

    def test_a_press_keeps_the_time_of_the_hit(self):
        from emulate import Emulation
        with Emulation(HERE / "apps" / "padtime") as emu:
            emu.cpu.panel_stream(True)
            self.assertIsNone(emu.run(BOOT)["error"])
            self.assertIn("padtime ready", emu.log())
            hits = []
            for i in range(8):
                self.assertIsNone(emu.run((40 + 7 * i) * MS // 10)["error"])    # each hit at another phase
                hits.append(enaga_ms(emu))
                emu.cpu.panel_level(i, 3000)
                self.assertIsNone(emu.run(60 * MS)["error"])
                emu.cpu.panel_level(i, 0)
            self.assertIsNone(emu.run(60 * MS)["error"])
            got = self.reports(emu, "PT")
            self.assertEqual(len(got), len(hits), emu.log())
            late = []
            for hit, (when, heard) in zip(hits, got):
                self.assertGreaterEqual(when - hit, -1, (hits, got))   # ms_count can trail ms() by under 1.33 ms
                self.assertLessEqual(when - hit, 7, (hits, got))       # a report (3.8 ms) and a block (1.33)
                late.append(heard - when)
            self.assertGreater(max(late), 8, (hits, got))               # the app heard of some well after

    def test_presses_keep_their_times_after_a_long_stall(self):
        """A main loop away longer than the panel's DMA ring lasts (8 KiB, about 680 ms of readings) loses bytes; the
        presses after it must still carry their own times, not ones a ring earlier (unit session 29)."""
        from emulate import Emulation
        with Emulation(HERE / "apps" / "padtime") as emu:
            emu.cpu.panel_stream(True)
            self.assertIsNone(emu.run(BOOT + 700 * MS)["error"])               # the app running, its updates too
            emu.key(19, True)                                               # F1: the next update() spins 1 s
            self.assertIsNone(emu.run(60 * MS)["error"])                       # past a 20 ms update: keys are read between
            emu.key(19, False)
            self.assertIsNone(emu.run(1200 * MS)["error"])
            self.assertGreater(emu.word("uart1_ring_lost"), 0, "the stall should lap the DMA ring")
            hits = []
            for i in range(4):
                self.assertIsNone(emu.run((40 + 7 * i) * MS // 10)["error"])
                hits.append(enaga_ms(emu))
                emu.cpu.panel_level(i, 3000)
                self.assertIsNone(emu.run(60 * MS)["error"])
                emu.cpu.panel_level(i, 0)
            self.assertIsNone(emu.run(60 * MS)["error"])
            got = self.reports(emu, "PT")[-4:]
            self.assertEqual(len(got), 4, emu.log())
            for hit, (when, heard) in zip(hits, got):
                self.assertGreaterEqual(when - hit, -1, (hits, got))
                self.assertLessEqual(when - hit, 7, (hits, got))

    def test_a_din_note_keeps_the_time_it_came(self):
        from emulate import Emulation
        with Emulation(HERE / "apps" / "padtime") as emu:
            self.assertIsNone(emu.run(BOOT)["error"])
            sent = []
            for i in range(8):
                self.assertIsNone(emu.run((40 + 7 * i) * MS // 10)["error"])
                sent.append(enaga_ms(emu))
                emu.cpu.uart_receive(0, bytes([0x90, 60 + i, 100]))          # three bytes: about 1 ms at 31,250 baud
                self.assertIsNone(emu.run(30 * MS)["error"])
                emu.cpu.uart_receive(0, bytes([0x80, 60 + i, 0]))
            self.assertIsNone(emu.run(60 * MS)["error"])
            got = self.reports(emu, "MT")
            self.assertEqual(len(got), len(sent), emu.log())
            late = []
            for at, (when, heard) in zip(sent, got):
                self.assertGreaterEqual(when - at, -1, (sent, got))
                self.assertLessEqual(when - at, 3, (sent, got))
                late.append(heard - when)
            self.assertGreater(max(late), 8, (sent, got))


if __name__ == "__main__":
    unittest.main()
