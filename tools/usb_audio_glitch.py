#!/usr/bin/env python3
"""USB audio both ways for a unit session, and the recording searched for glitches (Windows: sounddevice and numpy, on
the WASAPI device whose name has "Enaga"; never WDM-KS). Plays a 440 Hz sine at -12 dB to the unit and records what
the unit sends, 48 kHz, 2 channels, int16, for the seconds given, then reports as JSON:

- each channel's dominant frequency (FFT) and its RMS each second;
- glitches: samples where the second difference |x[n] - 2x[n-1] + x[n-2]| of either channel exceeds 8 times that
  channel's median absolute second difference over the recording, merged into events (within 48 samples of each
  other is one event), each with its time in seconds; a clean tone has none;
- runs of 48 or more frames of silence (both channels 0) after the first second.

    python usb_audio_glitch.py 360 --wav stress-usb.wav > stress-usb.json
    python usb_audio_glitch.py --analyse stress-usb.wav                    # a recording made before
"""
import argparse
import json
import sys
import wave

import numpy as np

RATE = 48000


def find_device():
    import sounddevice as sd
    apis = sd.query_hostapis()
    for i, d in enumerate(sd.query_devices()):
        api = apis[d["hostapi"]]["name"]
        if "Enaga" in d["name"] and "WASAPI" in api and d["max_input_channels"] >= 2 and d["max_output_channels"] >= 2:
            return i
    # in and out are usually separate WASAPI devices
    ins = [i for i, d in enumerate(sd.query_devices()) if "Enaga" in d["name"] and
           "WASAPI" in apis[d["hostapi"]]["name"] and d["max_input_channels"] >= 2]
    outs = [i for i, d in enumerate(sd.query_devices()) if "Enaga" in d["name"] and
            "WASAPI" in apis[d["hostapi"]]["name"] and d["max_output_channels"] >= 2]
    if ins and outs:
        return ins[0], outs[0]
    sys.exit("no WASAPI device with 'Enaga' in its name, 2 channels each way")


def record(seconds):
    import sounddevice as sd
    device = find_device()
    frames = int(seconds * RATE)
    t = np.arange(frames) / RATE
    tone = (0.25 * np.sin(2 * np.pi * 440 * t) * 32767).astype(np.int16)
    out = np.stack([tone, tone], axis=1)
    got = sd.playrec(out, samplerate=RATE, channels=2, dtype="int16", device=device, blocking=True)
    return np.asarray(got, dtype=np.int16)


def analyse(x):
    x = x.astype(np.float64)
    report = {"seconds": len(x) / RATE, "channels": []}
    events = []
    for c in range(x.shape[1]):
        ch = x[:, c]
        spectrum = np.abs(np.fft.rfft(ch * np.hanning(len(ch))))
        spectrum[0] = 0
        freq = float(np.argmax(spectrum) * RATE / len(ch))
        rms = [float(np.sqrt(np.mean(ch[s:s + RATE] ** 2)) / 32768) for s in range(0, len(ch) - RATE + 1, RATE)]
        d2 = np.abs(ch[2:] - 2 * ch[1:-1] + ch[:-2])
        median = float(np.median(d2))
        hits = np.nonzero(d2 > 8 * max(median, 1.0))[0] + 2
        events += hits.tolist()
        report["channels"].append({"frequency": round(freq, 1), "rms": [round(r, 4) for r in rms],
                                   "median_second_difference": median, "samples_over": int(len(hits))})
    merged = []
    for n in sorted(set(events)):
        if merged and n - merged[-1][1] <= 48:
            merged[-1][1] = n
        else:
            merged.append([n, n])
    report["glitches"] = [round(a / RATE, 4) for a, _ in merged]
    silent = np.all(x == 0, axis=1)
    runs, start = [], None
    for n in range(RATE, len(silent)):
        if silent[n] and start is None:
            start = n
        elif not silent[n] and start is not None:
            if n - start >= 48:
                runs.append([round(start / RATE, 4), n - start])
            start = None
    if start is not None and len(silent) - start >= 48:
        runs.append([round(start / RATE, 4), len(silent) - start])
    report["silent_runs"] = runs                        # [time in s, frames]
    return report


def read_wav(path):
    with wave.open(str(path), "rb") as w:
        assert w.getnchannels() == 2 and w.getsampwidth() == 2, "16-bit stereo only"
        return np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").reshape(-1, 2)


def write_wav(path, x):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(x.astype("<i2").tobytes())


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("seconds", nargs="?", type=float, default=360.0)
    p.add_argument("--wav", help="also keep the recording here")
    p.add_argument("--analyse", help="analyse this recording instead of making one")
    a = p.parse_args(argv)
    x = read_wav(a.analyse) if a.analyse else record(a.seconds)
    if a.wav and not a.analyse:
        write_wav(a.wav, x)
    print(json.dumps(analyse(x), indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
