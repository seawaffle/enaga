"""USB audio at high speed (UAC2): test_usb_audio.py's tests again, with the high-speed descriptors and rate
requests and a stream beside a drive copy. A file of its own so that tests/run.py runs it beside the others.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_usb_audio_high
"""
import struct
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402,F401
import paths  # noqa: E402,F401
import test_usb_audio as base  # noqa: E402  (as a module: its UsbAudio isn't collected again here)
from test_usb_audio import EP_ALL, EP_IN, EP_OUT, frames, packets  # noqa: E402,F401


class UsbAudioHighSpeed(base.UsbAudio):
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


if __name__ == "__main__":
    unittest.main()
