"""USB audio (E5 step 4) on the emulator's isochronous streams, at full speed (USB Audio Class 1.0, a packet every
1 ms) and at high speed (UAC2, a packet every 125 us microframe; docs/design.md "UAC2"): the descriptors beside MIDI
and the drive, the computer's audio as the app's input (ENAGA_INPUT_USB), the app's output to the computer, a computer clock
that runs fast or slow against the codec, stopping the streams and unplugging.

The host streams as a computer does, without gaps: IN tokens are asked for well ahead (wait=False) and a few OUT
packets are kept queued beyond what has been played, then the guest runs and the IN packets are collected. (Asking
the emulator for a set number of frames and stopping there would leave a frame with no packet and no token at each
stop, which looks like a 2000 ppm clock.)

The app is tests/apps/input, which plays its input to its output: STEP 10 chooses the USB input, so what the computer
sends comes back to it. The right channel carries a counter, which shows dropped, repeated or reordered frames.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_usb_audio
"""
import math
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

BOOT = 300_000_000
MS = 372_000
STEP10, STEP11 = 32 + 9, 32 + 10
EP_OUT, EP_IN, EP_ALL = 0x03, 0x83, 0x84


def packets(start, sizes):
    """One packet per entry of `sizes` (frames): a 1 kHz sine at -12 dB left, a counter right."""
    out, n = [], start
    for size in sizes:
        out.append(b"".join(struct.pack("<hh", int(8192 * math.sin(2 * math.pi * 1000 * (n + i) / 48000)),
                                        (n + i) % 30000 + 1) for i in range(size)))
        n += size
    return out, n


