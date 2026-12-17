#!/usr/bin/env python3
"""Talk to a unit's debug port over USB: Enaga's log as it happens, its state, the screen, words of memory, and
its keys, knobs and pads (docs/usb-debug.md is the guide). The debug port is the unit's second USB MIDI port ("Enaga Debug"; on
Windows' older MIDI stack "MIDIIN2 (Enaga SmplTrek)" and "MIDIOUT2 (...)"); the protocol is in
firmware/usb/usb_debug.c.

    python3 -B tools/usb_debug.py log                     # the log, until Ctrl-C (--out FILE keeps a copy)
    python3 -B tools/usb_debug.py status                  # NAME VALUE lines: version, app, audio, USB, SD ...
    python3 -B tools/usb_debug.py input                   # what is held on the unit itself: keys, pads, knob counts
    python3 -B tools/usb_debug.py screen shot.png         # the screen as shown last
    python3 -B tools/usb_debug.py peek 0xC0001000 4       # words of RAM, or USB0 wrapper / SYSCFG0 registers
    python3 -B tools/usb_debug.py peek usb_tx_lost --elf build/firmware/enaga.elf   # a firmware variable by name
    python3 -B tools/usb_debug.py press F1 POWER          # keys, held together then let go (POWER only with F1)
    python3 -B tools/usb_debug.py turn VALUE -3           # a knob (A-D, VALUE), by detents
    python3 -B tools/usb_debug.py pad 5 --velocity 90     # a pad pressed and let go
    python3 -B tools/usb_debug.py release                 # everything held from the computer let go
    python3 -B tools/usb_debug.py run APP.ENA             # an app sent from here and started from RAM
    python3 -B tools/usb_debug.py install APP.ENA SYNTH --run   # written to /ENAGA/APPS/SYNTH/APP.ENA (and started)
    python3 -B tools/usb_debug.py profile --app build/APP.ELF --seconds 5   # where the CPU spends its time, by function
    python3 -B tools/usb_debug.py push kick.wav /ENAGA/DATA/DRUMS/KITS/KICK.WAV   # a data file for an app
    python3 -B tools/usb_debug.py ports                   # the MIDI ports seen, to pick one with --port

Each input answers once a frame has been drawn after it, so a `screen` straight after shows its effect. Scripts
use Client (press, key, turn, pad, pressure, release, screen, status, log_lines ...) the same way. While input
from the computer is in use the unit shows a small square at the top right; pressing or turning anything on the
unit lets go of it, as does 5 s without any request (Client.wait keeps a hold going).

Needs python-rtmidi (pip install python-rtmidi), on Windows, macOS and Linux. The port is found by asking each
Enaga MIDI port in turn (debug-looking names first); --port NAME picks one (a part of its name). A HELLO that goes
to the MIDI port instead reaches the running app as a SysEx it will not recognise.
"""
import argparse
import struct
import sys
import time
import zlib
from pathlib import Path

HELLO, LOG, LOST, STATUS, SCREEN, PEEK, ERROR = 0, 1, 2, 3, 4, 5, 0x7F
KEY, TURN, PAD, PRESSURE, RELEASE = 6, 7, 8, 9, 10
APP_BEGIN, APP_DATA, APP_END = 11, 12, 13
PROFILE = 14
FILE_INFO, FILE_BEGIN, FILE_DATA, FILE_END = 15, 16, 17, 18
APPS = 19
SCREEN_CHANGED = 20
INPUT = 21
APP_BASE = 0xC0400000                          # ENAGA_APP_BASE: below it, Enaga; from it, the app
APP_HEADER, APP_CHUNK = 64, 256                # enaga_package_header_t's bytes; APP_DATA's most

# enaga_key (include/enaga/abi.h), and POWER as the debug port numbers it
KEYS = {"PUSH_A": 0, "PUSH_B": 1, "PUSH_C": 2, "PUSH_D": 3, "PUSH_VALUE": 4, "SELECT_LEFT": 8, "SELECT_RIGHT": 9,
        "OCTAVE_LEFT": 16, "UP": 17, "RIGHT": 18, "F1": 19, "F3": 20, "F7": 21, "F5": 22, "OK": 23, "LEFT": 24,
        "DOWN": 25, "F2": 26, "F4": 27, "F8": 28, "F6": 29, "CLR": 30, "OCTAVE_RIGHT": 31, "POWER": 48,
        **{f"STEP{n}": 31 + n for n in range(1, 17)}}
ENCODERS = {"A": 0, "B": 1, "C": 2, "D": 3, "VALUE": 4}
HEADER = bytes([0xF0, 0x7D, 0x45])
PEEK_MAX = 32                                  # words a PEEK may ask for (firmware/usb/usb_debug.c)


