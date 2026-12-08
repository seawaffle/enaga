"""USB DRIVE (E5 step 3) on the emulator's USB host: the SD card as a USB mass storage drive (bulk-only transport,
SCSI) beside USB MIDI. No medium until the menu's USB DRIVE page shares it; opening the page stops the app (its stop()
saves a file); the computer reads and writes sectors; ejecting ends it, the card is mounted again and the menu lists
an app copied over. OK and unplugging end it too; OK once the computer has written nothing for 2 s (macOS and
Linux send cached writes a moment after a copy seems done), or at once when pressed again.

The host side here writes a file the way a computer does: the file is added to a copy of the card image offline
(tools/card.py), and the sectors that changed are written over USB.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_usb_drive
"""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import card  # noqa: E402
import paths  # noqa: E402

BOOT = 300_000_000
MS = 372_000
F1, OK, DOWN = 19, 23, 25
EP_OUT, EP_IN = 0x02, 0x82
SECTOR = 512


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class UsbDrive(unittest.TestCase):
    SETTINGS = "USB SPEED=FULL\n"                     # SETTINGS.TXT on the card (HIGH is the default)
    PACKET = 64                                        # bulk packets

    def setUp(self):
        from emulate import Emulation
        files = {}
        if self.SETTINGS:
            folder = tempfile.TemporaryDirectory()
            self.addCleanup(folder.cleanup)
            files["/ENAGA/SETTINGS.TXT"] = Path(folder.name) / "SETTINGS.TXT"
            files["/ENAGA/SETTINGS.TXT"].write_text(self.SETTINGS)
        self.emu = Emulation(HERE / "apps" / "battery", "BATTERY", card_files=files)
        self.addCleanup(self.emu.close)
        self.assertIsNone(self.emu.run(BOOT)["error"])
        self.emu.cpu.gpio_input(3, 0, True)            # POWER up (active low)
        self.emu.cpu.usb_attach()
        self.emu.cpu.usb_enumerate()
        self.tag = 0

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def press(self, key):
        self.emu.key(key, True)
        self.run_ms(30)
        self.emu.key(key, False)
        self.run_ms(30)

    def open_drive(self):                              # F1 + POWER, then the USB DRIVE line (app, SETTINGS, USB DRIVE)
        self.emu.key(F1, True)
        self.run_ms(30)
        self.emu.cpu.gpio_input(3, 0, False)
        self.run_ms(60)
        self.emu.cpu.gpio_input(3, 0, True)
        self.emu.key(F1, False)
        self.run_ms(30)
        self.press(DOWN)
        self.press(DOWN)
        self.press(OK)

    # ---- bulk-only transport: CBW, data, CSW ----

    def scsi(self, command, data_in=0, data_out=b""):
        """(status, data): status 0 passed, 1 failed (from the CSW)."""
        self.tag += 1
        length = data_in or len(data_out)
        cbw = struct.pack("<IIIBBB", 0x43425355, self.tag, length, 0x80 if data_in else 0, 0, len(command))
        self.assertEqual(self.emu.cpu.usb_out(EP_OUT, cbw + bytes(command).ljust(16, b"\0"))["status"], "ok")
        for i in range(0, len(data_out), 4096):
            self.assertEqual(self.emu.cpu.usb_out(EP_OUT, data_out[i:i + 4096])["status"], "ok")
        data = b""
        while len(data) < data_in:
            r = self.emu.cpu.usb_in(EP_IN, min(4096, data_in - len(data)), timeout_ms=200)
            if r["status"] != "ok":
                break                                  # a stall: the CSW says why
            data += bytes(r["data"])
        r = self.emu.cpu.usb_in(EP_IN, 13, timeout_ms=200)
        if r["status"] != "ok":                        # the IN endpoint was stalled: clear it, then the CSW
            self.emu.cpu.usb_control((0x02, 1, 0, EP_IN), 0)
            r = self.emu.cpu.usb_in(EP_IN, 13, timeout_ms=200)
        csw = bytes(r["data"])
        signature, tag, _, status = struct.unpack("<IIIB", csw)
        self.assertEqual((signature, tag), (0x53425355, self.tag))
        return status, data

    def sense(self):                                   # (key, ASC)
        status, data = self.scsi([0x03, 0, 0, 0, 18, 0], 18)
        self.assertEqual(status, 0)
        return data[2] & 15, data[12]

    def ready(self):
        status, _ = self.scsi([0x00] * 6)
        return status == 0 or self.sense()

    def read(self, lba, count):
        status, data = self.scsi([0x28, 0, *lba.to_bytes(4, "big"), 0, *count.to_bytes(2, "big"), 0], count * SECTOR)
        self.assertEqual(status, 0)
        return data

    def write(self, lba, data):
        count = len(data) // SECTOR
        status, _ = self.scsi([0x2A, 0, *lba.to_bytes(4, "big"), 0, *count.to_bytes(2, "big"), 0], data_out=data)
        self.assertEqual(status, 0)

    def card_now(self, folder):
        image = Path(folder) / "now.img"
        image.write_bytes(self.emu.cpu.sd_read())
        return image

    # ---- the tests ----

    def test_no_medium_until_shared(self):
        status, data = self.scsi([0x12, 0, 0, 0, 36, 0], 36)                   # INQUIRY
        self.assertEqual(status, 0)
        self.assertEqual((data[0], data[1] & 0x80), (0, 0x80))                  # a removable disk
        self.assertEqual(data[8:16], b"Enaga   ")
        self.assertEqual(self.ready(), (2, 0x3A))                               # NOT READY, MEDIUM NOT PRESENT
        self.assertEqual(self.scsi([0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0], SECTOR)[0], 1)   # reads fail
        self.assertEqual(self.emu.report()["app_running"], True)               # the app runs on

    def test_share_write_a_file_and_eject(self):
        self.open_drive()
        self.assertEqual(self.emu.word("menu_drive"), 1)
        self.assertFalse(self.emu.report()["app_running"])
        self.assertIn("USB DRIVE ON", self.emu.report()["log"])
        self.assertEqual(self.ready(), (6, 0x28))                               # UNIT ATTENTION: medium changed
        self.assertIs(self.ready(), True)
        status, data = self.scsi([0x25] + [0] * 9, 8)                           # READ CAPACITY (10)
        self.assertEqual(status, 0)
        size = len(self.emu.cpu.sd_read())
        self.assertEqual(struct.unpack(">II", data), (size // SECTOR - 1, SECTOR))
        with tempfile.TemporaryDirectory() as d:
            before = self.card_now(d)
            self.assertEqual(card.get(before, "/ENAGA/DATA/BATTERY/STOP.TXT"), b"STOPPED")   # stop() ran
            original = before.read_bytes()
            self.assertEqual(self.read(0, 16), original[:16 * SECTOR])          # what the computer reads is the card
            # The computer copies an app over: the sectors a FAT driver would change, written over USB.
            package = build_app.build(HERE / "apps" / "clock", paths.BUILD / "apps" / "clock", "CLOCK")["package"]
            after = Path(d) / "after.img"
            after.write_bytes(original)
            card.put(after, "/ENAGA/APPS/CLOCK/APP.ENA", package)
            new = after.read_bytes()
            changed = [i for i in range(size // SECTOR) if new[i * SECTOR:(i + 1) * SECTOR] != original[i * SECTOR:(i + 1) * SECTOR]]
            self.assertTrue(changed)
            runs, start = [], changed[0]
            for a, b in zip(changed, changed[1:] + [None]):
                if b != a + 1 or a + 1 - start == 16:
                    runs.append((start, a + 1))
                    start = b
            for first, end in runs:
                self.write(first, new[first * SECTOR:end * SECTOR])
            self.assertEqual(self.read(changed[0], 1), new[changed[0] * SECTOR:(changed[0] + 1) * SECTOR])
            self.assertEqual(self.emu.word("usb_drive_written_sectors"), len(changed))
            self.assertEqual(self.emu.word("usb_drive_errors"), 0)
            self.assertEqual(self.scsi([0x1B, 0, 0, 0, 0x02, 0])[0], 0)        # START STOP UNIT: eject
            self.run_ms(100)
            self.assertEqual(self.emu.word("menu_drive"), 0)
            self.assertEqual(self.emu.text("menu_message", 40), "USB DRIVE EJECTED")
            self.assertEqual(self.ready(), (2, 0x3A))                           # gone from the computer
            raw = self.emu.cpu.read(self.emu.names["menu_titles"], 2 * 24)
            titles = [raw[i * 24:(i + 1) * 24].split(b"\0")[0].decode() for i in range(2)]
            self.assertIn("CLOCK", titles)                                      # mounted again and rescanned
            self.assertEqual(card.get(self.card_now(d), "/ENAGA/APPS/CLOCK/APP.ENA"), package)

    def test_large_reads_as_windows_makes_them(self):
        # Windows reads 128 sectors (64 KiB) a command: eight of TinyUSB's 8 KiB chunks, 1,024 packets. On the unit
        # one such read once ended after 113 sectors (a TX interrupt with the FIFO still full counted a packet as
        # sent: dcd_musb.c process_epin_isr). Every byte must come, in order, and the command's status after it.
        self.open_drive()
        self.assertIs(self.ready() == (6, 0x28) and self.ready(), True)
        image = self.emu.cpu.sd_read()
        for lba in (0, 128, 1000, 4096):
            status, data = self.scsi([0x28, 0, *lba.to_bytes(4, "big"), 0, 0, 128, 0], 128 * SECTOR)
            self.assertEqual((status, len(data)), (0, 128 * SECTOR), lba)
            self.assertEqual(data, image[lba * SECTOR:(lba + 128) * SECTOR], lba)
        self.assertEqual(self.emu.word("usb_drive_errors"), 0)

    def test_the_card_beside_the_packets(self):
        """A command's chunks overlap the SD card: writing, each chunk but the last is written while the next
        arrives, and the last before the status, so the whole command is on the card when the status comes; reading,
        the next chunk is read while this one goes out. Both give the card's bytes."""
        self.open_drive()
        self.assertIs(self.ready() == (6, 0x28) and self.ready(), True)
        data = bytes((i * 7919 + (i >> 9) * 31) & 255 for i in range(128 * SECTOR))   # 64 KiB: eight chunks
        self.write(2000, data)
        self.assertEqual(self.emu.cpu.sd_read(2000 * SECTOR, len(data)), data)          # all there at the status
        self.assertEqual(self.words("usb_drive_ahead", 2)[1], 7)                         # seven written behind
        self.assertEqual(self.emu.word("usb_drive_written_sectors"), 128)
        self.assertEqual(self.read(2000, 128), data)
        self.assertEqual(self.words("usb_drive_ahead", 2)[0], 7)                         # seven read ahead
        self.write(2008, bytes(16 * SECTOR))                                             # a write drops what was read
        self.assertEqual(self.read(2000, 32), data[:8 * SECTOR] + bytes(16 * SECTOR) + data[24 * SECTOR:32 * SECTOR])
        self.assertEqual(self.emu.word("usb_drive_errors"), 0)

    def test_reads_after_the_eject_are_not_card_errors(self):
        """Windows sometimes reads once more after its STOP UNIT (the unit, 2026-11-26): NOT READY, as for no medium,
        and neither counted nor logged as a card error."""
        self.open_drive()
        self.assertIs(self.ready() == (6, 0x28) and self.ready(), True)
        self.assertEqual(self.scsi([0x1B, 0, 0, 0, 0x02, 0])[0], 0)                    # eject
        self.assertEqual(self.scsi([0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0], SECTOR)[0], 1)    # at once, before the menu
        self.assertEqual(self.sense(), (2, 0x3A))
        self.run_ms(100)
        self.assertEqual(self.emu.word("menu_drive"), 0)
        self.assertEqual(self.scsi([0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0], data_out=bytes(SECTOR))[0], 1)
        self.emu.cpu.usb_control((0x02, 1, 0, EP_OUT), 0)                              # the host clears the stall
        self.assertEqual(self.sense(), (2, 0x3A))
        self.assertEqual(self.emu.word("usb_drive_errors"), 0)
        self.assertNotIn("DRV", " ".join(self.emu.report()["log"]))

    def words(self, name, count):
        data = self.emu.cpu.read(self.emu.names[name], 4 * count)
        return list(struct.unpack(f"<{count}I", data))

    def test_bulk_fifos_hold_two_packets(self):
        """Single-buffered, a host's IN or OUT finds the FIFO busy between packets and is NAKed, and Windows waits
        about 0.4 ms before trying again: 0.15 MiB/s on the unit (2026-11-25). MIDI and the drive hold two."""
        fifos = {e["number"]: (e["tx_fifo"]["packets"], e["rx_fifo"]["packets"])
                 for e in self.emu.cpu.usb_state()["endpoints"]}
        self.assertEqual((fifos[1], fifos[2]), ((2, 2), (2, 2)))

    def test_where_the_time_goes(self):
        """The counters STATUS reports for a copy's breakdown, from the page's opening: reads and writes (8 KiB
        callbacks), the time in the SD driver and between callbacks, and the drive's packets with the host's time."""
        self.open_drive()
        self.assertIs(self.ready() == (6, 0x28) and self.ready(), True)
        for lba in (0, 128):
            self.read(lba, 128)                                  # 2 x 8 callbacks, 2 x 1,024 data packets
        self.write(100, bytes(range(256)) * 64)                  # 32 sectors: 2 callbacks, 256 data packets
        reads, writes = 131072 // self.PACKET, 16384 // self.PACKET   # (at 64 bytes; 512 at high speed)
        calls, sd_us, gap_us = (self.words(n, 2) for n in ("usb_drive_calls", "usb_drive_sd_us", "usb_drive_gap_us"))
        self.assertEqual(calls, [16, 2])
        self.assertTrue(all(sd_us) and gap_us[0], (sd_us, gap_us))
        in_packets, in_wait = self.words("enaga_musb_in_packets", 3)[2], self.words("enaga_musb_in_wait_us", 3)[2]
        out_packets = self.words("enaga_musb_out_packets", 3)[2]
        self.assertGreaterEqual(in_packets, reads)               # and each command's status
        self.assertGreaterEqual(out_packets, writes)
        self.assertGreater(in_wait, 0)
        empty, queued = self.words("enaga_musb_in_empty", 3)[2], self.words("enaga_musb_in_queued", 3)[2]
        backlog, alone = self.words("enaga_musb_out_backlog", 3)[2], self.words("enaga_musb_out_alone", 3)[2]
        self.assertGreaterEqual(empty + queued, reads - 16)        # each packet loaded by an interrupt, not the first
        # Each OUT packet read; a packet arriving before its receive is armed counts twice in out_packets (once when
        # it arrives, once when drained): a command's, or the write's data stage's, so at most once a command plus
        # once for the write (the bound was the commands alone until a change elsewhere moved the timing so that
        # the write's data arrived early too, 2026-12-07).
        self.assertTrue(0 <= out_packets - (backlog + alone) <= self.tag + 1)
        self.assertGreater(self.emu.word("usb_isr_count"), 0)
        print(f"\nemulator: IN empty {empty} queued {queued}, OUT backlog {backlog} alone {alone}, "
              f"ISR {self.emu.word('usb_isr_count')} x avg {self.emu.word('usb_isr_us') / max(1, self.emu.word('usb_isr_count')):.1f} us, "
              f"max {self.emu.word('usb_isr_max_us')} us")

    def test_ok_ends_it(self):
        self.open_drive()
        self.assertEqual(self.emu.word("menu_drive"), 1)
        self.press(OK)
        self.assertEqual(self.emu.word("menu_drive"), 0)
        self.assertEqual(self.emu.text("menu_message", 40), "USB DRIVE ENDED")
        self.assertEqual(self.ready(), (2, 0x3A))
        # The card mounted again from reset: every CMD55 between its CMD0 and CMD3 carries RCA 0. (A real card
        # answers nothing else then; the emulator's answers its own RCA too, so check the commands themselves.
        # The old RCA once went out, and the remount failed on the unit: MOUNT 3 -2 00000010.)
        trace = [(t["command"], t["argument"]) for t in self.emu.cpu.sd_state()["trace"]]
        reset = max(i for i, (c, _) in enumerate(trace) if c == 0)
        addressed = next(i for i, (c, _) in enumerate(trace) if c == 3 and i > reset)
        self.assertEqual({a for c, a in trace[reset:addressed] if c == 55}, {0})
        self.assertNotIn("MOUNT", " ".join(self.emu.report()["log"]))

    def test_ok_waits_for_the_writes_to_stop(self):
        self.open_drive()
        self.assertIs(self.ready() == (6, 0x28) and self.ready(), True)
        sector = self.read(100, 1)
        self.write(100, sector)                                                 # a computer writing late
        self.press(OK)
        self.assertEqual(self.emu.word("menu_drive"), 1)                        # waits: written moments ago
        self.run_ms(1000)
        self.write(100, sector)                                                 # still writing: the wait restarts
        self.run_ms(1500)
        self.assertEqual(self.emu.word("menu_drive"), 1)
        self.assertIs(self.ready(), True)                                       # and the card is still its
        self.run_ms(600)
        self.assertEqual(self.emu.word("menu_drive"), 0)                        # 2 s with no writes: ended
        self.assertEqual(self.emu.text("menu_message", 40), "USB DRIVE ENDED")
        self.assertEqual(self.ready(), (2, 0x3A))

    def test_ok_twice_ends_it_at_once(self):
        self.open_drive()
        self.assertIs(self.ready() == (6, 0x28) and self.ready(), True)
        self.write(100, self.read(100, 1))
        self.press(OK)
        self.assertEqual(self.emu.word("menu_drive"), 1)
        self.press(OK)
        self.assertEqual(self.emu.word("menu_drive"), 0)

    def test_unplugging_ends_it(self):
        self.open_drive()
        self.assertIs(self.ready() == (6, 0x28) and self.ready(), True)
        self.emu.cpu.usb_detach()
        self.run_ms(100)
        self.assertEqual(self.emu.word("menu_drive"), 0)
        self.assertEqual(self.emu.text("menu_message", 40), "USB UNPLUGGED")


class UsbDriveHighSpeed(UsbDrive):
    """The same at high speed (USB SPEED HIGH): 512-byte bulk packets."""
    SETTINGS = "USB SPEED=HIGH\n"
    PACKET = 512

    def test_bulk_fifos_hold_two_packets(self):
        self.assertEqual(self.emu.cpu.usb_state()["speed"], "high")
        fifos = {e["number"]: (e["tx_fifo"], e["rx_fifo"]) for e in self.emu.cpu.usb_state()["endpoints"]}
        self.assertEqual([(f["packets"], f["packet"]) for f in fifos[2]], [(2, 512), (2, 512)])   # the drive: two


if __name__ == "__main__":
    unittest.main()
