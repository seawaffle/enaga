#!/usr/bin/env python3
"""A video of a unit: its screen, enlarged with square pixels, and its stereo output, both over the USB cable.

    python3 -B tools/video.py jam.mp4                     # records until Ctrl-C, then writes the video
    python3 -B tools/video.py jam.mp4 --seconds 60        # or for a minute
    python3 -B tools/video.py jam.mp4 --shape tall        # 1080 x 1920, the screen in the middle (wide: 1920 x 1080)
    python3 -B tools/video.py jam.mp4 --keep              # and keeps jam.take: sound.wav and the screen as it came
    python3 -B tools/video.py jam-wide.mp4 --take jam.take --shape wide     # another video from a kept take
    python3 -B tools/video.py jam.mp4 --yellow            # the screen in the unit's own yellow, not grey

The sound is the unit's USB audio input Main (48 kHz, 16-bit), as it left the app; the screen comes from the debug
port (tools/usb_debug.py), each frame with the time it was asked for. While recording, both go to a folder beside the
video (NAME.take); ffmpeg makes the video from it afterwards, so encoding never competes with the recording, and the
folder stays if that fails. The sound's samples are the clock: a frame is shown at the sample that arrived as it was
asked for, so neither a computer's clock that runs a little off the unit's nor lost sound moves the two apart.

Needs ffmpeg on the PATH, and python-rtmidi and sounddevice (pip install python-rtmidi sounddevice), on Windows, macOS
or Linux. WSL doesn't see the unit: use Windows' own Python. On macOS, allow the terminal the microphone.
"""
import argparse
import array
import queue
import shutil
import struct
import subprocess
import sys
import time
import wave
from bisect import bisect_right
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import usb_debug  # noqa: E402

RATE, FPS, SIDE = 48000, 60, 128               # 60: an app's 20 frames a second are 3 each
SHAPES = {"square": (128, 128), "wide": (240, 135), "tall": (135, 240)}   # in screen pixels, times --scale
SCREENS = 30                                   # asked for a second, at most: more would take the app's time on the unit
SYNC_MS = -35                                  # how much later than its sample a frame is shown: measured on a unit
HEX = "0123456789abcdef"
TO_HEX = bytes(ord(HEX[min(i, 15)]) for i in range(256))
YELLOW = (230, 255, 66)    # the unit's display at full brightness: the median of 133 photos of it (website/static/shared/site.js too)
TO_GREY = bytes(17 * HEX.index(chr(i)) if chr(i) in HEX else 0 for i in range(256))
RECORD = struct.Struct("<d8192s")              # a frame in screen.bin: its time, then two pixels a byte


class Failed(Exception):
    """Said to the user as it is."""


# ---- A take: sound.wav, screen.bin, clock.txt --------------------------------------------------------------------

def pack(frame):
    return bytes.fromhex(b"".join(map(bytes, frame)).translate(TO_HEX).decode())


def greys(packed):
    return packed.hex().encode().translate(TO_GREY)


class Take:
    """The folder while it is written. `sound` is called from the audio thread; everything else from one other."""

    def __init__(self, folder, clock=time.perf_counter):
        self.folder, self.clock = folder, clock
        folder.mkdir()
        self.wav = wave.open(str(folder / "sound.wav"), "wb")
        self.wav.setnchannels(2)
        self.wav.setsampwidth(2)
        self.wav.setframerate(RATE)
        self.screen = (folder / "screen.bin").open("wb")
        self.times = (folder / "clock.txt").open("w")
        self.blocks = queue.SimpleQueue()
        self.arrived = self.written = self.frames = self.second = self.lost = self.peak = 0
        self.heard = None                      # when sound last came
        self.best = None                       # this second's block that waited the least: (delay, time, samples)
        self.last = None

    def sound(self, data, overflow=False):
        now = self.clock()
        self.arrived += len(data) // 4
        self.lost += bool(overflow)
        self.heard = now
        self.blocks.put((now, self.arrived, data))

    def save_sound(self):
        while not self.blocks.empty():
            now, samples, data = self.blocks.get()
            self.wav.writeframes(data)
            self.written += len(data) // 4
            pcm = array.array("h", data)
            self.peak = max(self.peak, max(pcm), -min(pcm)) if pcm else self.peak
            if samples // RATE != self.second:
                self.save_clock()
                self.second = samples // RATE
            delay = now - samples / RATE
            if self.best is None or delay < self.best[0]:
                self.best = (delay, now, samples)

    def save_clock(self):
        if self.best:
            self.times.write(f"{self.best[1]:.6f} {self.best[2]}\n")
            self.times.flush()
        self.best = None

    def frame(self, at, frame):
        self.frames += 1
        packed = pack(frame)
        if packed != self.last:
            self.screen.write(RECORD.pack(at, packed))
            self.last = packed

    def close(self):
        self.save_sound()
        self.save_clock()
        for f in (self.wav, self.screen, self.times):
            f.close()