# ---- The protocol ----------------------------------------------------------------------------------------------

def request(command, data=b""):
    """A request as SysEx bytes."""
    return HEADER + bytes([command]) + bytes(data) + b"\xF7"


def number(value, count):
    """value in count bytes of 7 bits, lowest first."""
    return bytes((value >> (7 * i)) & 0x7F for i in range(count))


def pack8(data):
    """8-bit data as 7-bit bytes: each group of up to 7 bytes as a byte of their top bits, then their low 7 bits."""
    out = bytearray()
    for i in range(0, len(data), 7):
        group = data[i:i + 7]
        out.append(sum(((b >> 7) & 1) << k for k, b in enumerate(group)))
        out += bytes(b & 0x7F for b in group)
    return bytes(out)


def unnumber(data):
    return sum(b << (7 * i) for i, b in enumerate(data))


def decode(sysex):
    """(command, data) of one of the unit's messages, or None if it is not one."""
    sysex = bytes(sysex)
    if len(sysex) < 5 or not sysex.startswith(HEADER) or sysex[-1] != 0xF7:
        return None
    return sysex[3], sysex[4:-1]


class Client:
    """The debug port's requests and answers over a transport with send(sysex bytes) and receive(timeout_s) ->
    a list of whole SysEx messages (each bytes) from the port. `clock` gives the time in seconds that timeouts
    count in (the emulator's, in its tests)."""

    def __init__(self, transport, clock=time.monotonic):
        self.transport = transport
        self.clock = clock
        self.waiting = []                      # messages received but not yet asked for
        self.shown, self.shown_number = None, 0    # the last screen and its number on the unit, for screen()
        self.whole_screens = False             # the unit's Enaga is older than SCREEN_CHANGED

    def messages(self, timeout):
        """The next messages: those kept aside, then the port's (waiting up to timeout seconds if none were)."""
        out, self.waiting = self.waiting, []
        return out + [m for m in (decode(s) for s in self.transport.receive(0 if out else timeout)) if m]

    def ask(self, command, data=b""):
        self.transport.send(request(command, data))

    def answer(self, command, until, timeout=3.0):
        """Messages of `command` until until(messages) says the answer is whole. Raises on a 7F error answer,
        TimeoutError if it does not come."""
        got, others, end = [], [], self.clock() + timeout
        try:
            while self.clock() < end:
                for c, data in self.messages(0.05):     # others are kept aside, for later calls
                    if c == ERROR:
                        raise RuntimeError(f"the unit refused command {data[0]:02X}: "
                                           f"{data[1:].decode('ascii', 'replace')}")
                    if c == command:
                        got.append(data)
                    else:
                        others.append((c, data))
                if until(got):
                    return got
            raise TimeoutError(f"no complete answer to command {command:02X} ({len(got)} messages)")
        finally:
            self.waiting = others + self.waiting

    def hello(self, timeout=1.0):
        """"ENAGA <version> <protocol>". Also sets whole_screens by the protocol: SCREEN_CHANGED came with 10, and
        some development builds before it used its number for something else."""
        self.ask(HELLO)
        text = self.answer(HELLO, lambda got: got, timeout)[0].decode("ascii", "replace")
        self.heard(text)
        return text

    def heard(self, hello):
        """HELLO's answer, however it came: whether to ask for whole screens."""
        parts = hello.split()
        self.whole_screens = not (len(parts) > 2 and parts[2].isdigit() and int(parts[2]) >= 10)

    def status(self):
        self.ask(STATUS)
        lines = self.answer(STATUS, lambda got: got and got[-1] == b"")
        return [line.decode("ascii", "replace") for line in lines[:-1]]

    def screen(self, timeout=10.0):
        """128 rows of 128 greys (0-15). Only the rows that changed since the last call cross the cable."""
        if not self.whole_screens:
            since, self.shown_number = self.shown_number, 0      # none, unless this answer comes whole
            self.ask(SCREEN_CHANGED, bytes([since]))

            def whole(got):                    # ended by the screen's number; a late answer to another may come first
                return got and len(got[-1]) == 1 and (since or len(got) > 128)
            try:
                got = self.answer(SCREEN_CHANGED, whole, timeout)
            except RuntimeError as e:
                if "UNKNOWN" not in str(e):
                    raise
                self.whole_screens = True
            else:
                rows = {m[0]: list(m[1:]) for m in got if len(m) == 129}
                if not since and len(rows) < 128:
                    raise TimeoutError(f"a screen with {len(rows)} of its 128 rows")
                self.shown = [rows.get(y) or self.shown[y] for y in range(128)]
                self.shown_number = got[-1][0]
                return [list(row) for row in self.shown]
        self.ask(SCREEN)
        rows = self.answer(SCREEN, lambda got: len(got) >= 128, timeout)
        frame = [None] * 128
        for row in rows:
            frame[row[0]] = list(row[1:129])
        return frame

    def peek(self, address, words=1):
        """1-32 words from address."""
        if not 0 <= address <= 0xFFFFFFFF:
            raise ValueError(f"peek: address {address:#x} is not a 32-bit address")
        if not 1 <= words <= PEEK_MAX:
            raise ValueError(f"peek: 1 to {PEEK_MAX} words, not {words}")
        self.ask(PEEK, number(address, 5) + bytes([words]))
        data = self.answer(PEEK, lambda got: got)[0]
        if len(data) < 5 + 5 * words:
            raise RuntimeError(f"peek: the answer holds {max(0, (len(data) - 5) // 5)} of the {words} words asked for")
        return [unnumber(data[5 + 5 * i:10 + 5 * i]) for i in range(words)]

    def profile(self, op=2, interval_us=1013):
        """The PC sampler (firmware/kernel/profile.c): op 1 starts it afresh every interval_us (50-16383), 0 stops
        it, 2 asks. Returns {"running", "samples", "address", "capacity", "interval_us"}."""
        data = bytes([op]) + (number(interval_us, 2) if op == 1 else b"")
        self.ask(PROFILE, data)
        got = self.answer(PROFILE, lambda got: got)[0]
        return dict(running=bool(got[0]), samples=unnumber(got[1:6]), address=unnumber(got[6:11]),
                    capacity=unnumber(got[11:14]), interval_us=unnumber(got[14:17]))

    def profile_samples(self, seconds, interval_us=1013):
        """Samples for `seconds` (or until the buffer is full) and returns the interrupted addresses, read with PEEK."""
        self.profile(1, interval_us)
        end = self.clock() + seconds
        while self.clock() < end:
            self.wait(min(0.5, end - self.clock()))
            if not self.profile()["running"]:
                break                          # the buffer is full
        state = self.profile(0)
        out = []
        for at in range(0, state["samples"], PEEK_MAX):
            out += self.peek(state["address"] + 4 * at, min(PEEK_MAX, state["samples"] - at))
        return out

    def apps(self):
        """The apps installed: [{"folder", "name", "crc"}], crc the package header's payload CRC-32 as 8 hex
        digits (which build it is), or None if the folder holds no package. Debug protocol 9."""
        self.ask(APPS)
        lines = self.answer(APPS, lambda got: got and got[-1] == b"")
        found = []
        for line in lines[:-1]:
            crc, _, rest = line.decode("ascii", "replace").partition(" ")
            folder, _, name = rest.partition("/")
            found.append({"folder": folder, "name": name, "crc": None if crc == "-" else crc})
        return found

    def input(self):
        """What is held on the unit itself (not from here): {"keys": [names], "pads": [0-14], "knobs": {name: count}},
        each knob's count of detents in 14 bits, wrapping. Debug protocol 11."""
        self.ask(INPUT)
        data = self.answer(INPUT, lambda got: got)[0]
        keys = unnumber(data[0:4]) | unnumber(data[4:7]) << 28
        pads = unnumber(data[7:10])
        names = {n: name for name, n in KEYS.items()}
        return {"keys": [names.get(n, str(n)) for n in range(49) if keys >> n & 1],
                "pads": [n for n in range(15) if pads >> n & 1],
                "knobs": {name: unnumber(data[10 + 2 * i:12 + 2 * i]) for name, i in ENCODERS.items()}}

    def file_info(self, path):
        """Whether a file is on the card under /ENAGA/DATA/<folder>/, and its size: (True, size) or (False, 0)."""
        self.ask(FILE_INFO, path.encode("ascii"))       # 7-bit, as SysEx data must be
        data = self.answer(FILE_INFO, lambda got: got)[0]
        return bool(data[0]), unnumber(data[1:6])

    def send_file(self, data, path, progress=None):
        """A data file to /ENAGA/DATA/<folder>/...: written as /ENAGA/RECEIVE.NEW and renamed once its size
        and CRC are right. The running app stops first. progress(sent, total) is called as the bytes go."""
        data = bytes(data)
        self.ask(FILE_BEGIN, number(len(data), 5) + number(zlib.crc32(data) & 0xFFFFFFFF, 5) + path.encode("ascii"))
        self.answer(FILE_BEGIN, lambda got: got, timeout=10.0)    # the running app's stop() may take seconds
        offset = 0
        while offset < len(data):
            self.ask(FILE_DATA, number(offset, 5) + pack8(data[offset:offset + APP_CHUNK]))
            offset = unnumber(self.answer(FILE_DATA, lambda got: got)[0][:5])
            if progress:
                progress(offset, len(data))
        self.ask(FILE_END)
        self.answer(FILE_END, lambda got: got, timeout=10.0)

    def send_app(self, package, folder=None, run=True, progress=None, timeout=15.0):
        """An app package (APP.ENA's bytes) to the unit: installed as /ENAGA/APPS/<folder>/APP.ENA when a folder is
        given, started when run (from the card if installed, else from RAM). The running app stops first. With run,
        waits until STATUS shows the app running and returns its APP_STATUS; raises RuntimeError with the unit's
        reason when refused. progress(sent, total) is called as the bytes go."""
        package = bytes(package)
        if len(package) < APP_HEADER:
            raise ValueError("send_app: shorter than a package header")
        self.ask(APP_BEGIN, number(len(package), 5) + pack8(package[:APP_HEADER]))
        self.answer(APP_BEGIN, lambda got: got, timeout=10.0)      # the running app's stop() may take seconds
        offset = APP_HEADER
        while offset < len(package):
            chunk = package[offset:offset + APP_CHUNK]
            self.ask(APP_DATA, number(offset, 5) + pack8(chunk))
            offset = unnumber(self.answer(APP_DATA, lambda got: got)[0][:5])
            if progress:
                progress(offset, len(package))
        flags = (1 if folder else 0) | (2 if run else 0)
        self.ask(APP_END, bytes([flags]) + (folder or "").encode("ascii"))
        self.answer(APP_END, lambda got: got, timeout=30.0)        # writing the card
        if not run:
            return None
        name = package[40:64].split(b"\0")[0].decode("ascii", "replace")
        end = self.clock() + timeout
        while self.clock() < end:
            status = dict(line.split(" ", 1) for line in self.status() if " " in line)
            if status.get("APP_STATUS") == "APP RUNNING" and status.get("APP") == name:
                return status["APP_STATUS"]
            said = status.get("APP_STATUS", "")
            refused = said.startswith(("APP ", "BAD ", "NOT ")) and said not in ("APP RUNNING", "APP RECEIVED",
                                                                                "APP INSTALLED")
            if folder:                     # started from the card: refusals name its folder ("TONE NEEDS AN UPDATE")
                refused = refused or said == f"REINSTALL {folder}" or said.startswith(f"{folder} ")
            if refused:
                raise RuntimeError(f"send_app: {said}" + (f" ({status.get('CRASH', '-')})"
                                   if status.get("CRASH", "-") != "-" else ""))
            self.wait(0.2)
        raise TimeoutError(f"send_app: {name} not running after {timeout} s")

    # ---- Remote input: each call returns once the unit has drawn a frame after it ----

    def _input(self, command, data=b""):
        self.ask(command, data)
        self.answer(command, lambda got: got)

    def key(self, key, down):
        """A key (a KEYS name or its number) down or up."""
        self._input(KEY, bytes([key_number(key), 1 if down else 0]))

    def wait(self, seconds):
        """Wait, keeping what is held from here held: the unit lets go of remote input after 5 s without a
        request, so this asks HELLO each second. Messages that arrive meanwhile are kept for later calls."""
        end = self.clock() + seconds
        asked = self.clock()
        while self.clock() < end:
            got = self.transport.receive(min(end - self.clock(), 0.25))
            self.waiting += [m for m in (decode(s) for s in got) if m]
            if self.clock() - asked >= 1.0 and self.clock() < end:
                self.hello()
                asked = self.clock()

    def press(self, *keys, hold=0.0):
        """Keys pressed in order, held `hold` seconds (on the computer's clock), let go in reverse."""
        for k in keys:
            self.key(k, True)
        if hold:
            self.wait(hold)
        for k in reversed(keys):
            self.key(k, False)

    def turn(self, encoder, detents):
        """A knob (A-D, VALUE, or 0-4) turned by detents (-8192 to 8191)."""
        encoder = ENCODERS[encoder.upper()] if isinstance(encoder, str) else encoder
        if not -8192 <= detents <= 8191:
            raise ValueError(f"turn: -8192 to 8191 detents at a time, not {detents}")
        self._input(TURN, bytes([encoder]) + number(detents & 0x3FFF, 2))

    def pad(self, pad, velocity=100):
        """Pad 0-14 pressed with velocity 1-127, or let go with 0."""
        self._input(PAD, bytes([pad, velocity]))

    def pressure(self, pad, pressure):
        """Pressure 0-127 on a pad held with pad()."""
        self._input(PRESSURE, bytes([pad, pressure]))

    def release(self):
        """Every key and pad held from here let go; the unit's mark goes."""
        self._input(RELEASE)

    def drive(self, on):
        """USB DRIVE opened from wherever the unit is (a running app stops), or ended; nothing to do if it is so already.
        The unit ends it once the computer has written nothing for 2 s. For a SmplTrek, whose menu ends USB DRIVE,
        STOCK FIRMWARE, STATUS."""
        def latest(seconds, wanted=None):      # the last USB DRIVE line logged, waiting for one of `wanted`
            found, end = None, self.clock() + seconds
            while self.clock() < end:
                for _, text in self.log_lines(0.1):
                    if text.startswith("USB DRIVE ") or text == "USB UNPLUGGED":
                        found = text
                if wanted and found in wanted:
                    break
            return found
        self.log(True)                         # the unit sends the lines it kept first
        if (latest(0.5) == "USB DRIVE ON") == on:
            return
        if on:
            self.press("CLR")                  # out of any page, then of the menu: now closed, if an app runs
            self.press("CLR")
            if "APP_STATUS APP RUNNING" in self.status():
                self.press("F1", "POWER")
            self.turn(ENCODERS["VALUE"], 60)   # the menu's last line, STATUS
            self.turn(ENCODERS["VALUE"], -2)
        self.press("OK")
        self.release()
        if latest(5.0 if on else 60.0, ["USB DRIVE ON"] if on else ["USB DRIVE ENDED", "USB DRIVE EJECTED"]) is None:
            raise RuntimeError(f"USB DRIVE didn't {'open' if on else 'end'}: see the unit's screen (screen command)")

    def log(self, on=True):
        self.ask(1 if on else 2)

    def log_lines(self, timeout):
        """(sequence, text) for each log line that arrived; (None, "... n lines lost") for gaps."""
        out, others = [], []
        for c, data in self.messages(timeout):
            if c == LOG:
                out.append((unnumber(data[:3]), data[3:].decode("ascii", "replace")))
            elif c == LOST:
                out.append((None, f"... {unnumber(data[:3])} lines lost"))
            else:
                others.append((c, data))
        self.waiting = others + self.waiting
        return out


