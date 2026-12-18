"""The card's own context (firmware/kernel/card.c) on the emulator, whose card answers at once: the file, stream
and loader tests (and stream seeks) again with card_test_pause set, so a round gives way to the main loop at every wait on the card,
in the middle of its FatFs calls. Every interleaving the slice allows on a slow card then happens: an immediate
call, a close, a card removal or an app dropped while a round is waiting. Each class checks its runs did pause.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_card_context
"""
import contextlib
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE.parent))

import build_app  # noqa: E402
import paths  # noqa: E402
from tests import test_files, test_sampler, test_stream_player, test_stream_seek, test_streams  # noqa: E402


@contextlib.contextmanager
def pausing_emulations(paused):
    """While inside, each Emulation made gives way at every card wait, and adds its card_pauses to `paused`."""
    import emulate
    original = emulate.Emulation

    class Emulation(original):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, **kwargs)
            self.cpu.write(self.names["card_test_pause"], (1).to_bytes(4, "little"))

        def close(self):
            paused.append(self.word("card_pauses"))
            super().close()

    emulate.Emulation = Emulation
    try:
        yield
    finally:
        emulate.Emulation = original


def pausing(test_class):
    class Pausing(test_class):
        @classmethod
        def setUpClass(cls):                 # some tests make their Emulation here (test_sampler)
            cls.paused = []
            with pausing_emulations(cls.paused):
                super().setUpClass()

        def run(self, result=None):
            with pausing_emulations(self.paused):
                return super().run(result)

        @classmethod
        def tearDownClass(cls):
            super().tearDownClass()
            if not any(cls.paused):
                raise AssertionError(f"{cls.__name__}: no round gave way ({cls.paused})")

    Pausing.__name__ = Pausing.__qualname__ = "Pausing" + test_class.__name__
    return Pausing


needs = unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
PausingFiles = needs(pausing(test_files.Files))
PausingStreams = needs(pausing(test_streams.Streams))
PausingStreamPlayer = needs(pausing(test_stream_player.StreamPlayerEmulated))
PausingSampler = needs(pausing(test_sampler.Sampler))
PausingStreamSeek = needs(pausing(test_stream_seek.StreamSeek))


@needs
class StreamsDuringASave(unittest.TestCase):
    def test_a_stream_keeps_playing_through_a_large_save(self):
        """tests/apps/savefeed: a 2 MiB files::save (an immediate call, holding the main loop) while a stream plays
        through a 4 KiB ring: Enaga tops the stream up between the save's pieces, so it never runs dry."""
        from emulate import Emulation
        long = bytes((i * 7) & 255 for i in range(4 << 20))
        with Emulation(HERE / "apps" / "savefeed", "SAVEFEED", card_files={"/SAMPLES/LONG.RAW": long}, card_mib=16) as emu:
            line = None
            for _ in range(80):
                self.assertIsNone(emu.run(100 * 372_000)["error"])
                line = next((entry for entry in emu.report()["log"] if entry.startswith("SAVEFEED ")), None)
                if line:
                    break
            self.assertIsNotNone(line, emu.report()["log"])
            underruns, took = map(int, line.split()[1:])
            self.assertGreater(took, 20)              # long enough to drain the ring (21 ms) without the top-ups
            self.assertEqual(underruns, 0, line)

if __name__ == "__main__":
    unittest.main()
