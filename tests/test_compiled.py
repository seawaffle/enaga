"""The emulator's compiled guest code (tools/emulate.py: Emulation's `compiled`, ENAGA_COMPILED): a run ends in the same
state, with the same audio and log, as an interpreted one, and a host that can't compile only runs slower. A
difference between the two is an emulator bug: report it there with the app and the cycle.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest discover -s tests -p test_compiled.py -v
"""
import contextlib
import io
import os
import sys
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import emulate  # noqa: E402
import paths  # noqa: E402
from emulate import MS, Emulation  # noqa: E402

SYNTH = ENAGA / "examples" / "synth"
PRESS = 900                                    # an audio block after the boot


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
@unittest.skipUnless(paths.emulator_present(), "ENAGA_EMULATOR not set to the SmplTrek emulator directory")
class Compiled(unittest.TestCase):
    def play(self, compiled):
        """The synth: a chord, a knob turned while it sounds, the keys let go."""
        with Emulation(SYNTH, keep_audio=True, compiled=compiled) as emu:
            results = [emu.run(1000 * MS)]
            block = max(PRESS, emu.word("audio_blocks") + 50)
            results += [emu.key_at_block(block + 20 * i, key, True) for i, key in enumerate((32, 34, 36))]
            emu.turn(0, 3)
            results += [emu.run(400 * MS)]
            block = emu.word("audio_blocks") + 50
            results += [emu.key_at_block(block + 20 * i, key, False) for i, key in enumerate((32, 34, 36))]
            results += [emu.run(300 * MS)]
            return dict(errors=[r["error"] for r in results], cycles=[r["cycles"] for r in results],
                        state=emu.cpu.state(), audio=bytes(emu.audio), lost=emu.audio_lost, log=emu.log(),
                        inputs=emu.inputs, screen=emu.cpu.oled_frame()), emu.cpu.block_state()

    def test_a_run_is_the_same_compiled_and_interpreted(self):
        (compiled, blocks), (interpreted, none) = self.play(True), self.play(False)
        self.assertEqual(set(interpreted["errors"]), {None})
        self.assertTrue(any(interpreted["audio"]))             # the synth sounded
        for part in interpreted:
            if part != "audio":
                self.assertEqual(compiled[part], interpreted[part], part)
        self.assertTrue(compiled["audio"] == interpreted["audio"], "the audio differs")   # no dump of the bytes
        self.assertGreater(blocks["installed"], 0)             # and code was compiled, and did much of the work
        self.assertGreater(blocks["block_cycles"], compiled["state"]["cycles"] // 20)
        self.assertEqual((none["enabled"], none["installed"]), (0, 0))

    def test_the_environment_turns_it_off(self):
        for value, compiled, on in (("0", None, 0), ("1", None, 1), (None, None, 1), ("0", True, 1), (None, False, 0)):
            with self.subTest(value=value, compiled=compiled), mock.patch.dict(os.environ):
                os.environ.pop("ENAGA_COMPILED", None)
                if value is not None:
                    os.environ["ENAGA_COMPILED"] = value
                with Emulation(compiled=compiled) as emu:
                    self.assertEqual(emu.cpu.block_state()["enabled"], on)

    def test_a_host_that_cannot_compile_says_so_once(self):
        paths.use_emulator()
        import blocks
        said = io.StringIO()
        with mock.patch.object(blocks, "compile_blocks", side_effect=ValueError("no compiler")) as tried, \
                mock.patch.object(emulate, "_compile_failed", False), contextlib.redirect_stderr(said):
            for _ in range(2):
                with Emulation(compiled=True) as emu:
                    self.assertIsNone(emu.run(3 * emulate.COMPILE_CYCLES)["error"])
        self.assertEqual(tried.call_count, 1)
        self.assertEqual(said.getvalue().count("no compiler"), 1)


if __name__ == "__main__":
    unittest.main()