def key_number(key):
    if isinstance(key, int):
        if not 0 <= key <= 127:
            raise KeyError(f"{key}: not a key (numbers go up to 127)")
        return key
    name = key.upper()
    if name.isdigit():
        if int(name) > 127:
            raise KeyError(f"{key}: not a key (numbers go up to 127)")
        return int(name)
    if name not in KEYS:
        raise KeyError(f"{key}: not a key ({', '.join(KEYS)})")
    return KEYS[name]


# ---- USB MIDI event packets (for transports that see the raw stream: the emulator's) ---------------------------

def packets(cable, sysex):
    """SysEx bytes as USB MIDI event packets on a cable."""
    out = b""
    for i in range(0, len(sysex), 3):
        chunk = sysex[i:i + 3]
        cin = 4 + len(chunk) if chunk[-1] == 0xF7 else 4
        out += bytes([cable << 4 | cin]) + chunk + bytes(3 - len(chunk))
    return out


class Unpacker:
    """USB MIDI event packets in, whole SysEx messages per cable out."""
    SIZES = {4: 3, 5: 1, 6: 2, 7: 3}

    def __init__(self):
        self.partial = {}

    def feed(self, data):
        """{cable: [sysex, ...]} completed by these packets."""
        done = {}
        for i in range(0, len(data) - 3, 4):
            cable, cin = data[i] >> 4, data[i] & 15
            if cin not in self.SIZES:
                continue
            buffer = self.partial.setdefault(cable, bytearray())
            if data[i + 1] == 0xF0:            # a new SysEx: anything unfinished before it is dropped
                buffer.clear()
            buffer += data[i + 1:i + 1 + self.SIZES[cin]]
            if cin != 4:
                done.setdefault(cable, []).append(bytes(buffer))
                buffer.clear()
        return done