class Clock:
    """A time on the computer -> seconds into the sound. Each block came some ms after its last sample, the least
    delayed one of every 10 s showing where the sound really was; between those, a straight line."""

    def __init__(self, marks):                 # [(time, samples arrived by then)]
        best = {}
        for at, samples in marks:
            k = samples // (10 * RATE)
            best[k] = min(best.get(k, (float("inf"),)), (at - samples / RATE, at))
        self.points = sorted((at, delay) for delay, at in best.values())

    def __call__(self, at):
        i = bisect_right(self.points, (at,))
        a, b = self.points[max(i - 1, 0)], self.points[min(i, len(self.points) - 1)]
        part = (at - a[0]) / (b[0] - a[0]) if b[0] > a[0] else 0
        return at - (a[1] + part * (b[1] - a[1]))


def load(folder):
    """A take: its length in seconds and [(seconds into the sound, packed frame)]."""
    try:
        with wave.open(str(folder / "sound.wav")) as w:
            seconds = w.getnframes() / w.getframerate()
        marks = [(float(a), int(b)) for a, b in map(str.split, (folder / "clock.txt").read_text().splitlines())]
        data = (folder / "screen.bin").read_bytes()
    except (OSError, EOFError, ValueError, wave.Error) as e:
        raise Failed(f"{folder} isn't a whole take ({e})") from e
    whole = len(data) - len(data) % RECORD.size
    if not marks or not whole or not seconds:
        raise Failed(f"{folder} has no " + ("picture" if marks and seconds else "sound"))
    clock = Clock(marks)
    return seconds, [(clock(at), frame) for at, frame in RECORD.iter_unpack(data[:whole])]


# ---- Recording ---------------------------------------------------------------------------------------------------

class Main:
    """The unit's Main input through sounddevice. On Windows always WASAPI: a program opening the unit by WDM-KS has
    crashed Windows' own audio driver."""

    def __init__(self, choice=None):
        try:
            import sounddevice
        except (ImportError, OSError) as e:    # OSError: PortAudio itself is missing (Linux: libportaudio2)
            raise Failed(f"needs sounddevice: pip install sounddevice ({e})") from e
        self.sd = sounddevice
        apis = [a["name"] for a in sounddevice.query_hostapis()]
        self.index = pick(sounddevice.query_devices(), apis, choice)
        self.name = sounddevice.query_devices(self.index)["name"]
        self.stream = None

    def start(self, sound):
        try:
            self.stream = self.sd.RawInputStream(
                device=self.index, samplerate=RATE, channels=2, dtype="int16",
                callback=lambda data, frames, when, status: sound(bytes(data), status.input_overflow))
            self.stream.start()
        except self.sd.PortAudioError as e:
            hint = ("; is microphone access on in Windows' privacy settings, for desktop apps too?"
                    if sys.platform == "win32" else "")
            raise Failed(f"can't record from {self.name}: {e}{hint}") from e

    def stop(self):
        if self.stream:
            try:
                self.stream.close()
            except self.sd.PortAudioError:     # the unit has gone
                pass


