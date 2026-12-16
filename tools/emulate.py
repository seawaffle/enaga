#!/usr/bin/env python3
"""Run Enaga and an app on the SmplTrek emulator, with a private FAT card holding the app.

    ENAGA_EMULATOR=/path/to/emulator python3 -B tools/emulate.py examples/tone --key 32@300000000

Builds the firmware (firmware/build.py) and the app (tools/build_app.py), writes the package to
/ENAGA/APPS/<NAME>/APP.ENA on a FAT card image (4 MiB unless --card-mib says otherwise; --file adds more files,
long names included, as /SAMPLES/Kick long name.wav=kick.wav; the card is built by tools/card.py),
boots the firmware as the bootloader would leave it, plays the scripted keys, knob turns and power-off, and
reports Enaga's state, log, audio statistics and the captured output. The last frame (frame.png) and the audio
of the whole run (audio.wav: stereo, 48 kHz, 32-bit samples, the codec's words as captured) are saved under
build/emulate/, and with --get, files from the card afterwards. With --cache CYCLE it
counts data cache misses from that cycle on, as the unit's L1D and L2 would have them, and prints them by function
(build/emulate/cache.txt; docs/api.md, "The caches"). See README.md, "Testing without a unit", for the emulator.

Inputs are timed in cycles, or with @bBLOCK in audio blocks (key_at_block, turn_at_block): the app then gets each just
before that block whatever its audio() costs, and the report's inputs say the block each was delivered for.

In Python, `Emulation` does the same step by step: run(cycles), key(key, down), turn(encoder, detents),
power_off() (the app's stop() runs, as when the unit is switched off) and card_file(path). With keep_audio=True
it collects the audio as it runs (the emulator itself keeps only the last 0.68 s): `audio_wav()` gives it as a WAV.

The emulator compiles the code a run spends its time in, with the host's C++ compiler, and keeps it in its work folder
for later runs. Guest cycles and results are the same without it: ENAGA_COMPILED=0, or Emulation(compiled=False).
"""
import argparse
import importlib.util
import json
import os
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402

# The emulator has its own `build` module; load the firmware's by path under a distinct name.
_spec = importlib.util.spec_from_file_location("enaga_firmware_build", ENAGA / "firmware" / "build.py")
firmware_build = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(firmware_build)

WORK = paths.BUILD
MS = 372_000                               # cycles in a millisecond at 372 MHz
LOG_LINES = 32                             # firmware/include/kernel.h: the log lines Enaga keeps
# Each encoder's two quadrature pins (bank, pin): A-D, then VALUE. At rest both are high.
ENCODER_PINS = [((3, 14), (3, 15)), ((3, 12), (3, 10)), ((5, 2), (5, 0)), ((5, 5), (5, 4)), ((5, 7), (5, 8))]
POWER_PIN = (3, 0)                         # the POWER key, low while pressed
BLOCK_FRAMES = 64                          # include/enaga/abi.h: ENAGA_BLOCK_FRAMES
AUDIO_INTERRUPT = 8                        # firmware/include/kernel.h: IRQ_AUDIO, the audio block's interrupt
BLOCK_CYCLES = 496_000                     # an audio block at 372 MHz (1.33 ms)
COMPILE_CYCLES = 40_000_000                # the first compile round; the next each time the cycles have doubled
COMPILE_HEAT = 2000                        # how often code must have been entered to be compiled


_packages = {}                                # output folder: (app, name, cl6x or not) built there last, package
_compile_failed = False                       # the host couldn't compile guest code: not tried again in this process


def turn(emu, encoder, detents, phase_ms=3):
    """Turns encoder 0-4 (A-D, VALUE) by `detents` (negative: anticlockwise), each detent four pin phases
    `phase_ms` apart, so 12 ms a detent: a quick turn. Runs the emulator meanwhile."""
    (ba, pa), (bb, pb) = ENCODER_PINS[encoder]
    sequence = (2, 0, 1, 3) if detents > 0 else (1, 0, 2, 3)   # phase = pin A | pin B << 1; 3 is rest
    for _ in range(abs(detents)):
        for phase in sequence:
            emu.cpu.gpio_input(ba, pa, phase & 1)
            emu.cpu.gpio_input(bb, pb, phase >> 1 & 1)
            emu.run(phase_ms * MS)


