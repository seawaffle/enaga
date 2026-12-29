"""wav::StreamPlayer on a PC and on the emulator.

- On a PC: tests/host/stream_player.cpp built by tools/host_test.py with the stand-in host's card and streams,
  plain and under the sanitizers. Needs only the PC's g++ and gcc.
- On the emulator: tests/apps/player plays a 24-bit file at its own rate through a small ring, checking every
  sample (frames split across the ring's reads), seven 44.1 kHz files converted at once (timed), and a seek.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_stream_player
"""
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
TOOL = ENAGA / "tools" / "host_test.py"
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

MS = 372_000


def wav_file(data, channels, rate, bits):
    frame = channels * bits // 8
    fmt = struct.pack("<HHIIHH", 1, channels, rate, rate * frame, frame, bits)
    body = b"WAVE" + b"fmt " + struct.pack("<I", 16) + fmt + b"data" + struct.pack("<I", len(data)) + data
    return b"RIFF" + struct.pack("<I", len(body)) + body


def a24():
    """72,000 stereo frames: sample j is (j * 7919 + (j >> 11) * 13) mod 2^24."""
    return b"".join(((j * 7919 + (j >> 11) * 13) & 0xFFFFFF).to_bytes(3, "little") for j in range(2 * 72000))


def b16():
    import math
    return struct.pack("<132300h", *(int(12000 * math.sin(j * 0.01)) for j in range(132300)))


@unittest.skipUnless(shutil.which("g++") and shutil.which("gcc"), "needs the PC's g++ and gcc")
class StreamPlayerTest(unittest.TestCase):
    def test_stream_player(self):
        with tempfile.TemporaryDirectory() as d:
            app = Path(d) / "app"
            (app / "tests").mkdir(parents=True)
            (app / "app.cpp").write_text("#include <enaga/app.hpp>\nclass A : public enaga::App {};\nENAGA_APP(A)\n")
            shutil.copy(HERE / "host" / "stream_player.cpp", app / "tests" / "stream_player.cpp")
            for args in ([], ["--sanitize"]):
                with self.subTest(args=args):
                    r = subprocess.run([sys.executable, "-B", str(TOOL), str(app), *args], capture_output=True, text=True)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertIn("1 of 1 passed", r.stdout)


if __name__ == "__main__":
    unittest.main()


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class StreamPlayerEmulated(unittest.TestCase):
    def test_loop_regions_on_the_emulator(self):
        """tests/apps/looper: a loop played into and round, then moved and played round, every sample checked in
        audio(); the second stream sent back to the loop's start from audio() (Stream::seek there). Then short loops,
        down to loop_min, 20 laps each: every sample right (the emulator's card answering at once, none underruns)."""
        import card
        from emulate import Emulation
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "card.img"
            package = build_app.build(HERE / "apps" / "looper", paths.BUILD / "apps" / "looper", "LOOPER")["package"]
            card.make(image, 64, "fat", {"/SAMPLES/A24.WAV": wav_file(a24(), 2, 48000, 24),
                                         "/ENAGA/APPS/LOOPER/APP.ENA": package})
            with Emulation() as emu:
                emu.cpu.sd_load(image.read_bytes())
                log = []
                for _ in range(100):                                      # up to 10 s of emulated time
                    self.assertIsNone(emu.run(100 * MS)["error"])
                    log = emu.report()["log"]
                    if "LOOP SHORT DONE" in log:
                        break
                self.assertIn("LOOP DONE", log, log)
                self.assertIn("LOOP SHORT DONE", log, log)
                # The playing stream's, once its ring was full; the loop's, at its first seek, before its ring was.
                self.assertEqual(emu.word("map_count"), 2)
                self.assertEqual(emu.word("audio_overruns"), 0)
        shorts = [list(map(int, t.split()[2:])) for t in log if t.startswith("LOOP SHORT ") and t != "LOOP SHORT DONE"]
        self.assertEqual(shorts, [[n, 0, 0] for n in (4800, 2400, 1200, 512)], log)
        line = next(t for t in log if t.startswith("LOOP ") and t[5:6].isdigit())
        mismatches, underruns, laps, frames = map(int, line.split()[1:])
        self.assertEqual((mismatches, underruns, laps), (0, 0, 5), line)
        # 0-30,000 (the first lap ends), once round 10,000, 4,000 into the third, on to 52,000, twice round 12,000:
        # 96,000, give or take the block the move came in.
        self.assertTrue(abs(frames - 96000) <= 128, frames)

    def test_on_the_emulator(self):
        import card
        from emulate import Emulation
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "card.img"
            package = build_app.build(HERE / "apps" / "player", paths.BUILD / "apps" / "player", "PLAYER")["package"]
            card.make(image, 64, "fat", {"/SAMPLES/A24.WAV": wav_file(a24(), 2, 48000, 24),
                                         "/SAMPLES/B.WAV": wav_file(b16(), 2, 44100, 16),
                                         "/ENAGA/APPS/PLAYER/APP.ENA": package})
            with Emulation() as emu:
                emu.cpu.sd_load(image.read_bytes())
                log = []
                for _ in range(60):                                       # up to 6 s of emulated time
                    self.assertIsNone(emu.run(100 * MS)["error"])
                    log = emu.report()["log"]
                    if "PLAYER DONE" in log:
                        break
                self.assertIn("PLAYER DONE", log, log)
                self.assertEqual(emu.word("audio_overruns"), 0)
                self.assertEqual(emu.word("map_count"), 8)   # each stream's, once its ring was full (files.c map_one)
                image.write_bytes(emu.cpu.sd_read())
            results = {}
            for line in card.get(image, "/ENAGA/DATA/PLAYER/RESULTS.TXT").decode().splitlines():
                name, value = line.rsplit(" ", 1)
                results.setdefault(name, []).append(int(value))
        print("\nStreamPlayer, 7 x 16-bit stereo 44.1 kHz to 48 kHz, cycles a block: average",
              results["b_cycles_average"], "max", results["b_cycles_max"])
        made = -(-66150 * 48000 // 44100)
        expected = {
            "open_a": [0], "open_b": [0] * 7, "a_state": [4], "a_frames": [72000], "a_position": [72000],
            "a_mismatches": [0], "a_underruns": [0], "b_underruns": [0], "seek": [0], "seek_made": [64],
            "seek_mismatches": [0],
        }
        for name, value in expected.items():
            self.assertEqual(results.get(name), value, name)
        self.assertLessEqual(abs(results["b_made"][0] - 7 * made), 7)
