"""enaga video (tools/video.py): the sound as the clock of the picture, with a computer's clock that runs off the
unit's and with sound lost on the way; the video ffmpeg makes; which audio input is taken; what is said when something
is missing. And a whole take of tests/apps/avsync from the firmware on the emulator, its screen by the debug port and
its sound by USB audio at once. Needs ffmpeg; the last, the emulator and the toolchain too.

    python3 -B -m unittest tests.test_video
"""
import contextlib
import io
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))
sys.path.insert(0, str(HERE))

import av_sync  # noqa: E402
import build_app  # noqa: E402
import paths  # noqa: E402
import usb_debug  # noqa: E402
import video  # noqa: E402

CLICK, TONE = 48960, 240                         # samples: as tests/apps/avsync
WHITE, BLACK = [[15] * 128] * 128, [[0] * 128] * 128
GREYS = [[(x // 8) for x in range(128)]] * 128


class PretendUnit:
    """The sound and the screen of a unit whose clock the computer's runs `ppm` fast of: a click every 1.02 s and, as
    it starts, a white screen for 0.2 s. A screen takes 40 ms, and 10 ms blocks of sound come 5 to 12 ms late."""
    name = "Pretend"

    def __init__(self, ppm=0, lose=(), end=None, frame=None):
        self.ppm, self.lose, self.end, self.frame = ppm, lose, end, frame
        self.real, self.blocks, self.sound = 0.0, 0, None

    def clock(self):
        return 1000 + self.real * (1 + self.ppm * 1e-6)

    def start(self, sound):
        self.sound = sound

    def stop(self):
        self.sound = None

    def wait(self, seconds):
        until = self.real + seconds
        while self.sound:
            n = self.blocks
            due = 0.01 * (n + 1) + 0.005 + 0.001 * (n * 5 % 8)
            if due > until:
                break
            self.real, self.blocks = max(self.real, due), n + 1
            if n in self.lose:
                continue
            at = 480 * n
            self.sound(b"".join(struct.pack("<hh", *[12000 if (at + i) % CLICK < TONE else 0] * 2) for i in range(480)),
                       n - 1 in self.lose)
        self.real = until

    def screen(self, timeout=10.0):
        if self.end and self.real > self.end:
            raise ConnectionError("the debug port went away")
        shown = self.frame or (WHITE if self.real * 48000 % CLICK < 9600 else BLACK)
        self.wait(0.04)
        return shown

    def status(self):
        return ["AUDIO 0 BLOCKS 100 OVERRUNS 3"]


class Folder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def take(self, unit, seconds, name="t.take"):
        take = video.Take(self.folder / name, unit.clock)
        return take, video.record(unit, unit, take, seconds)


class Takes(Folder):
    def test_the_picture_stays_with_the_sound(self):
        for ppm in (0, 400, -400):                # far worse than a computer's: 24 ms in a minute
            with self.subTest(ppm=ppm):
                unit = PretendUnit(ppm)
                take, why = self.take(unit, 60, f"{ppm}.take")
                self.assertIsNone(why)
                got = av_sync.differences(take.folder)
                self.assertGreater(len(got), 56)
                self.assertGreater(min(got), -12)  # a screen is fetched up to 40 ms after it changed, and the least
                self.assertLess(max(got), 45)      # delayed block came 5 ms late
                clock = video.Clock([(float(a), int(b)) for a, b in
                                     map(str.split, (take.folder / "clock.txt").read_text().splitlines())])
                off = [clock(1000 + t * (1 + ppm * 1e-6)) - t for t in range(60)]
                self.assertLess(max(off) - min(off), 0.005, off)

    def test_lost_sound_moves_nothing_after_it(self):
        take, why = self.take(PretendUnit(lose=range(2000, 2030)), 45)     # 0.3 s of it
        self.assertIsNone(why)
        self.assertEqual(take.lost, 1)
        got = av_sync.differences(take.folder)
        self.assertEqual(av_sync.uneven(av_sync.sound(take.folder)), [-14400])
        for d in got[:8] + got[-8:]:              # not those within the 10 s it happened in
            self.assertTrue(-10 < d < 45, got)

    def test_a_unit_unplugged_leaves_a_whole_take(self):
        take, why = self.take(PretendUnit(end=3), None)
        self.assertEqual(why, "the debug port went away")
        seconds, frames = video.load(take.folder)
        self.assertAlmostEqual(seconds, 3, delta=0.1)
        self.assertGreater(len(frames), 4)

    def test_no_sound_ends_it(self):
        unit = PretendUnit()
        unit.lose = range(1 << 30)
        take, why = self.take(unit, None)
        self.assertEqual(why, "no sound came from the unit's audio input")
        self.assertEqual(take.arrived, 0)

    def test_greys_survive_the_packing(self):
        self.assertEqual(video.greys(video.pack(GREYS)), bytes(17 * g for row in GREYS for g in row))


@unittest.skipUnless(shutil.which("ffmpeg") and shutil.which("ffprobe"), "needs ffmpeg")
class Videos(Folder):
    def picture(self, path, at, width, height):
        raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-ss", str(at), "-i", str(path), "-frames:v", "1",
                              "-f", "rawvideo", "-pix_fmt", "gray", "-"], capture_output=True, check=True).stdout
        self.assertEqual(len(raw), width * height)
        return raw

    def test_shapes_sizes_and_greys(self):
        take, _ = self.take(PretendUnit(frame=GREYS), 2)
        for shape, scale, width, height in (("square", 8, 1024, 1024), ("wide", 8, 1920, 1080), ("tall", 8, 1080, 1920),
                                            ("square", 4, 512, 512), ("wide", 4, 960, 540)):
            with self.subTest(shape=shape, scale=scale):
                out = self.folder / f"{shape}{scale}.mp4"
                seconds = video.render(take.folder, out, shape, scale)
                info = json.loads(subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(out)],
                                                 capture_output=True, check=True).stdout)["streams"]
                v, a = (next(s for s in info if s["codec_type"] == kind) for kind in ("video", "audio"))
                self.assertEqual((v["codec_name"], v["width"], v["height"], v["pix_fmt"], v["nb_frames"]),
                                 ("h264", width, height, "yuv420p", str(round(seconds * 60))))
                self.assertEqual((a["codec_name"], a["sample_rate"], a["channels"]), ("aac", "48000", 2))
                raw = self.picture(out, 1, width, height)
                left, side = (width - 128 * scale) // 2, 8 * scale       # each grey is a bar this wide
                row = raw[width * (height // 2):][:width]
                for g in range(16):              # square pixels: flat right up to a bar's edges
                    for x in (left + g * side + 1, left + (g + 1) * side - 2):
                        self.assertAlmostEqual(row[x], 17 * g, delta=4)
                if left:
                    self.assertLess(max(row[:left - 1]), 3)

    def test_yellow(self):
        take, _ = self.take(PretendUnit(frame=GREYS), 2)
        out = self.folder / "yellow.mp4"
        video.render(take.folder, out, scale=4, yellow=True)
        raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-ss", "1", "-i", str(out), "-frames:v", "1",
                              "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], capture_output=True, check=True).stdout
        row = raw[3 * 512 * 256:][:3 * 512]
        for g in (0, 8, 15):                    # the middle of each grey's bar: that much of the yellow
            x = g * 32 + 16
            for got, full in zip(row[3 * x:3 * x + 3], video.YELLOW):
                self.assertAlmostEqual(got, full * g / 15, delta=8, msg=f"grey {g}")

    def test_the_video_is_in_sync_and_sync_moves_it(self):
        take, _ = self.take(PretendUnit(), 4)
        for ms in (0, 200):
            out = self.folder / f"{ms}.mp4"
            video.render(take.folder, out, scale=4, sync_ms=ms)
            white = [self.picture(out, 1.02 + t, 512, 512)[-1] > 128 for t in (-0.05, 0.1, 0.3)]
            self.assertEqual(white, [False, ms == 0, ms != 0])

    def run_main(self, *argv, unit=None):
        unit = unit or PretendUnit()
        err, out = io.StringIO(), io.StringIO()
        real = video.Take
        with mock.patch.object(video, "Main", lambda choice: unit), mock.patch.object(usb_debug, "open_port", lambda port: unit), \
                mock.patch.object(video, "Take", lambda folder: real(folder, unit.clock)), \
                contextlib.redirect_stderr(err), contextlib.redirect_stdout(out):
            code = video.main([str(a) for a in argv])
        return code, err.getvalue() + out.getvalue()

    def test_the_command(self):
        jam = self.folder / "jam.mp4"
        code, said = self.run_main(jam, "--seconds", 2, "--scale", 4)
        self.assertEqual((code, sorted(p.name for p in self.folder.iterdir())), (0, ["jam.mp4"]), said)
        code, said = self.run_main(jam, "--seconds", 2)
        self.assertEqual(code, 1)
        self.assertIn("is already there", said)
        code, said = self.run_main(self.folder / "b.mp4", "--seconds", 2, "--scale", 4, "--keep")
        self.assertTrue((self.folder / "b.take" / "sound.wav").is_file())
        code, said = self.run_main(self.folder / "c.mp4", "--take", self.folder / "b.take", "--shape", "tall", "--scale", 4)
        self.assertEqual(code, 0, said)
        self.assertTrue((self.folder / "b.take").is_dir())

    def test_a_failed_video_keeps_the_recording(self):
        with mock.patch.object(video, "command", lambda *a: ["ffmpeg", "-loglevel", "quiet", "-i", "nothing", "x.mp4"]):
            code, said = self.run_main(self.folder / "jam.mp4", "--seconds", 2)
        self.assertEqual(code, 1)
        self.assertIn("--take", said)
        self.assertEqual(self.run_main(self.folder / "jam.mp4", "--take", self.folder / "jam.take", "--scale", 4)[0], 0)

    def test_nothing_recorded_leaves_nothing(self):
        code, said = self.run_main(self.folder / "jam.mp4", unit=PretendUnit(lose=range(1 << 30)))
        self.assertEqual((code, list(self.folder.iterdir())), (1, []))
        self.assertIn("no sound came", said)


class Inputs(unittest.TestCase):
    def test_main_by_wasapi_on_windows(self):
        apis = ["MME", "Windows DirectSound", "Windows WASAPI", "Windows WDM-KS"]
        names = [("Microphone", 2), ("Digital Audio Interface (4- Enaga SmplTrek)", 18), ("Line (4- Enaga SmplTrek)", 2),
                 ("Speakers (4- Enaga SmplTrek)", 0)]
        devices = [dict(name=n, max_input_channels=c, hostapi=api) for api in range(4) for n, c in names]
        self.assertEqual(video.pick(devices, apis), 2 * 4 + 2)
        self.assertEqual(video.pick(devices, apis, "digital"), 2 * 4 + 1)
        with self.assertRaisesRegex(video.Failed, "no Enaga audio input.*Microphone"):
            video.pick(devices[:1], apis)

    def test_linux_and_macos(self):
        device = dict(name="Enaga SmplTrek: USB Audio (hw:2,0)", max_input_channels=2, hostapi=0)
        for api in ("ALSA", "Core Audio"):
            self.assertEqual(video.pick([device], [api]), 0)


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class OnTheEmulator(Folder):
    def test_a_take_from_the_firmware(self):
        from emulate import EmulatorTransport, Emulation
        emu = Emulation(HERE / "apps" / "avsync")
        self.addCleanup(emu.close)
        self.assertIsNone(emu.run(300_000_000)["error"])
        emu.cpu.usb_attach()
        emu.cpu.usb_enumerate()
        source = types.SimpleNamespace(sound=None)

        class Transport(EmulatorTransport):
            def clock(self):                  # the guest's own: receive waits in usb_in too
                return emu.cpu.cycles() / 372e6

            def receive(self, timeout):
                got = super().receive(timeout)
                data = b"".join(bytes(r["data"]) for r in emu.cpu.usb_iso_collect(0x83)) if source.sound else b""
                if data:
                    source.sound(data)
                return got

        transport = Transport(emu)

        def start(sound):
            self.assertEqual(emu.cpu.usb_set_interface(4, 1)["status"], "ok")
            emu.cpu.usb_iso_stream_in(0x83, 800_000, wait=False)
            source.sound = sound
        source.start, source.stop = start, lambda: None
        client = usb_debug.Client(transport, clock=transport.clock)
        take = video.Take(self.folder / "t.take", transport.clock)
        self.assertIsNone(video.record(client, source, take, 5.0))
        self.assertEqual(video.overruns(client), 0)
        got = av_sync.differences(take.folder)
        print("flashes after their clicks, ms:", [round(d) for d in got], "frames", take.frames)
        self.assertGreaterEqual(len(got), 4)
        self.assertEqual(av_sync.uneven(av_sync.sound(take.folder)), [])
        self.assertTrue(all(-20 < d < 120 for d in got), got)
        self.assertLess(take.frames, 5.2 * video.SCREENS)

        client.turn("A", 8)                   # audio() at 80 %: 208 ms a screen on a unit before DEBUG_SHARE went by speed
        client.release()
        transport.run_ms(300)
        before = transport.clock()
        for _ in range(5):
            client.screen()
            emu.cpu.usb_iso_collect(0x83)
        a_screen = (transport.clock() - before) / 5 * 1000
        print(f"a screen at 80 %: {a_screen:.0f} ms")
        self.assertLess(a_screen, 60)


if __name__ == "__main__":
    unittest.main()