def frames(rows, stride=4):
    """Main's (left, right) of each frame; a frame to the computer is `stride` bytes (36 at high speed: 18 channels)."""
    data = b"".join(bytes(r["data"]) for r in rows)
    return [struct.unpack_from("<hh", data, i) for i in range(0, len(data) - stride + 1, stride)]


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class UsbAudio(unittest.TestCase):
    N, PER_MS = 48, 1                            # frames a packet, packets a millisecond
    ITF_OUT, ITF_IN = 2, 3
    IN_FRAME = 4                                 # bytes a frame to the computer: Main
    ALT_IN = 1                                   # the IN interface's alternate setting that streams
    EP = EP_IN                                   # its endpoint
    LOG = "IN"                                   # its name in the log
    SETTINGS = "USB SPEED=FULL\n"               # SETTINGS.TXT on the card (HIGH is the default)

    def setUp(self):
        from emulate import Emulation
        files = {}
        if self.SETTINGS:
            folder = tempfile.TemporaryDirectory()
            self.addCleanup(folder.cleanup)
            files["/ENAGA/SETTINGS.TXT"] = Path(folder.name) / "SETTINGS.TXT"
            files["/ENAGA/SETTINGS.TXT"].write_text(self.SETTINGS)
        self.emu = Emulation(HERE / "apps" / "input", card_files=files)
        self.addCleanup(self.emu.close)
        self.assertIsNone(self.emu.run(BOOT)["error"])
        self.emu.cpu.usb_attach()
        self.enumeration = self.emu.cpu.usb_enumerate()
        self.sent = 0

    def ms(self, ms):
        """Steady packets for `ms` milliseconds."""
        return [self.N] * (ms * self.PER_MS)

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def usb_input(self):
        self.emu.key(STEP10, True)
        self.run_ms(20)
        self.emu.key(STEP10, False)
        self.run_ms(20)
        self.assertEqual(self.emu.report()["log"][-1], "I0")

    def start(self, out=True, into=True):
        if out:
            self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_OUT, 1)["status"], "ok")
            out_packets, self.sent = packets(self.sent, self.ms(4))        # kept in hand: the host never runs dry
            self.emu.cpu.usb_iso_stream_out(EP_OUT, out_packets)
        if into:
            self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_IN, self.ALT_IN)["status"], "ok")
            self.emu.cpu.usb_iso_stream_in(self.EP, 100_000 * self.PER_MS, wait=False)   # a token every (micro)frame

    def stream(self, sizes):
        """Queue one OUT packet per entry of `sizes` and run that many frames; the IN rows meanwhile."""
        if sizes:
            out, self.sent = packets(self.sent, sizes)
            self.emu.cpu.usb_iso_stream_out(EP_OUT, out)
        self.run_ms(len(sizes) / self.PER_MS)
        return self.emu.cpu.usb_iso_collect(self.EP)

    def listen(self, ms):                        # IN only
        self.run_ms(ms)
        return self.emu.cpu.usb_iso_collect(self.EP)

    def counter_steps(self, rows):
        right = [f[1] for f in frames(rows, self.IN_FRAME) if f[1]]
        steps = [(b - a) % 30000 for a, b in zip(right, right[1:])]
        return {s: steps.count(s) for s in set(steps)}

    def word(self, name):
        return self.emu.word(name)

    def test_descriptors(self):
        eps = [(e["address"], e["type"], e["max_packet"], e["alternate"]) for e in self.enumeration["endpoints"]]
        self.assertIn((EP_OUT, "isochronous", 196, 1), eps)
        self.assertIn((EP_IN, "isochronous", 196, 1), eps)
        config = self.enumeration["configuration"]
        self.assertEqual(config[4], 5)                                          # five interfaces
        self.assertIn(bytes([11, 0x24, 0x01, 0x00, 0x01]), config)              # UAC 1.0 header
        self.assertIn(bytes([11, 0x24, 0x02, 1, 2, 2, 16, 1, 0x80, 0xBB, 0x00]), config)   # PCM 2 x 16 bit, 48 kHz
        self.assertIn(bytes([9, 5, EP_OUT, 0x09]), config)                      # isochronous, adaptive
        self.assertIn(bytes([9, 5, EP_IN, 0x05]), config)                       # isochronous, asynchronous
        self.assertIn(bytes([9, 4, 4, 0, 2, 8, 6, 0x50]), config)               # the drive is interface 4

    def test_sampling_rate_requests(self):
        # What computers send as a stream starts (UAC1 5.2.3.2.3.1): the endpoint's sampling frequency, 3 bytes.
        rate = (48000).to_bytes(3, "little")
        for ep in (EP_OUT, EP_IN):
            self.assertEqual(self.emu.cpu.usb_control((0x22, 0x01, 0x0100, ep), rate)["status"], "ok")   # SET_CUR
            for request in (0x81, 0x82, 0x83):                                  # GET_CUR, GET_MIN, GET_MAX
                result = self.emu.cpu.usb_control((0xA2, request, 0x0100, ep), 3)
                self.assertEqual((result["status"], bytes(result["data"])), ("ok", rate), hex(request))
        self.assertEqual(self.emu.cpu.usb_control((0x22, 0x01, 0x0100, EP_OUT),
                                                  (44100).to_bytes(3, "little"))["status"], "ok")   # taken, but
        self.assertIn("USB REQ 22 01 0100 0003", self.emu.report()["log"])     # logged: 48 kHz is the only rate
        self.assertEqual(self.emu.cpu.usb_control((0x22, 0x01, 0x0200, EP_OUT), b"\0")["status"], "stall")  # pitch
        self.assertIn("USB REQ 22 01 0200 0003", self.emu.report()["log"])  # what is refused, logged
        self.usb_input()                                                        # and streams still start
        self.start()
        rows = self.stream(self.ms(300))
        self.assertGreater(sum(1 for r in rows if r["status"] == "data"), 290)

    def test_the_computers_audio_comes_back_through_the_app(self):
        self.usb_input()
        self.start()
        self.assertEqual(self.emu.report()["log"][-2:], ["USB AUDIO OUT ON", f"USB AUDIO {self.LOG} ON"])
        self.stream(self.ms(2000))                                                # 2 s to settle
        before = self.emu.cpu.usb_state()
        rows = self.stream(self.ms(1000))
        self.assertEqual({r["status"] for r in rows}, {"data"})
        self.assertEqual({len(r["data"]) for r in rows}, {self.IN_FRAME * self.N})         # nominal packets: clocks agree
        steps = self.counter_steps(rows)
        self.assertGreater(steps.get(1, 0), 0.999 * sum(steps.values()), steps)   # in order, none lost
        left = [f[0] / 32768 for f in frames(rows, self.IN_FRAME)]
        rms = math.sqrt(sum(v * v for v in left) / len(left))
        self.assertAlmostEqual(rms, 0.25 / math.sqrt(2), delta=0.005)           # the sine, at its level
        ratio = struct.unpack("<f", self.emu.cpu.read(self.emu.names["usb_audio_out_ratio"], 4))[0]
        self.assertAlmostEqual(ratio, 1.0, delta=0.0002)
        for name in ("usb_audio_out_overruns", "usb_audio_out_underruns", "usb_audio_in_late", "usb_audio_in_underruns"):
            self.assertEqual(self.word(name), 0, name)
        s = self.emu.cpu.usb_state()                                            # (at high speed the token right
        self.assertEqual([s[k] - before[k] for k in ("iso_errors", "iso_overruns", "iso_underruns")], [0, 0, 0])
        # after SET_INTERFACE finds no packet yet: the first SOF loads one)

    def test_a_computer_clock_fast_or_slow(self):
        self.usb_input()
        self.start()
        for extra, sign in ((self.N + 1, 1), (self.N - 1, -1)):                # +-1 frame in 960: about 1000 ppm
            every = 960 // self.N
            sizes = [extra if i % every == 0 else self.N for i in range(4000 * self.PER_MS)]
            self.stream(sizes)
            rows = self.stream(sizes[:1000 * self.PER_MS])
            ratio = struct.unpack("<f", self.emu.cpu.read(self.emu.names["usb_audio_out_ratio"], 4))[0]
            self.assertAlmostEqual(ratio, 1 + sign * 1 / 960, delta=0.0003)    # the read follows the computer
            steps = self.counter_steps(rows)
            self.assertGreater(steps.get(1, 0), 0.99 * sum(steps.values()), steps)
        self.assertEqual((self.word("usb_audio_out_overruns"), self.word("usb_audio_out_underruns")), (0, 0))

    def test_a_heavy_callback_does_not_cost_packets(self):
        self.usb_input()
        self.emu.key(STEP11, True)                                              # the callback takes ~86% of a block,
        self.run_ms(20)                                                         # holding off the USB interrupt
        self.emu.key(STEP11, False)
        self.start()
        self.stream(self.ms(1000))
        late = self.word("usb_audio_in_late")                                   # a start-up token may find none yet
        rows = self.stream(self.ms(1000))
        self.assertEqual(self.emu.word("audio_overruns"), 0)
        self.assertEqual(({r["status"] for r in rows}, {len(r["data"]) for r in rows}), ({"data"}, {self.IN_FRAME * self.N}))
        steps = self.counter_steps(rows)
        self.assertGreater(steps.get(1, 0), 0.999 * sum(steps.values()), steps)
        self.assertEqual((self.word("usb_audio_in_late") - late, self.word("usb_audio_out_overruns")), (0, 0))

    def test_the_output_goes_to_the_computer_without_the_usb_input(self):
        self.start(out=False)                                                   # input stays the line: silence
        rows = self.listen(200)
        self.assertGreaterEqual(sum(1 for r in rows if r["status"] == "data"), 198 * self.PER_MS)
        self.assertEqual({len(r["data"]) for r in rows[5 * self.PER_MS:]}, {self.IN_FRAME * self.N})
        self.assertFalse(any(any(f) for f in frames(rows, self.IN_FRAME)))
        self.assertGreaterEqual(self.word("usb_audio_in_packets"), 200 * self.PER_MS)

    def test_audio_nobody_reads_does_not_pile_up(self):
        """The computer plays to the unit while the app's input is the line: no overruns (every packet counted one
        on the unit), and choosing USB input then gives the computer's audio at once, with none lost."""
        self.start()
        self.stream(self.ms(1500))
        self.assertEqual(self.word("usb_audio_out_overruns"), 0)
        self.emu.key(STEP10, True)                                              # USB input, with packets flowing
        self.stream(self.ms(20))
        self.emu.key(STEP10, False)
        self.stream(self.ms(480))
        self.assertEqual(self.emu.report()["log"][-1], "I0")
        rows = self.stream(self.ms(500))
        steps = self.counter_steps(rows)
        self.assertGreater(steps.get(1, 0), 0.999 * sum(steps.values()), steps)
        self.assertEqual((self.word("usb_audio_out_overruns"), self.word("usb_audio_out_underruns")), (0, 0))

    def test_stopping_the_stream_silences_the_input(self):
        self.usb_input()
        self.start()
        self.stream(self.ms(500))
        self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_OUT, 0)["status"], "ok")
        self.assertIn("USB AUDIO OUT OFF", self.emu.report()["log"])
        rows = self.listen(200)
        self.assertFalse(any(any(f) for f in frames(rows[20 * self.PER_MS:], self.IN_FRAME)))                 # once the ring has played out
        self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_IN, 0)["status"], "ok")
        before = self.word("usb_audio_in_packets")
        self.run_ms(50)
        self.assertEqual(self.word("usb_audio_in_packets"), before)             # nothing loaded once stopped

    def test_the_end_of_a_recording_logs_its_counts(self):
        self.usb_input()
        self.start()
        self.stream(self.ms(500))
        self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_IN, 0)["status"], "ok")
        self.assertEqual(self.emu.report()["log"][-2:], [f"USB AUDIO {self.LOG} OFF", f"USB AUDIO {self.LOG} L0 U0"])

    def test_a_stream_started_twice_in_a_row(self):
        """Windows starts a recording with alternate setting 1, 0, 1 within 2.3 ms and asks for no packet until the
        last (unit step 26: 31 of 54 starts dead, babble on the wire). The packet loaded in between must not stay
        in the FIFO beside the next one."""
        self.usb_input()
        before = self.emu.cpu.usb_state()["iso_double_sends"]
        self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_IN, self.ALT_IN)["status"], "ok")
        self.run_ms(1)                           # SOFs load packets; no token takes them
        endpoint = lambda: {e["number"]: e for e in self.emu.cpu.usb_state()["endpoints"]}[self.EP & 0x0F]
        self.assertGreater(endpoint()["tx_packets"], 0)
        self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_IN, 0)["status"], "ok")
        self.assertEqual(endpoint()["tx_packets"], 0)                                 # both halves flushed
        self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_IN, self.ALT_IN)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(self.EP, 100_000 * self.PER_MS, wait=False)
        rows = self.listen(100)
        self.assertEqual(self.emu.cpu.usb_state()["iso_double_sends"], before)
        self.assertEqual([r["status"] for r in rows[1:] if r["status"] != "data"], [])   # the first may beat the SOF
        self.assertTrue(all(len(r["data"]) <= (self.N + 1) * self.IN_FRAME for r in rows))

    def test_packets_load_on_the_endpoints_interrupt(self):
        """Each IN packet is loaded as the last leaves the full FIFO, on the endpoint's interrupt, not on the SOF,
        where the load overlapped the host's token (unit steps 26-29): two interrupts a packet. Needs the emulator
        to send one packet a token with both halves ready (relayed 2026-11-28)."""
        self.usb_input()
        self.start(out=False)
        self.listen(50)
        isr, loaded, late = self.word("usb_isr_count"), self.word("usb_audio_in_packets"), self.word("usb_audio_in_late")
        rows = self.listen(500)
        self.assertEqual({r["status"] for r in rows}, {"data"})
        self.assertGreater(sum(len(r["data"]) for r in rows), 0.99 * 500 * 48 * self.IN_FRAME)
        packets = self.word("usb_audio_in_packets") - loaded
        self.assertAlmostEqual(packets, 500 * self.PER_MS, delta=2 * self.PER_MS)
        self.assertGreater(self.word("usb_isr_count") - isr, 1.9 * packets)
        self.assertEqual(self.word("usb_audio_in_late") - late, 0)

    def test_with_and_without_isoupdate(self):
        """POWER.ISOUPDATE chosen as a stream starts (usb_audio_isoupdate, a diagnostic for unit step 31): both ways
        the stream is whole, and its interrupt loads are counted by when they came after the SOF."""
        self.usb_input()
        stream = 1 if self.EP == EP_ALL else 0
        for on in (1, 0):
            with self.subTest(isoupdate=on):
                self.emu.cpu.write(self.emu.names["usb_audio_isoupdate"], on.to_bytes(4, "little"))
                started = self.word("usb_audio_in_packets")
                self.start(out=False)
                self.listen(50)
                self.assertEqual(self.emu.cpu.read(0x01E00401, 1)[0] >> 7, on)          # POWER.ISOUPDATE
                late, loaded = self.word("usb_audio_in_late"), self.word("usb_audio_in_packets")
                rows = self.listen(300)
                self.assertEqual({r["status"] for r in rows}, {"data"})
                self.assertGreater(sum(len(r["data"]) for r in rows), 0.99 * 300 * 48 * self.IN_FRAME)
                self.assertEqual(self.word("usb_audio_in_late") - late, 0)
                self.assertEqual(self.emu.cpu.usb_set_interface(self.ITF_IN, 0)["status"], "ok")
                at = struct.unpack("<7I", self.emu.cpu.read(self.emu.names["usb_audio_load_at"] + 28 * stream, 28))
                self.assertAlmostEqual(sum(at[:6]), self.word("usb_audio_in_packets") - started, delta=4)   # all but the SOF's first
                self.assertLess(at[6], 125 if self.PER_MS == 8 else 1000)                # within its microframe
        self.emu.cpu.write(self.emu.names["usb_audio_isoupdate"], bytes(4))

    def test_unplugging_while_streaming(self):
        self.usb_input()
        self.start()
        self.stream(self.ms(300))
        self.emu.cpu.usb_detach()
        self.run_ms(50)
        self.emu.cpu.usb_attach()
        self.emu.cpu.usb_enumerate()
        self.sent = 0
        self.start()
        rows = self.stream(self.ms(1000))
        self.assertGreater(sum(1 for r in rows if r["status"] == "data"), 990 * self.PER_MS)
        self.assertTrue(any(f[1] for f in frames(rows, self.IN_FRAME)))                        # the computer's audio again