# ---- PNG and ELF, without other modules -------------------------------------------------------------------------

def png(frame):
    """A frame of greys 0-15 as an 8-bit greyscale PNG, each pixel 4 x 4."""
    rows = b"".join(b"\0" + bytes(17 * g for g in row for _ in range(4)) for row in frame for _ in range(4))
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    header = struct.pack(">IIBBBBB", 4 * len(frame[0]), 4 * len(frame), 8, 0, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


def elf_functions(path):
    """[(address, size, name)] of the functions in a 32-bit little-endian ELF, sorted; C++ names demangled when a
    c++filt is at hand."""
    data = Path(path).read_bytes()
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    sections = [struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize) for i in range(shnum)]
    found = []
    for s in sections:
        if s[1] != 2:                          # SHT_SYMTAB
            continue
        strings = sections[s[6]]
        for at in range(s[4], s[4] + s[5], 16):
            name_at, value, size, info = struct.unpack_from("<IIIB", data, at)
            if info & 0xF == 2:                # STT_FUNC
                end = data.index(b"\0", strings[4] + name_at)
                name = data[strings[4] + name_at:end].decode("ascii", "replace")
                if not name.startswith("$"):   # the TI compiler's local labels ($C$L80, $C$RL0), typed FUNC
                    found.append((value, size, name))
    found.sort()
    # A function with no size (the TI compiler's static ones, the DSP library's reverb_chunk) runs to the next.
    found = [(a, z or ((found[i + 1][0] if i + 1 < len(found) else a + 4) - a), n)
             for i, (a, z, n) in enumerate(found)]
    import shutil
    import subprocess
    tool = Path(__file__).resolve().parent / "tic6x" / "bin" / "tic6x-elf-c++filt"
    filt = str(tool) if tool.exists() else shutil.which("c++filt")
    if filt and found:
        names = subprocess.run([filt], input="\n".join(n for _, _, n in found), capture_output=True, text=True)
        if names.returncode == 0 and len(names.stdout.splitlines()) == len(found):
            found = [(a, z, n) for (a, z, _), n in zip(found, names.stdout.splitlines())]
    return found


