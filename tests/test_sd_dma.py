"""The SD driver when EDMA doesn't serve the card (firmware/hal/mmcsd.c), as on the unit on 2026-12-09: there every EDMA
read timed out, 500 ms each, and the driver kept trying (an event a read by the CPU left; the emulator models it since
smpltrek-re 3ba1394). The channel is blocked by giving it to transfer controller 1,
which has no power, so its events wait for ever. The CPU must take over after one failure, with nothing lost.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest discover -s tests -p test_sd_dma.py -v
"""
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402
from emulate import MS, Emulation  # noqa: E402

DMAQNUM2 = 0x01C00248                          # EDMA3 CC0: the queues of channels 16 (card to memory), 17 (to the card) ...
READS, WRITES = 1 << 0, 1 << 4


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
@unittest.skipUnless(paths.emulator_present(), "ENAGA_EMULATOR not set to the SmplTrek emulator directory")
class BlockedDma(unittest.TestCase):
    def run_blocked(self, blocked):
        """The writer app (recordings to the card, then its results file) with channels blocked from the moment the
        EDMA has power, before the card's first transfer by EDMA."""
        with Emulation(HERE / "apps" / "writer", "WRITER") as emu:
            for _ in range(20000):
                self.assertIsNone(emu.run(MS // 50)["error"])
                try:
                    emu.cpu.write(DMAQNUM2, blocked.to_bytes(4, "little"))
                    break
                except ValueError:             # no power yet
                    pass
            self.assertEqual(emu.word("sd_dma_reads"), 0)
            for _ in range(40):
                self.assertIsNone(emu.run(500 * MS)["error"])
                done = emu.card_file("/ENAGA/DATA/WRITER/RESULTS.TXT")
                if done:
                    break
            words = {n: emu.word(n, True) for n in ("sd_dma", "sd_dma_reads", "sd_dma_writes", "sd_high_speed", "sd_clock_khz")}
            fault = [int.from_bytes(emu.cpu.read(emu.names["sd_dma_fault"] + 4 * i, 4), "little") for i in range(9)]
            return words, fault, emu.log(), done, emu.text("app_status", 32)

    def test_reads_that_never_finish_go_to_the_cpu(self):
        words, fault, log, done, status = self.run_blocked(READS)
        self.assertEqual(status, "APP RUNNING")
        self.assertTrue(done)                                          # the app wrote its files
        self.assertEqual((words["sd_dma"], words["sd_dma_reads"], words["sd_dma_writes"]), (0, 0, 0))
        self.assertEqual((words["sd_high_speed"], words["sd_clock_khz"]), (1, 46500))   # the clock isn't blamed
        self.assertIn("SD DMA OFF", log)
        self.assertEqual(fault[0], 4 << 16 | 18)                       # the data never done, CMD18
        self.assertEqual(fault[3] & 1 << 16, 1 << 16)                  # its event waiting
        self.assertEqual(fault[7], 64)                                 # 8 sectors of 8 bursts, none moved

    def test_writes_that_never_start_go_to_the_cpu(self):
        words, fault, _, done, status = self.run_blocked(WRITES)
        self.assertEqual(status, "APP RUNNING")
        self.assertTrue(done)
        self.assertEqual((words["sd_dma"], words["sd_dma_writes"], words["sd_high_speed"]), (0, 0, 1))
        self.assertGreater(words["sd_dma_reads"], 0)
        self.assertIn(fault[0], (2 << 16 | 24, 2 << 16 | 25))          # the command waiting for its data


if __name__ == "__main__":
    unittest.main()