def pick(devices, apis, choice=None):
    """The index of the unit's stereo input: Main has fewer channels than Multitrack beside it."""
    wanted = (choice or "enaga").lower()
    found = [(d["max_input_channels"], i) for i, d in enumerate(devices)
             if wanted in d["name"].lower() and d["max_input_channels"] >= 2
             and (apis[d["hostapi"]] == "Windows WASAPI" or not apis[d["hostapi"]].startswith(("Windows", "MME")))]
    if not found:
        raise Failed("no Enaga audio input: is the unit on USB? (inputs: " + ", ".join(
            sorted({d["name"] for d in devices if d["max_input_channels"]})) + ")")
    return min(found)[1]


def record(client, source, take, seconds=None, say=lambda text: None):
    """Screens and sound into the take, until Ctrl-C, `seconds` of sound, or the unit goes. Returns why it ended early,
    or None."""
    began = shown = take.clock()
    why = silent_screen = None
    try:
        source.start(take.sound)
        while seconds is None or take.written < seconds * RATE:
            at = take.clock()
            try:
                take.frame(at, client.screen(timeout=2.0))
                silent_screen = None
            except (RuntimeError, TimeoutError):   # an app starting, the card busy: the last frame stays
                silent_screen = silent_screen or at
                if at - silent_screen > 10:
                    why = "the unit stopped sending its screen"
                    break
            take.save_sound()
            now = take.clock()
            if now - (take.heard or began) > 3:
                why = "the sound stopped coming" if take.heard else "no sound came from the unit's audio input"
                break
            if now - shown >= 1:
                shown = now
                say(f"\r{take.written / RATE:6.0f} s   {take.frames / (now - began):4.1f} frames a second   "
                    f"{'sound' if take.peak else 'silence so far'}   Ctrl-C ends it ")
            early = at + 1 / SCREENS - take.clock()
            if early > 0:
                client.wait(early)
    except KeyboardInterrupt:
        pass
    except ConnectionError as e:
        why = str(e)
    finally:
        source.stop()
        take.close()
    return why


def overruns(client):
    """The blocks the app has been late for, from STATUS's AUDIO line; None if it isn't there."""
    for line in client.status():
        words = line.split()
        if words[0] == "AUDIO" and "OVERRUNS" in words:
            return int(words[words.index("OVERRUNS") + 1])
    return None


# ---- The video ---------------------------------------------------------------------------------------------------

def command(sound, out, shape, scale, ffmpeg="ffmpeg", yellow=False):
    width, height = (scale * n for n in SHAPES[shape])
    r, g, b = (v / 255 for v in YELLOW)
    tint = f"format=rgb24,colorchannelmixer=rr={r:.4f}:gg={g:.4f}:bb={b:.4f}," if yellow else ""
    picture = (f"{tint}scale={SIDE * scale}:{SIDE * scale}:flags=neighbor:in_range=full:out_range=tv:out_color_matrix=bt709,"
               f"format=yuv420p,pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:black")
    return [ffmpeg, "-hide_banner", "-loglevel", "error", "-y",
            "-f", "rawvideo", "-pixel_format", "gray", "-video_size", f"{SIDE}x{SIDE}", "-framerate", str(FPS), "-i", "-",
            "-i", str(sound), "-map", "0:v", "-map", "1:a", "-vf", picture,
            "-c:v", "libx264", "-preset", "medium", "-crf", "12", "-color_range", "tv", "-colorspace", "bt709",
            "-color_primaries", "bt709", "-color_trc", "bt709", "-c:a", "aac", "-b:a", "320k",
            "-movflags", "+faststart", str(out)]


def render(folder, out, shape="square", scale=8, sync_ms=SYNC_MS, ffmpeg="ffmpeg", yellow=False):
    seconds, frames = load(folder)
    process = subprocess.Popen(command(folder / "sound.wav", out, shape, scale, ffmpeg, yellow), stdin=subprocess.PIPE)
    done = False
    try:
        at, picture = 0, greys(frames[0][1])
        for k in range(max(1, round(seconds * FPS))):
            moved = at
            while at + 1 < len(frames) and frames[at + 1][0] + sync_ms / 1000 <= k / FPS:
                at += 1
            if at != moved:
                picture = greys(frames[at][1])
            process.stdin.write(picture)
        process.stdin.close()
        done = process.wait() == 0
    except OSError:                            # ffmpeg ended early: it has said why
        process.wait()
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        if not done:
            out.unlink(missing_ok=True)
    if not done:
        raise Failed("ffmpeg couldn't make the video")
    return seconds