def profile_table(samples, elves, top=25):
    """Samples counted by function: [(count, share, name)], most first. An address in no ELF given is "(Enaga)"
    below the app's base and "(app)" above it; the main loop asleep (its kernel_idle, in the firmware's ELF) is
    "(idle)"."""
    import bisect
    functions = sorted(f for elf in elves for f in elf_functions(elf))
    starts = [f[0] for f in functions]
    idle = set()
    for elf in elves:
        try:
            idle.add(elf_symbol(elf, "kernel_idle"))
        except KeyError:
            pass
    counts = {}
    for pc in samples:
        i = bisect.bisect_right(starts, pc) - 1
        if pc in idle:
            name = "(idle)"
        elif i >= 0 and pc < functions[i][0] + max(functions[i][1], 4):
            name = functions[i][2]
        else:
            name = "(Enaga)" if pc < APP_BASE else "(app)"
        counts[name] = counts.get(name, 0) + 1
    total = max(1, len(samples))
    return [(n, n / total, name) for name, n in sorted(counts.items(), key=lambda kv: -kv[1])][:top]


def elf_symbol(path, name):
    """The address of a symbol in a 32-bit little-endian ELF (the firmware's enaga.elf)."""
    data = Path(path).read_bytes()
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    sections = [struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize) for i in range(shnum)]
    for s in sections:
        if s[1] != 2:                          # SHT_SYMTAB
            continue
        strings = sections[s[6]]
        for at in range(s[4], s[4] + s[5], 16):
            name_at, value = struct.unpack_from("<II", data, at)
            end = data.index(b"\0", strings[4] + name_at)
            if data[strings[4] + name_at:end].decode() == name:
                return value
    raise KeyError(f"{name} is not in {path}")


