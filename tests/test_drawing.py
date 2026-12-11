"""Large text and the frame rate on the emulator, with tests/apps/drawing: what text_scaled draws, how often draw() is
called at each rate, that the frames give way to a stream running low, and that the rate ends with the app. Canvas's
lines, circles and images are tests/ui/host.cpp's.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_drawing
"""
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import card  # noqa: E402
import paths  # noqa: E402
from emulate import MS, Emulation  # noqa: E402
from test_cache import data_symbol  # noqa: E402

STEP1 = 32


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class Drawing(unittest.TestCase):
    def setUp(self):
        self.built = build_app.build(HERE / "apps" / "drawing", paths.BUILD / "apps" / "drawing", "DRAWING")
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "card.img"
            card.make(image, 64, "fat", {"/SAMPLES/LONG.RAW": bytes(24 << 20),
                                         "/ENAGA/APPS/DRAWING/APP.ENA": self.built["package"]})
            self.emu = Emulation()
            self.emu.cpu.sd_load(image.read_bytes())
        self.run_ms(1500)

    def tearDown(self):
        self.emu.close()

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(ms * MS)["error"])

    def read(self, name):
        return int.from_bytes(self.emu.cpu.read(data_symbol(self.built["elf"], name), 4), "little")

    def press(self, step):
        self.emu.key(STEP1 + step - 1, True)
        self.run_ms(30)
        self.emu.key(STEP1 + step - 1, False)
        self.run_ms(30)

    def count(self, name, ms=1000):
        before = self.read(name)
        self.run_ms(ms)
        return (self.read(name) - before) * 1000 / ms

    def test_large_text(self):
        pixels = self.emu.cpu.read(self.emu.names["canvas"], 128 * 128)
        at = lambda x, y: pixels[y * 128 + x]  # noqa: E731
        small = [[at(x, y) for x in range(5)] for y in range(7)]
        self.assertIn(15, small[0])
        for y in range(21):
            for x in range(15):
                self.assertEqual(at(10 + x, y), 12 if small[y // 3][x // 3] else 0, (x, y))
        self.assertFalse(any(at(x, y) for x in range(60, 88) for y in range(18)))   # a size past the largest

    def test_the_rate_is_what_was_asked(self):
        self.assertAlmostEqual(self.count("g_draws"), 20, delta=1)
        for step, rate in ((2, 30), (3, 60), (1, 20), (3, 60)):
            self.press(step)
            self.assertEqual(self.emu.report()["log"][-1], "F0")
            sent = self.emu.word("oled_dma_frames")
            self.assertAlmostEqual(self.count("g_draws"), rate, delta=rate * 0.06 + 1)
            self.assertAlmostEqual(self.emu.word("oled_dma_frames") - sent, rate, delta=rate * 0.06 + 2)
        self.press(4)                                     # 61: refused, the rate stays
        self.assertEqual(self.emu.report()["log"][-1], "F-1")
        self.assertEqual(self.emu.word("app_frame_ms"), 16)
        self.assertEqual(self.emu.word("oled_dma_timeouts"), 0)

    def test_frames_give_way_to_a_stream(self):
        self.press(3)
        self.press(5)
        self.assertLess(self.read("g_stream_state"), 2)   # not at its end
        self.assertLess(self.count("g_draws", 300), 27)
        self.assertLess(self.read("g_stream_state"), 2)
        self.run_ms(4000)
        self.assertEqual(self.read("g_stream_state"), 2)  # over: the frames are back
        self.assertGreater(self.count("g_draws"), 55)


if __name__ == "__main__":
    unittest.main()