class UsbAudioHighSpeed(UsbAudio):
    """The same at high speed (USB SPEED HIGH): USB Audio Class 2.0, a packet of 6 frames every microframe, the
    streaming interfaces 3 and 4 after MIDI's function. To the computer stereo (alternate setting 1, Main), as
    Windows' shared mode records it."""
    N, PER_MS = 6, 8
    ITF_OUT, ITF_IN = 3, 4
    SETTINGS = "USB SPEED=HIGH\n"

    def test_descriptors(self):
        self.assertEqual(self.emu.cpu.usb_state()["speed"], "high")
        eps = [(e["address"], e["type"], e["max_packet"], e["alternate"], e["interval"])
               for e in self.enumeration["endpoints"]]
        self.assertIn((EP_OUT, "isochronous", 28, 1, 1), eps)                  # 7 frames, every microframe
        self.assertIn((EP_IN, "isochronous", 28, 1, 1), eps)                  # 7 frames of stereo
        self.assertIn((EP_ALL, "isochronous", 252, 1, 1), eps)                # 7 frames of 18 channels
        config = self.enumeration["configuration"]
        self.assertEqual(config[4], 7)                                          # seven interfaces
        self.assertIn(bytes([8, 0x0B, 0, 2, 1, 1, 0, 0]), config)               # MIDI's function: 0 and 1
        self.assertIn(bytes([8, 0x0B, 2, 4, 1, 0, 0x20, 0]), config)            # UAC2's: 2 to 5
        self.assertIn(bytes([9, 4, 2, 0, 0, 1, 1, 0x20]), config)               # its AudioControl interface
        self.assertIn(bytes([9, 0x24, 0x01, 0x00, 0x02, 0x08]), config)         # UAC 2.0 header, I/O box
        self.assertIn(bytes([8, 0x24, 0x0A, 1, 0x01, 0x05]), config)            # the clock: internal, fixed
        self.assertIn(bytes([6, 0x24, 0x02, 1, 2, 16]), config)                 # PCM, 2-byte subslots, 16 bits
        self.assertIn(bytes([7, 5, EP_OUT, 0x09, 28, 0, 1]), config)            # isochronous, adaptive
        self.assertIn(bytes([7, 5, EP_IN, 0x05, 28, 0, 1]), config)             # isochronous, asynchronous
        self.assertIn(bytes([7, 5, EP_ALL, 0x05, 252, 0, 1]), config)
        self.assertIn(bytes([9, 4, 4, 1, 1, 1, 2, 0x20, 22]), config)           # stereo to the computer: 4, "Main"
        self.assertIn(bytes([9, 4, 5, 1, 1, 1, 2, 0x20, 23]), config)           # all 18: 5, "Multitrack"
        self.assertNotIn(bytes([9, 4, 4, 2]), config)                           # one streaming setting each
        fifos = {e["number"]: e["tx_fifo"] for e in self.emu.cpu.usb_state()["endpoints"]}
        self.assertEqual([(fifos[n]["packet"], fifos[n]["packets"]) for n in (3, 4)], [(32, 2), (256, 2)])
        self.assertIn(bytes([9, 4, 6, 0, 2, 8, 6, 0x50]), config)               # the drive is interface 6
        device = self.emu.cpu.usb_control((0x80, 6, 0x0100, 0), 18)
        self.assertEqual(bytes(device["data"])[4:7], bytes([0xEF, 2, 1]))      # functions in associations
        fifos = {e["number"]: (e["tx_fifo"], e["rx_fifo"]) for e in self.emu.cpu.usb_state()["endpoints"]}
        self.assertEqual((fifos[3][0]["packets"], fifos[3][1]["packets"]), (2, 2))   # double-buffered
        s = self.emu.cpu.usb_state()
        self.assertEqual((s["stalls"], s["errors"]), (0, 0))

    def test_sampling_rate_requests(self):
        # The clock source's controls (UAC2 5.2.5.1): entity 1 of interface 2.
        rate = (48000).to_bytes(4, "little")
        cur = self.emu.cpu.usb_control((0xA1, 0x01, 0x0100, 0x0102), 4)
        self.assertEqual((cur["status"], bytes(cur["data"])), ("ok", rate))
        rng = self.emu.cpu.usb_control((0xA1, 0x02, 0x0100, 0x0102), 14)
        self.assertEqual((rng["status"], bytes(rng["data"])), ("ok", b"\x01\x00" + rate + rate + bytes(4)))
        short = self.emu.cpu.usb_control((0xA1, 0x02, 0x0100, 0x0102), 2)     # the count first, as computers ask
        self.assertEqual((short["status"], bytes(short["data"])), ("ok", b"\x01\x00"))
        valid = self.emu.cpu.usb_control((0xA1, 0x01, 0x0200, 0x0102), 1)
        self.assertEqual((valid["status"], bytes(valid["data"])), ("ok", b"\x01"))
        self.assertEqual(self.emu.cpu.usb_control((0x21, 0x01, 0x0100, 0x0102), rate)["status"], "ok")   # SET CUR
        self.assertEqual(self.emu.cpu.usb_control((0x21, 0x01, 0x0100, 0x0102),
                                                  (44100).to_bytes(4, "little"))["status"], "ok")   # taken, logged
        self.assertIn("USB REQ 21 01 0100 0102", self.emu.report()["log"])
        self.assertEqual(self.emu.cpu.usb_control((0xA1, 0x01, 0x0100, 0x0302), 4)["status"], "stall")  # no unit 3
        self.usb_input()                                                        # and streams still start
        self.start()
        rows = self.stream(self.ms(300))
        self.assertGreater(sum(1 for r in rows if r["status"] == "data"), 290 * self.PER_MS)

    def test_streams_beside_a_drive_copy(self):
        """USB DRIVE stops the app but not USB audio: a 512 KiB write and read at high speed while both streams run
        lose no packet either way (the drive's interrupt work is bounded, musb_enaga.h)."""
        self.emu.cpu.gpio_input(3, 0, True)                                     # POWER up (active low)
        self.start()
        self.stream(self.ms(200))
        self.emu.key(19, True)                                                  # F1 + POWER: the menu
        self.run_ms(30)
        self.emu.cpu.gpio_input(3, 0, False)
        self.run_ms(60)
        self.emu.cpu.gpio_input(3, 0, True)
        self.emu.key(19, False)
        self.run_ms(30)
        for key in (25, 25, 23):                                                # DOWN, DOWN, OK: USB DRIVE
            self.emu.key(key, True)
            self.run_ms(30)
            self.emu.key(key, False)
            self.run_ms(30)
        self.stream(self.ms(300))
        self.assertEqual(self.emu.word("menu_drive"), 1)
        out, self.sent = packets(self.sent, self.ms(3000))                      # the computer keeps playing
        self.emu.cpu.usb_iso_stream_out(EP_OUT, out)
        self.emu.cpu.usb_iso_collect(self.EP)
        before = self.emu.cpu.usb_state()
        counts = [self.word(n) for n in ("usb_audio_in_late", "usb_audio_out_overruns")]
        data = bytes(range(256)) * 2048
        tag = 0
        for command, payload, length in (([0x00] * 6, b"", 0), ([0x00] * 6, b"", 0),     # TEST UNIT READY: attention
                                         ([0x2A, 0, 0, 0, 0x10, 0, 0, 4, 0, 0], data, 0),  # WRITE (10): 1,024 sectors
                                         ([0x28, 0, 0, 0, 0x10, 0, 0, 4, 0, 0], b"", len(data))):  # READ (10)
            tag += 1
            cbw = struct.pack("<IIIBBB", 0x43425355, tag, len(payload) or length, 0x80 if length else 0, 0, len(command))
            self.assertEqual(self.emu.cpu.usb_out(0x02, cbw + bytes(command).ljust(16, b"\0"))["status"], "ok")
            for i in range(0, len(payload), 16384):
                self.assertEqual(self.emu.cpu.usb_out(0x02, payload[i:i + 16384])["status"], "ok")
            got = b""
            while len(got) < length:
                r = self.emu.cpu.usb_in(0x82, min(16384, length - len(got)), timeout_ms=500)
                self.assertEqual(r["status"], "ok")
                got += bytes(r["data"])
            self.assertEqual(got, data if length else b"")
            r = self.emu.cpu.usb_in(0x82, 13, timeout_ms=500)                   # the status
            self.assertEqual(r["status"], "ok")
        self.assertEqual(self.emu.word("usb_drive_errors"), 0)
        rows = self.emu.cpu.usb_iso_collect(self.EP)
        self.assertGreater(len(rows), 8 * 50)                                   # the copy took 50 ms or more
        self.assertEqual({r["status"] for r in rows}, {"data"})
        after = self.emu.cpu.usb_state()
        self.assertEqual([after[k] - before[k] for k in ("iso_errors", "iso_overruns", "iso_underruns", "iso_missed")],
                         [0, 0, 0, 0])
        self.assertEqual([self.word(n) for n in ("usb_audio_in_late", "usb_audio_out_overruns")], counts)
        print(f"\nemulator: drive copy beside audio, {len(rows)} microframes, USB_ISR max "
              f"{self.word('usb_isr_max_us')} us")


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")