# ---- The MIDI ports (python-rtmidi) ------------------------------------------------------------------------------

class RtMidiTransport:
    def __init__(self, midi_in, midi_out):
        self.midi_in, self.midi_out = midi_in, midi_out
        midi_in.ignore_types(sysex=False, timing=True, active_sense=True)
        self.buffer = bytearray()

    def send(self, sysex):
        try:
            self.midi_out.send_message(list(sysex))
        except Exception as e:                 # rtmidi's errors: the port went away (unplugged)
            raise ConnectionError(f"the debug port went away ({e})") from e

    def receive(self, timeout):
        out, end = [], time.monotonic() + timeout
        while True:
            message = self.midi_in.get_message()
            if message:
                data = bytes(message[0])
                if data[:1] == b"\xF0":
                    self.buffer = bytearray(data)
                else:
                    self.buffer += data         # some systems deliver a long SysEx in parts
                if self.buffer[:1] == b"\xF0" and self.buffer[-1:] == b"\xF7":
                    out.append(bytes(self.buffer))
                    self.buffer = bytearray()
                continue
            if out or time.monotonic() >= end:
                return out
            time.sleep(0.002)


def open_port(choice=None):
    try:
        import rtmidi
    except ImportError:
        sys.exit("usb_debug: needs python-rtmidi (pip install python-rtmidi)")
    probe_in, probe_out = rtmidi.MidiIn(), rtmidi.MidiOut()
    ins, outs = probe_in.get_ports(), probe_out.get_ports()
    def wanted(name):
        return choice.lower() in name.lower() if choice else "enaga" in name.lower()
    def debug_first(name):
        lowered = name.lower()
        return 0 if "debug" in lowered else 1 if "2" in lowered else 2
    candidates_in = sorted((i for i, n in enumerate(ins) if wanted(n)), key=lambda i: debug_first(ins[i]))
    candidates_out = sorted((i for i, n in enumerate(outs) if wanted(n)), key=lambda i: debug_first(outs[i]))
    if not candidates_in or not candidates_out:
        sys.exit("usb_debug: no Enaga MIDI port: is the unit connected? (ports: " + ", ".join(ins) + ")")
    for o in candidates_out:
        midi_out = rtmidi.MidiOut()
        midi_out.open_port(o)
        opened = []
        for i in candidates_in:
            midi_in = rtmidi.MidiIn()
            midi_in.open_port(i)
            opened.append((i, midi_in))
        clients = [(i, Client(RtMidiTransport(m, midi_out))) for i, m in opened]
        midi_out.send_message(list(request(HELLO)))
        end = time.monotonic() + 1.0
        while time.monotonic() < end:
            for i, client in clients:
                for c, data in client.messages(0.02):
                    if c == HELLO:
                        for j, m in opened:
                            if j != i:
                                m.close_port()
                        client.heard(data.decode("ascii", "replace"))
                        print(f"usb_debug: {data.decode('ascii', 'replace')} on {outs[o]} / {ins[i]}", file=sys.stderr)
                        return client
        for _, m in opened:
            m.close_port()
        midi_out.close_port()
    sys.exit("usb_debug: no Enaga port answered (is the firmware older than the debug port?)")