def same_card_path(path, card_paths):
    """Whether `path` names one of `card_paths` on the card (FAT names ignore case)."""
    key = "/" + path.lstrip("/").casefold()
    return any("/" + p.lstrip("/").casefold() == key for p in card_paths)


class Emulation:
    """Enaga firmware + optional app card on the C++ emulator core."""

    # What the bootloader leaves in DDR that Enaga reads: its update file's name (BOOT 1.0.17 on a SmplTrek has
    # "SmplTrek.bin" at 0xC70A8BA0; firmware/kernel/device.c). None leaves DDR empty, as no known bootloader.
    BOOTLOADER_NAME_AT = 0xC70A8BA0

    def __init__(self, app_dir=None, name=None, card_files=None, bootloader_file="SmplTrek.bin", card_mib=4,
                 keep_audio=False, compiled=None):
        """compiled: whether hot guest code is compiled to host code (the results are the same); by default yes,
        unless ENAGA_COMPILED=0."""
        paths.use_emulator()
        from cpu import CPU
        import card
        self.firmware = firmware_build.build()
        self.names = self.firmware["symbols"]
        files = dict(card_files or {})
        self.app_elf = None
        if app_dir is not None:
            app_dir = Path(app_dir).resolve()           # "." has no name of its own
            name = (name or app_dir.name).upper()[:8]
            out = WORK / "apps" / app_dir.resolve().name
            key = (app_dir.resolve(), name, paths.ti_present())   # the DSP library's compiler changes the build
            if _packages.get(out, (None,))[0] != key:   # once per process, as the firmware (firmware/build.py),
                _packages[out] = (key, build_app.build(app_dir, out, name)["package"])   # unless the folder's
            package = _packages[out][1]            # files (app.elf, which tests read) are now another build's
            self.app_elf = out / "app.elf"
            local = WORK / "emulate" / f"{name}.ENA"
            local.parent.mkdir(parents=True, exist_ok=True)
            local.write_bytes(package)
            app_path = f"/ENAGA/APPS/{name}/APP.ENA"
            if same_card_path(app_path, files):
                raise ValueError(f"a card file collides with the app's {app_path}")
            files[app_path] = local
        image = None
        if files:
            image = card.make(WORK / "emulate" / "card.img", card_mib, "fat", files).read_bytes()
        self.cpu = CPU()
        self.compiled = os.environ.get("ENAGA_COMPILED") != "0" if compiled is None else compiled
        self.compile_at = COMPILE_CYCLES
        if self.compiled:
            self.cpu.blocks(True, heat=True)
        self.cpu.enable_board(profile=1)
        self.cpu.map(0xC0000000, 0x8000000, 7)
        entry = self.cpu.load_elf(self.firmware["elf"], map_allocations=False)
        if bootloader_file is not None:
            self.cpu.write(self.BOOTLOADER_NAME_AT, bootloader_file.encode() + b"\0")
        self.cpu.reset(entry, return_address=None)
        if image is not None:
            self.cpu.sd_load(image)
        for pins in ENCODER_PINS:                 # the encoders at rest
            for bank, pin in pins:
                self.cpu.gpio_input(bank, pin, True)
        self.inputs = []
        self.keep_audio = keep_audio
        self.audio = bytearray()                  # the codec's slot words since the start, when keep_audio
        self.audio_slot = None                    # the slot (0 left, 1 right) of the first word kept
        self.audio_seen = 0                       # words transmitted so far
        self.audio_lost = 0                       # words the emulator's ring dropped before they were collected

    def compile_hot(self):
        """Compiles the code that has run most, when a round is due (run() and run_to_block() call it as they go).
        The emulator interprets whatever isn't compiled, so a host that can't compile is only slower."""
        global _compile_failed
        if not self.compiled or _compile_failed:
            return
        cycles = self.cpu.state()["cycles"]
        if cycles < self.compile_at:
            return
        self.compile_at = 2 * cycles
        try:
            import blocks
            blocks.compile_blocks(self.cpu, COMPILE_HEAT)
        except Exception as error:                # no compiler, a failed build, a full disk
            _compile_failed = True
            print(f"emulate: guest code not compiled, so runs are slower: {error or type(error).__name__}",
                  file=sys.stderr)

    def drain_audio(self):
        """Collects the slot words transmitted since the last call (run() calls it every slice when keep_audio)."""
        data, slot, self.audio_seen, lost = self.cpu.audio_tail(self.audio_seen)
        self.audio_lost += lost
        if not data:
            return
        if self.audio_slot is None:
            self.audio_slot = slot
        elif slot != (self.audio_slot + len(self.audio) // 4) & 1:   # words lost: keep left and right in step
            data = data[4:]
        self.audio += data

    def audio_wav(self):
        """(wav bytes, info) of the audio collected with keep_audio, or (None, None) if there is none."""
        if not self.audio:
            return None, None
        from audio_capture import stereo_wav
        return stereo_wav(bytes(self.audio), self.audio_slot)

    def word(self, name, signed=False):
        value = int.from_bytes(self.cpu.read(self.names[name], 4), "little")
        return value - (1 << 32) if signed and value & 0x80000000 else value

    def text(self, name, size):
        return self.cpu.read(self.names[name], size).split(b"\0")[0].decode("ascii", "replace")

    def key(self, key, down):
        self.cpu.key_input(key, down)
        self.inputs.append(dict(cycles=self.cpu.state()["cycles"], block=self.word("audio_blocks"), key=key,
                                down=bool(down)))

    def run_to_block(self, block):
        """Runs to the entry of the audio interrupt that computes block `block - 1` (blocks counted from the audio
        engine's start, as audio_blocks): the main-loop pass that follows it comes before block `block` is computed,
        whatever the app's audio() costs, so an input set now reaches the app for block `block` (key_at_block,
        turn_at_block). Returns run()'s dict."""
        from cpu import CoreFault
        start, error = time.perf_counter(), None
        target = block - 1
        try:
            for _ in range(100):              # most of the way in slices (keep_audio drains between them); the
                ahead = target - self.word("audio_blocks") - 3   # blocks start only once the audio engine has
                if ahead <= 0:
                    break
                result = self.run(ahead * BLOCK_CYCLES)
                if result["error"]:
                    return result
            for _ in range(10):               # one interrupt entry at a time (the coarse run may end inside one)
                if self.word("audio_blocks") > target:
                    break
                state = self.cpu.run_until(2 * BLOCK_CYCLES, interrupt=AUDIO_INTERRUPT)
                if state["status"] not in ("stopped", "budget"):
                    raise RuntimeError(f"stopped: {state['status']} at {state['pc']:#010x}")
                self.compile_hot()
                if state["status"] == "stopped" and self.word("audio_blocks") == target:
                    break
            if self.keep_audio:
                self.drain_audio()
            if self.word("audio_blocks") != target:
                raise RuntimeError(f"audio block {block} not reached exactly (at {self.word('audio_blocks')})")
        except (CoreFault, RuntimeError) as fault:
            error = str(fault)
        return dict(error=error, host_seconds=time.perf_counter() - start, cycles=self.cpu.state()["cycles"])

    def key_at_block(self, block, key, down):
        """Presses (or releases) `key` for the app to get just before audio block `block` is computed: runs to the
        interrupt that computes block - 1 (run_to_block), sets the key, and has the firmware sample the keys at the
        main-loop pass after it.
        The unit samples its keys every 6 ms (firmware/hal/keys.c, as the original firmware), so a press timed in
        cycles reaches the app at the next sample, which falls in a different block in builds of different speeds;
        here the emulator moves keys.c's last sample time back (and, for a release, marks the keys as seen open once,
        which a release otherwise waits a second sample for). Test harness only: it writes those variables.

        The app gets it for `block` when the main loop is free as that interrupt comes; if a pass was under way then
        (a frame being drawn, every 50 ms), for the block after, as on the unit. The input's record (inputs) says which:
        `delivered_block`. Returns run_to_block's dict."""
        result = self.run_to_block(block)
        if result["error"]:
            return result
        before = self.cpu.read(self.names["last_keys"], 8)
        self.key(key, down)
        ms = self.word("ms_count")
        self.cpu.write(self.names["sampled_ms"], ((ms - 6) & 0xFFFFFFFF).to_bytes(4, "little"))
        if not down:
            self.cpu.write(self.names["open_once"], self.cpu.read(self.names["debounced"], 8))
        self.inputs[-1]["delivered_block"] = self.await_delivery(
            lambda: self.cpu.read(self.names["last_keys"], 8) != before)
        return result

    def turn_at_block(self, block, encoder, detents):
        """Turns encoder 0-4 (A-D, VALUE) by `detents` for the app to get in one on_encoder just before audio block
        `block`: run_to_block, then the detents added to the firmware's count for that encoder (encoders.c), which
        the next main-loop pass delivers (or the one after the block, as key_at_block says: `delivered_block`). Test
        harness only. Returns run_to_block's dict."""
        result = self.run_to_block(block)
        if result["error"]:
            return result
        at = self.names["encoder_count"] + 4 * encoder
        count = int.from_bytes(self.cpu.read(at, 4), "little", signed=True) + detents
        self.cpu.write(at, (count & 0xFFFFFFFF).to_bytes(4, "little"))
        last = self.names["encoder_last"] + 4 * encoder
        self.inputs.append(dict(cycles=self.cpu.state()["cycles"], block=self.word("audio_blocks"), encoder=encoder,
                                detents=detents))
        self.inputs[-1]["delivered_block"] = self.await_delivery(
            lambda: int.from_bytes(self.cpu.read(last, 4), "little", signed=True) == count)
        return result

    def await_delivery(self, delivered, slice_cycles=2000, limit_ms=60):
        """Runs in short slices until delivered() is true: the main loop has given the input to the app. Returns the
        audio block the app computes next (it sees the input from that block on), or None if it never came."""
        for _ in range(limit_ms * MS // slice_cycles):
            if delivered():
                return self.word("audio_blocks")
            if self.cpu.run(slice_cycles)["status"] != "budget":
                return None
        return None

    def turn(self, encoder, detents, phase_ms=3):
        """Encoder 0-4 (A-D, VALUE) turned by `detents`; see turn() above."""
        turn(self, encoder, detents, phase_ms)
        self.inputs.append(dict(cycles=self.cpu.state()["cycles"], block=self.word("audio_blocks"), encoder=encoder,
                                detents=detents))

    def power_off(self):
        """POWER held for 1.2 s, as when switching the unit off: Enaga calls the app's stop() (where apps save),
        shows BYE and switches off. Returns run()'s result; nothing runs after it."""
        self.cpu.gpio_input(*POWER_PIN, True)
        self.run(20 * MS)
        self.cpu.gpio_input(*POWER_PIN, False)
        self.inputs.append(dict(cycles=self.cpu.state()["cycles"], power_off=True))
        return self.run(1200 * MS)

    def card_file(self, path):
        """A file's bytes from the card as it is now (after power_off, say), or None if it is not there."""
        import card
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "card.img"
            image.write_bytes(self.cpu.sd_read())
            return card.get(image, path)

    def run(self, cycles, slice_cycles=1_000_000):
        from cpu import CoreFault
        end = self.cpu.state()["cycles"] + cycles
        start, error = time.perf_counter(), None
        try:
            while self.cpu.state()["cycles"] < end:
                state = self.cpu.run(min(slice_cycles, end - self.cpu.state()["cycles"]))
                if self.keep_audio:
                    self.drain_audio()
                if state["status"] != "budget":
                    error = f"stopped: {state['status']} at {state['pc']:#010x}"
                    break
                self.compile_hot()
        except CoreFault as fault:
            error = str(fault)
        return dict(error=error, host_seconds=time.perf_counter() - start, cycles=self.cpu.state()["cycles"])

    def cache_start(self):
        """Starts the emulator's data cache model (empty caches, empty counts): from here on it counts the hits and
        misses of every load and store, as the C6748's L1D and L2 would have them. It charges no cycles, so loads
        stay as they were; the run is slower."""
        self.cpu.cache_model()
        self.cache_blocks = self.word("audio_blocks")

    def cache_counts(self):
        """The counts since cache_start, per audio frame: {"frames": n, "total": {...}, "functions": {name: {...}}},
        each a dict of the model's counts (loads, stores, l1d_load_misses, l1d_store_misses, l2_load_misses,
        l2_store_misses, l2_writebacks, uncached). A function is the one whose code made the access, inlined callees
        included; Enaga's own functions are among them (audio_isr and the like)."""
        import cache_report
        stats = self.cpu.cache_model_stats()
        frames = max(1, (self.word("audio_blocks") - self.cache_blocks) * BLOCK_FRAMES)
        functions = cache_report.by_function(stats["rows"], self.cache_symbols())
        per = lambda counts: {key: value / frames for key, value in counts.items()}
        return dict(frames=frames, total=per(stats["total"]), functions={n: per(c) for n, c in functions.items()})

    def cache_text(self, top=20):
        """cache_counts as a table, the functions with the most L2 misses first."""
        import cache_report
        stats = self.cpu.cache_model_stats()
        frames = max(1, (self.word("audio_blocks") - self.cache_blocks) * BLOCK_FRAMES)
        return cache_report.text(stats, self.cache_symbols(), per=frames, unit="audio frame", top=top)

    def cache_symbols(self):
        import cache_report
        nm = paths.tool("nm")
        table = cache_report.symbols(self.firmware["elf"], nm)
        if self.app_elf:
            table += cache_report.symbols(self.app_elf, nm)
        return table

    def log(self):
        count = self.word("log_count")
        lines = self.cpu.read(self.names["log_lines"], LOG_LINES * 40)
        first = max(0, count - 16)                # the last 16, as the tests have always compared
        return [lines[(i % LOG_LINES) * 40:(i % LOG_LINES) * 40 + 40].split(b"\0")[0].decode("ascii", "replace")
                for i in range(first, count)]

    def report(self):
        raw_audio, audio = self.cpu.audio_output()
        frame, oled = self.cpu.oled_frame()
        return dict(state=self.cpu.state(), app_status=self.text("app_status", 32), app_name=self.text("app_name", 24),
                    crash_reason=self.text("crash_reason", 48), app_running=bool(self.word("app_current")),
                    log=self.log(), audio_status=self.word("audio_status", signed=True),
                    audio_codec_errors=self.word("audio_codec_errors"), audio_blocks=self.word("audio_blocks"),
                    audio_overruns=self.word("audio_overruns"), audio_cycles_last=self.word("audio_cycles_last"),
                    audio_cycles_peak=self.word("audio_cycles_peak"), interrupts=self.cpu.lib.c6_interrupt_count(self.cpu.handle),
                    capture=audio, oled=oled, inputs=self.inputs)

    def close(self): self.cpu.close()
    def __enter__(self): return self
    def __exit__(self, *_): self.close()



class EmulatorTransport:
    """The debug port (tools/usb_debug.py's transport) through the emulator's USB host: the MIDI endpoints 0x01 and
    0x81, cable 1; what arrives on cable 0 is kept in `midi`. Time passes only in run_ms and while receive waits."""

    def __init__(self, emu):
        import usb_debug
        self.emu = emu
        self.unpacker = usb_debug.Unpacker()
        self.midi = b""                        # cable 0's packets, as they came
        self.emulated_ms = 0
        self.packet = 512 if emu.cpu.usb_state()["speed"] == "high" else 64   # a packet at a time

    def clock(self):
        return self.emulated_ms / 1000

    def run_ms(self, ms):
        assert self.emu.run(int(ms * MS))["error"] is None
        self.emulated_ms += ms

    def send(self, sysex):
        import usb_debug
        result = self.emu.cpu.usb_out(0x01, usb_debug.packets(1, sysex))
        assert result["status"] == "ok", result

    def receive(self, timeout):
        out, waited = [], 0.0
        while True:
            data = b""
            while True:
                r = self.emu.cpu.usb_in(0x81, self.packet, timeout_ms=1)
                if r["status"] != "ok" or not r["data"]:
                    break
                data += bytes(r["data"])
            for i in range(0, len(data), 4):
                if data[i] >> 4 == 0:
                    self.midi += data[i:i + 4]
            out += self.unpacker.feed(data).get(1, [])
            if out or waited >= timeout:
                return out
            self.run_ms(5)
            waited += 0.005



def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("app_dir", type=Path, nargs="?")
    ap.add_argument("--cycles", type=int, default=400_000_000)
    ap.add_argument("--key", action="append", default=[],
                    help="KEY@CYCLE press (released 20 M cycles later), or KEY@bBLOCK at an audio block (released 15 "
                         "blocks later): the same block whatever audio() costs")
    ap.add_argument("--turn", action="append", default=[],
                    help="ENCODER:DETENTS@CYCLE (or @bBLOCK): encoder 0-4 (A-D, VALUE), detents negative anticlockwise")
    ap.add_argument("--power-off", type=lambda v: int(v, 0), metavar="CYCLE",
                    help="hold POWER at CYCLE: the app's stop() runs and the unit switches off (the run ends there)")
    ap.add_argument("--card-mib", type=int, default=4, help="card size: a power of two, 2-1024 MiB")
    ap.add_argument("--file", action="append", default=[], metavar="CARD_PATH=LOCAL",
                    help='put a local file on the card, as "/SAMPLES/Kick long name.wav=kick.wav" (can be repeated)')
    ap.add_argument("--get", action="append", default=[], metavar="CARD_PATH",
                    help="after the run, save this file from the card under build/emulate/card/")
    ap.add_argument("--cache", type=lambda v: int(v, 0), metavar="CYCLE",
                    help="from CYCLE, count data cache misses as the unit's L1D and L2 would have them, and print them "
                         "per audio frame by function (build/emulate/cache.txt). Slower from there on",)
    args = ap.parse_args(argv)
    events, blocks = [], []                   # timed in cycles; timed in audio blocks
    for item in args.key:
        key, at = item.split("@")
        if at.startswith("b"):
            blocks += [(int(at[1:], 0), "key", (int(key, 0), True)), (int(at[1:], 0) + 15, "key", (int(key, 0), False))]
        else:
            events += [(int(at, 0), "key", (int(key, 0), True)), (int(at, 0) + 20_000_000, "key", (int(key, 0), False))]
    for item in args.turn:
        what, at = item.split("@")
        encoder, detents = what.split(":")
        (blocks if at.startswith("b") else events).append(
            (int(at[1:] if at.startswith("b") else at, 0), "turn", (int(encoder), int(detents))))
    if events and blocks:
        print("emulate: time the inputs in cycles or in blocks (@b), not both", file=sys.stderr)
        return 2
    if args.power_off is not None:
        events.append((args.power_off, "power_off", ()))
    if args.cache is not None:
        events.append((args.cache, "cache", ()))
    import card
    try:
        files = card.file_args(args.file)
        emu = Emulation(args.app_dir, card_files=files, card_mib=args.card_mib, keep_audio=True)
    except card.CardFull as error:
        print(f"emulate: {error}; use a larger --card-mib", file=sys.stderr)
        return 2
    except (ValueError, FileNotFoundError) as error:
        print(f"emulate: {error}", file=sys.stderr)
        return 2
    out = WORK / "emulate"
    with emu:
        now = 0
        result = None
        for block, kind, data in sorted(blocks, key=lambda e: e[0]):   # each input just before its audio block
            result = emu.key_at_block(block, *data) if kind == "key" else emu.turn_at_block(block, *data)
            if result["error"]:
                break
        now = emu.cpu.state()["cycles"]
        timed = [] if result and result["error"] else sorted(events, key=lambda e: e[0]) + [(max(args.cycles, now), None, ())]
        for at, kind, data in timed:
            if at > now:
                result = emu.run(at - now)
                now = at
                if result["error"]:
                    break
            if kind == "cache":
                emu.cache_start()
            elif kind == "key":
                emu.key(*data)
            elif kind == "turn":
                emu.turn(*data)
                now = emu.cpu.state()["cycles"]
            elif kind == "power_off":
                result = emu.power_off()
                break
        report = {**emu.report(), "run": result}
        out.mkdir(parents=True, exist_ok=True)
        frame, oled = emu.cpu.oled_frame()
        if oled["complete_frames"]:
            from display import png
            (out / "frame.png").write_bytes(png(frame))
        wav, wav_info = emu.audio_wav()
        if wav:
            (out / "audio.wav").write_bytes(wav)
            report["audio_file"] = dict(frames=wav_info["frames"], seconds=round(wav_info["frames"] / 48000, 3),
                                        lost_words=emu.audio_lost)
        for path in args.get:
            data = emu.card_file(path)
            local = out / "card" / path.lstrip("/")
            local.parent.mkdir(parents=True, exist_ok=True)
            if data is None:
                print(f"{path}: not on the card")
            else:
                local.write_bytes(data)
                print(f"{path}: {len(data)} bytes, saved as {local}")
        if args.cache is not None:
            table = emu.cache_text()
            (out / "cache.txt").write_text(table + "\n")
            print(table)
        (out / "result.json").write_text(json.dumps(report, indent=2, sort_keys=True, default=str) + "\n")
        print(json.dumps({k: report[k] for k in ("app_status", "app_name", "crash_reason", "audio_status", "audio_blocks",
                                                 "audio_overruns", "audio_cycles_peak", "interrupts", "log", "audio_file") if k in report}, indent=1))
        print(f"run: {result}; report {out / 'result.json'}")
        return 1 if result and result["error"] else 0


if __name__ == "__main__":
    sys.exit(main())