class UsbAudioHighSpeedAll(UsbAudioHighSpeed):
    """The same with all 18 channels to the computer (interface 5, endpoint 0x84: Main and Out 1-8): Main is the
    first pair of each 36-byte frame."""
    IN_FRAME = 36
    ITF_IN = 5
    EP = EP_ALL
    LOG = "IN18"

class UsbOutputs(unittest.TestCase):
    """Main and Out 1-8 to the computer (enaga::usb::send, outputs): 18 channels at high speed, Main alone at full
    speed. The app is tests/apps/outs."""
    CHANNELS = 18

    def begin(self, speed):
        from emulate import Emulation
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        settings = Path(folder.name) / "SETTINGS.TXT"
        settings.write_text(f"USB SPEED={speed}\n")
        self.emu = Emulation(HERE / "apps" / "outs", card_files={"/ENAGA/SETTINGS.TXT": settings})
        self.addCleanup(self.emu.close)
        self.assertIsNone(self.emu.run(BOOT)["error"])
        self.emu.cpu.usb_attach()
        return self.emu.cpu.usb_enumerate()

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def string(self, index):
        r = self.emu.cpu.usb_control((0x80, 6, 0x0300 | index, 0x0409), 64)
        self.assertEqual(r["status"], "ok")
        return bytes(r["data"])[2:].decode("utf-16-le")

    def test_eighteen_channels_at_high_speed(self):
        enumeration = self.begin("HIGH")
        eps = [(e["address"], e["max_packet"]) for e in enumeration["endpoints"]]
        self.assertIn((EP_ALL, 252), eps)                                       # 7 frames of 18 channels
        self.assertIn((EP_IN, 28), eps)                                         # and of stereo
        self.assertIn((EP_OUT, 28), eps)                                        # stereo from the computer
        config = enumeration["configuration"]
        self.assertIn(bytes([16, 0x24, 0x01, 7, 0, 1, 1, 0, 0, 0, 18, 0, 0, 0, 0, 4]), config)   # 18, no positions
        self.assertIn(bytes([16, 0x24, 0x01, 5, 0, 1, 1, 0, 0, 0, 2, 3, 0, 0, 0, 0]), config)    # stereo, FL FR
        self.assertEqual([self.string(i) for i in (4, 5, 6, 7, 20, 21)],
                         ["Main L", "Main R", "Out 1 L", "Out 1 R", "Out 8 L", "Out 8 R"])
        self.assertEqual([self.string(i) for i in (22, 23)], ["Main", "Multitrack"])   # the two devices' names
        self.assertIn(bytes([17, 0x24, 0x02, 6, 0x02, 0x06, 0, 1, 18, 0, 0, 0, 0, 4, 0, 0, 23]), config)   # digital
        self.assertIn(bytes([12, 0x24, 0x03, 5, 0x01, 0x01, 0, 4, 1, 0, 0, 22]), config)
        self.run_ms(50)
        self.assertEqual(self.emu.report()["log"][-1], "O0")                    # nobody records yet
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_ALL, 8 * 2000, wait=False)
        self.run_ms(500)
        self.assertEqual(self.emu.report()["log"][-1], "O8")
        self.emu.cpu.usb_iso_collect(EP_ALL)
        isr = (self.emu.word("usb_isr_count"), self.emu.word("usb_isr_us"))
        self.run_ms(500)
        rows = self.emu.cpu.usb_iso_collect(EP_ALL)
        isr = ((self.emu.word("usb_isr_count") - isr[0]), self.emu.word("usb_isr_us") - isr[1])
        self.assertEqual({r["status"] for r in rows}, {"data"})
        self.assertTrue(all(len(r["data"]) % 36 == 0 for r in rows))
        data = b"".join(bytes(r["data"]) for r in rows)
        f = [struct.unpack_from("<18h", data, i) for i in range(0, len(data), 36)]
        self.assertEqual(len(f), 24000)                                         # 0.5 s of frames: none lost
        self.assertEqual({x[0] for x in f}, {int(0.6 * 32768)})                  # Main L
        steps = {(b[1] - a[1]) % 30000 for a, b in zip(f, f[1:])}
        self.assertEqual(steps, {1})                                            # Main R: the counter, in order
        for k in range(1, 9):
            left, right = {x[2 * k] for x in f}, {x[2 * k + 1] for x in f}
            level = 0 if k == 5 else int(0.4 * 32768) if k == 8 else int(struct.unpack("<f", struct.pack("<f", 0.05 * k))[0] * 32768)
            if k == 6:
                self.assertEqual((left, right), ({32767}, {-32768}))            # +-1.5: clipped
                continue
            self.assertTrue(left <= {level - 1, level, level + 1} and len(left) == 1, (k, left))
            if k == 1:
                self.assertEqual([x[3] for x in f], [x[1] for x in f])          # Out 1 R: the counter, aligned
            else:
                self.assertTrue(right <= {-level - 1, -level, -level + 1} and len(right) == 1, (k, right))
        self.assertEqual((self.emu.word("usb_audio_in_late"), self.emu.word("usb_audio_in_underruns")), (0, 0))
        print(f"\nemulator: 18 channels, USB_ISR {isr[0]} in 0.5 s, {isr[1] / max(1, isr[0]):.1f} us each, "
              f"audio load peak {self.emu.word('audio_cycles_peak') * 1000 // 496000} per mille, "
              f"write {self.emu.word('usb_audio_write_peak')} cycles a block, load {self.emu.word('usb_audio_load_peak')} "
              f"cycles a packet (peaks)")
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 0)["status"], "ok")
        self.run_ms(50)
        self.assertEqual(self.emu.report()["log"][-1], "O0")

    def test_stereo_at_high_speed(self):
        """Interface 4, what Windows' shared mode records: Main alone, and outputs() 0."""
        self.begin("HIGH")
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_IN, 8 * 1000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.run_ms(200)
        rows = self.emu.cpu.usb_iso_collect(EP_IN)
        self.assertEqual({len(r["data"]) for r in rows}, {24})                  # 6 frames of Main
        self.assertEqual({fr[0] for fr in frames(rows)}, {int(0.6 * 32768)})
        self.assertEqual({(b[1] - a[1]) % 30000 for a, b in zip(frames(rows), frames(rows)[1:])}, {1})
        log = self.emu.report()["log"]
        self.assertIn("O0", log)
        self.assertNotIn("O8", log)

    def test_stereo_and_eighteen_at_once(self):
        """Both recording devices at once, started and stopped in either order: each stream whole, Main the same
        counter in both, and the other unaffected."""
        self.begin("HIGH")
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_IN, 8 * 3000, wait=False)
        self.run_ms(200)
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 1)["status"], "ok")   # 18 under a running stereo
        self.emu.cpu.usb_iso_stream_in(EP_ALL, 8 * 3000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.emu.cpu.usb_iso_collect(EP_ALL)
        isr, loaded = self.emu.word("usb_isr_count"), self.emu.word("usb_audio_in_packets")
        self.run_ms(500)
        stereo, multi = self.emu.cpu.usb_iso_collect(EP_IN), self.emu.cpu.usb_iso_collect(EP_ALL)
        self.assertEqual(({r["status"] for r in stereo}, {r["status"] for r in multi}), ({"data"}, {"data"}))
        a, b = frames(stereo), frames(multi, 36)
        self.assertEqual((len(a), len(b)), (24000, 24000))                      # 0.5 s each: none lost
        for f in (a, b):
            self.assertEqual({x[0] for x in f}, {int(0.6 * 32768)})
            self.assertEqual({(y[1] - x[1]) % 30000 for x, y in zip(f, f[1:])}, {1})
        self.assertEqual(self.emu.report()["log"][-1], "O8")
        print(f"\nemulator: stereo and 18 channels at once, USB_ISR {self.emu.word('usb_isr_count') - isr} in 0.5 s, "
              f"{self.emu.word('usb_audio_in_packets') - loaded} packets")
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 0)["status"], "ok")   # stereo stops first
        self.run_ms(100)
        self.emu.cpu.usb_iso_collect(EP_ALL)
        self.run_ms(200)
        rows = self.emu.cpu.usb_iso_collect(EP_ALL)
        self.assertEqual(({r["status"] for r in rows}, len(frames(rows, 36))), ({"data"}, 9600))
        self.assertEqual(self.emu.report()["log"][-2:], ["USB AUDIO IN OFF", "USB AUDIO IN L0 U0"])
        self.assertEqual(self.emu.cpu.usb_set_interface(4, 1)["status"], "ok")   # and comes back beside it
        self.emu.cpu.usb_iso_stream_in(EP_IN, 8 * 1000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.run_ms(100)
        rows = self.emu.cpu.usb_iso_collect(EP_IN)
        self.assertEqual({len(r["data"]) for r in rows}, {24})
        self.assertEqual(self.emu.cpu.usb_set_interface(5, 0)["status"], "ok")
        self.run_ms(50)
        self.assertEqual(self.emu.report()["log"][-3:], ["USB AUDIO IN18 OFF", "USB AUDIO IN18 L0 U0", "O0"])
        self.assertEqual((self.emu.word("usb_audio_in_late"), self.emu.word("usb_audio_in_underruns")), (0, 0))

    def test_main_alone_at_full_speed(self):
        self.begin("FULL")
        self.assertEqual(self.emu.cpu.usb_set_interface(3, 1)["status"], "ok")
        self.emu.cpu.usb_iso_stream_in(EP_IN, 2000, wait=False)
        self.run_ms(300)
        self.emu.cpu.usb_iso_collect(EP_IN)
        self.run_ms(200)
        rows = self.emu.cpu.usb_iso_collect(EP_IN)
        self.assertEqual({len(r["data"]) for r in rows}, {192})                 # 48 frames of Main
        self.assertEqual({fr[0] for fr in frames(rows)}, {int(0.6 * 32768)})
        log = self.emu.report()["log"]
        self.assertIn("O0", log)
        self.assertNotIn("O8", log)                                             # Outs not taken at full speed


if __name__ == "__main__":
    unittest.main()