def list_ports():
    import rtmidi
    print("in: ", rtmidi.MidiIn().get_ports())
    print("out:", rtmidi.MidiOut().get_ports())


def follow_log(client, out=None, until=None):
    client.log(True)
    expected = None
    try:
        while until is None or time.monotonic() < until:
            for sequence, text in client.log_lines(0.2):
                if sequence is not None and expected is not None and sequence != expected:
                    text = f"... {sequence - expected} lines skipped\n{text}"
                expected = None if sequence is None else sequence + 1
                print(text, flush=True)
                if out:
                    out.write(text + "\n")
                    out.flush()
    except KeyboardInterrupt:
        pass
    finally:
        client.log(False)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", help="a part of the debug port's name")
    sub = ap.add_subparsers(dest="command", required=True)
    log = sub.add_parser("log", help="the log, until Ctrl-C")
    log.add_argument("--out", type=Path, help="also write the lines here")
    sub.add_parser("status", help="the unit's state, NAME VALUE lines")
    sub.add_parser("apps", help="the apps installed: folder, name and which build (the package's CRC)")
    sub.add_parser("input", help="what is held on the unit itself: keys, pads, and each knob's count")
    screen = sub.add_parser("screen", help="the screen as a PNG")
    screen.add_argument("png", type=Path)
    peek = sub.add_parser("peek", help="words of memory")
    peek.add_argument("address", help="an address (0x...) or, with --elf, a symbol")
    peek.add_argument("words", type=int, nargs="?", default=1)
    peek.add_argument("--elf", type=Path, help="the firmware's ELF, for symbols (build/firmware/enaga.elf)")
    press = sub.add_parser("press", help="keys held together, then let go")
    press.add_argument("keys", nargs="+", help=f"key names ({', '.join(KEYS)}) or numbers")
    press.add_argument("--hold", type=int, default=0, help="milliseconds to hold them")
    turn = sub.add_parser("turn", help="a knob, by detents")
    turn.add_argument("encoder", choices=list(ENCODERS), type=str.upper)
    turn.add_argument("detents", type=int)
    pad = sub.add_parser("pad", help="a pad pressed and let go")
    pad.add_argument("pad", type=int, choices=range(15), metavar="PAD", help="0-14")
    pad.add_argument("--velocity", type=int, default=100, choices=range(1, 128), metavar="1-127")
    pad.add_argument("--hold", type=int, default=0, help="milliseconds to hold it")
    drive = sub.add_parser("drive", help="the card as a drive on the computer (the running app stops), or back")
    drive.add_argument("state", choices=("on", "off"))
    sub.add_parser("release", help="everything held from the computer let go")
    sub.add_parser("ports", help="the MIDI ports seen")
    push = sub.add_parser("push", help="a data file to /ENAGA/DATA/<FOLDER>/... (the running app stops)")
    push.add_argument("local", type=Path)
    push.add_argument("path", help="where on the card: /ENAGA/DATA/<FOLDER>/...")
    prof = sub.add_parser("profile", help="sample where the CPU is and count by function")
    prof.add_argument("--seconds", type=float, default=5.0)
    prof.add_argument("--interval", type=int, default=1013, help="microseconds between samples (50-16383)")
    prof.add_argument("--app", type=Path, action="append", default=[], help="the app's app.elf, for its functions")
    prof.add_argument("--elf", type=Path, help="the firmware's enaga.elf, for Enaga's own functions")
    prof.add_argument("--top", type=int, default=25)
    run_app = sub.add_parser("run", help="send an app package (APP.ENA) and start it from RAM")
    run_app.add_argument("package", type=Path)
    inst = sub.add_parser("install", help="send an app package and write it to /ENAGA/APPS/<FOLDER>/APP.ENA")
    inst.add_argument("package", type=Path)
    inst.add_argument("folder", type=str.upper)
    inst.add_argument("--run", action="store_true", help="and start it")
    args = ap.parse_args(argv)
    if args.command == "ports":
        list_ports()
        return 0
    client = open_port(args.port)
    try:
        return run(client, args)
    # refused, no answer, unknown, out of range, unplugged
    except (RuntimeError, TimeoutError, KeyError, ValueError, ConnectionError) as e:
        print(f"usb_debug: {e.args[0] if isinstance(e, KeyError) and e.args else e}", file=sys.stderr)
        return 1