def main(argv=None):
    ap = argparse.ArgumentParser(prog="video", description=__doc__.split("\n\n")[0])
    ap.add_argument("video", type=Path, nargs="?", help="the file to write, an .mp4 (default: enaga-<date>-<time>.mp4)")
    ap.add_argument("--seconds", type=float, help="end after this long (default: Ctrl-C)")
    ap.add_argument("--shape", choices=list(SHAPES), default="square",
                    help="square: the screen alone, 1024 x 1024; wide: in 1920 x 1080; tall: in 1080 x 1920")
    ap.add_argument("--scale", type=int, choices=(4, 8, 16), default=8,
                    help="the video's pixels for one of the screen's (8); 4 halves the sizes above, 16 doubles them")
    ap.add_argument("--sync", type=float, default=SYNC_MS, metavar="MS", help="show the picture this much later (or, negative, earlier)")
    ap.add_argument("--yellow", action="store_true", help="the screen in the unit's yellow (default: grey)")
    ap.add_argument("--keep", action="store_true", help="keep the take's folder, with sound.wav in it")
    ap.add_argument("--take", type=Path, help="make the video from a kept take instead of recording")
    ap.add_argument("--port", help="a part of the debug port's name")
    ap.add_argument("--input", help="a part of the audio input's name")
    args = ap.parse_args(argv)
    out = args.video or Path(time.strftime("enaga-%Y%m%d-%H%M%S.mp4"))
    if not out.suffix:
        out = out.with_suffix(".mp4")
    folder = args.take or out.with_suffix(".take")
    take = None
    try:
        if not shutil.which("ffmpeg"):
            raise Failed("needs ffmpeg on the PATH (https://ffmpeg.org/download.html)")
        if out.suffix.lower() not in (".mp4", ".mov", ".mkv"):
            raise Failed(f"{out.name}: the video's name ends in .mp4 (or .mov or .mkv)")
        if not out.parent.is_dir():
            raise Failed(f"there is no folder {out.parent}")
        if out.exists():
            raise Failed(f"{out} is already there")
        if not args.take:
            if folder.exists():
                raise Failed(f"{folder} is already there, from another recording: make its video with --take {folder}, "
                             "or delete it")
            source = Main(args.input)
            client = usb_debug.open_port(args.port)
            before = overruns(client)
            take = Take(folder)
            print(f"recording {source.name}", file=sys.stderr)
            why = record(client, source, take, args.seconds, lambda text: print(text, end="", file=sys.stderr, flush=True))
            print(file=sys.stderr)
            if why:
                print(f"video: {why}: ending there", file=sys.stderr)
            if not take.arrived:
                raise Failed("nothing was recorded")
            if not take.peak:
                print("video: the sound is silent (on macOS and Windows, check that programs may use the microphone)",
                      file=sys.stderr)
            if take.lost:
                print(f"video: the computer missed some sound {take.lost} times", file=sys.stderr)
            try:
                late = overruns(client) - before
                if late > 0:
                    print(f"video: the app was late with {late} blocks of sound: it is near the unit's limit", file=sys.stderr)
            except (RuntimeError, TimeoutError, ConnectionError, TypeError):
                pass                           # gone, or no count
        print(f"making {out} (Ctrl-C stops)", file=sys.stderr)
        seconds = render(folder, out, args.shape, args.scale, args.sync, yellow=args.yellow)
    except (Failed, RuntimeError, TimeoutError, ConnectionError, KeyboardInterrupt) as e:
        print(f"video: {e if str(e) else 'stopped'}", file=sys.stderr)
        if take and not take.arrived:     # the audio input didn't open
            shutil.rmtree(folder)
        elif take:
            print(f"video: the recording is in {folder}; make its video with --take {folder}", file=sys.stderr)
        return 1
    if take and not args.keep:
        shutil.rmtree(folder)
    print(f"wrote {out}: {seconds:.1f} s" + (f"; the take is in {folder}" if take and args.keep else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
