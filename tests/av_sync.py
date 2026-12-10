#!/usr/bin/env python3
"""How far a recording's picture is from its sound, from a take of tests/apps/avsync (tools/video.py --keep):

    python3 -B tests/av_sync.py sync.take

Prints each flash's first frame after its click, in ms, whether the clicks are evenly spaced (no sound lost), the median
and whether it drifts. A frame is drawn up to 50 ms after the click
and fetched up to a screen's time later still; enaga video's --sync of minus the median puts them together."""
import array
import statistics
import sys
import wave
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import video  # noqa: E402


def clicks(pcm, rate=video.RATE):
    """Where each click starts, in seconds (the left channel over a tenth of full scale after 0.5 s without)."""
    out, quiet = [], rate
    for i, v in enumerate(pcm[::2]):
        if abs(v) > 3276:
            if quiet > rate // 2:
                out.append(i / rate)
            quiet = 0
        else:
            quiet += 1
    return out


def flashes(frames):
    """When the screen turned white, in seconds (its bottom right corner)."""
    lit = [(at, packed[-1] >> 4 > 7) for at, packed in frames]
    return [b[0] for a, b in zip(lit, lit[1:]) if b[1] and not a[1]]


def sound(folder):
    with wave.open(str(folder / "sound.wav")) as w:
        return clicks(array.array("h", w.readframes(w.getnframes())))


def uneven(heard, every=48960):
    """The samples lost (negative) or added between each two clicks that aren't `every` apart."""
    return [d for d in (round((b - a) * video.RATE) - every for a, b in zip(heard, heard[1:])) if d]


def differences(folder):
    """Each flash's ms after the click nearest to it."""
    heard, seen = sound(folder), flashes(video.load(folder)[1])
    return [1000 * min((f - c for c in heard), key=abs) for f in seen] if heard else []


def main():
    got = differences(Path(sys.argv[1]))
    if not got:
        sys.exit("av_sync: no clicks or no flashes in this take")
    print(" ".join(f"{d:.0f}" for d in got))
    lost = uneven(sound(Path(sys.argv[1])))
    print(f"sound: {'whole' if not lost else f'{len(lost)} gaps, in samples: {lost[:20]}'}")
    print(f"{len(got)} flashes: median {statistics.median(got):.1f} ms after the click, {min(got):.1f} to {max(got):.1f}")
    part = max(1, len(got) // 4)
    print(f"drift: the first quarter's median {statistics.median(got[:part]):.1f}, the last's {statistics.median(got[-part:]):.1f}")


if __name__ == "__main__":
    main()