def run(client, args):
    if args.command == "log":
        out = args.out.open("a") if args.out else None
        try:
            follow_log(client, out)
        finally:
            if out:
                out.close()
    elif args.command == "status":
        print("\n".join(client.status()))
    elif args.command == "apps":
        for app in client.apps():
            print(f"{app['folder']:31} {app['crc'] or '-':8} {app['name']}")
    elif args.command == "input":
        held = client.input()
        print("KEYS", " ".join(held["keys"]) or "-")
        print("PADS", " ".join(map(str, held["pads"])) or "-")
        print("KNOBS", " ".join(f"{name} {count}" for name, count in held["knobs"].items()))
    elif args.command == "drive":
        client.drive(args.state == "on")
        print(f"USB DRIVE {args.state}")
    elif args.command == "screen":
        args.png.write_bytes(png(client.screen()))
        print(f"wrote {args.png}")
    elif args.command == "peek":
        if not args.address[:1].isdigit() and not args.elf:
            raise KeyError(f"{args.address}: a symbol needs --elf (the firmware's enaga.elf)")
        address = int(args.address, 0) if args.address[:1].isdigit() else elf_symbol(args.elf, args.address)
        for i, word in enumerate(client.peek(address, args.words)):
            print(f"{address + 4 * i:08X}  {word:08X}  {word}")
    elif args.command == "profile":
        samples = client.profile_samples(args.seconds, args.interval)
        elves = [*args.app, *([args.elf] if args.elf else [])]
        print(f"{len(samples)} samples, every {args.interval} us")
        for count, share, name in profile_table(samples, elves, args.top):
            print(f"{share * 100:6.1f} %  {count:6d}  {name}")
    elif args.command == "push":
        def shown(sent, total):
            print(f"\r{sent * 100 // max(1, total):3d} %", end="", file=sys.stderr, flush=True)
        client.send_file(args.local.read_bytes(), args.path, progress=shown)
        print(file=sys.stderr)
        print(f"wrote {args.path}")
    elif args.command in ("run", "install"):
        data = args.package.read_bytes()
        def shown(sent, total):
            print(f"\r{sent * 100 // total:3d} %", end="", file=sys.stderr, flush=True)
        result = client.send_app(data, folder=getattr(args, "folder", None),
                                 run=args.command == "run" or args.run, progress=shown)
        print(file=sys.stderr)
        print(result or ("installed" if args.command == "install" else "sent"))
    elif args.command in ("press", "turn", "pad", "release"):
        try:
            if args.command == "press":
                client.press(*args.keys, hold=args.hold / 1000)
            elif args.command == "turn":
                client.turn(args.encoder, args.detents)
            elif args.command == "pad":
                client.pad(args.pad, args.velocity)
                if args.hold:
                    client.wait(args.hold / 1000)
                client.pad(args.pad, 0)
        finally:
            try:
                client.release()               # nothing left held, and the unit's mark goes
            except ConnectionError:
                pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
