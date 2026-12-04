"""Input timed in audio blocks (tools/emulate.py: Emulation.key_at_block, turn_at_block, --key KEY@bBLOCK): two builds
of one app, one of whose audio() takes about a third of the block longer (tests/apps/blocktime and blocktime_heavy), get a press in the
same block and render the same samples from the same script. Timed in cycles, a press reaches the app at the
firmware's next 6 ms key sample, which can fall blocks apart in the two builds.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest discover -s tests -p test_block_input.py -v
"""
import json
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402
from emulate import MS, Emulation  # noqa: E402
from test_cache import data_symbol  # noqa: E402

BOOT = 2500 * MS
PRESS = 2300                                   # audio blocks from the audio engine's start: after the boot


def words(emu):
    data = bytes(emu.audio)
    return [int.from_bytes(data[i:i + 4], "little", signed=True) for i in range(0, len(data), 4)]


def first_sound(samples):
    return next(i for i, v in enumerate(samples) if v)


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
@unittest.skipUnless(paths.emulator_present(), "ENAGA_EMULATOR not set to the SmplTrek emulator directory")
class BlockInput(unittest.TestCase):
    def render(self, app, press_block):
        with Emulation(HERE / "apps" / app, keep_audio=True) as emu:
            self.assertIsNone(emu.run(BOOT)["error"])
            self.assertIsNone(emu.key_at_block(press_block, 32, True)["error"])
            self.assertIsNone(emu.key_at_block(press_block + 100, 32, False)["error"])
            self.assertIsNone(emu.run(200 * MS)["error"])
            first = int.from_bytes(emu.cpu.read(data_symbol(emu.app_elf, "g_first_block"), 4), "little")
            spin = int.from_bytes(emu.cpu.read(emu.names["audio_cycles_peak"], 4), "little")
            return dict(inputs=emu.inputs, samples=words(emu), lost=emu.audio_lost, first_block=first, peak=spin)

    def test_two_builds_of_different_speeds_render_the_same_samples(self):
        for block in (PRESS, PRESS + 1, PRESS + 7):
            with self.subTest(block=block):
                light, heavy = self.render("blocktime", block), self.render("blocktime_heavy", block)
                self.assertGreater(heavy["peak"] - light["peak"], 100_000)   # the heavy one: about a third of a block more
                for run in (light, heavy):
                    self.assertEqual([i["delivered_block"] for i in run["inputs"]], [block, block + 100])
                    self.assertEqual(run["lost"], 0)
                start = first_sound(light["samples"])
                self.assertEqual(first_sound(heavy["samples"]), start)
                self.assertEqual(light["samples"][start:start + 20000], heavy["samples"][start:start + 20000])

    def test_a_turn_at_a_block(self):
        with Emulation(HERE / "apps" / "blocktime") as emu:
            self.assertIsNone(emu.run(BOOT)["error"])
            self.assertIsNone(emu.turn_at_block(PRESS, 2, -3)["error"])
            self.assertEqual(emu.inputs[-1]["delivered_block"], PRESS)

    def test_the_command_line_takes_blocks(self):
        import emulate
        self.assertEqual(emulate.main([str(HERE / "apps" / "blocktime"), "--key", f"32@b{PRESS}",
                                       "--cycles", str(1_400_000_000)]), 0)
        report = json.loads((paths.BUILD / "emulate" / "result.json").read_text())
        self.assertEqual([(i["down"], i["delivered_block"]) for i in report["inputs"]], [(True, PRESS), (False, PRESS + 15)])
        self.assertEqual(emulate.main([str(HERE / "apps" / "blocktime"), "--key", f"32@b{PRESS}",
                                       "--key", "33@900000000"]), 2)   # blocks and cycles together: refused


if __name__ == "__main__":
    unittest.main()
