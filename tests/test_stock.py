"""STOCK FIRMWARE (firmware/kernel/stock.c): the Enaga menu's line for the original firmware.

StockPage runs everywhere the emulator does, with made-up update files: the line only on a SmplTrek, the page
stopping the app, /STOCK listed by the version in each file (named from Enaga's table, so a palette-swapped file is
named for what it is), and each problem a chosen file can have.

StockRoundTrip needs files that only a local smpltrek-re checkout has (skipped otherwise, as on GitHub): BOOT
1.0.17's dump (work/a4) and Sonicware's update files (firmware/). For each firmware in Enaga's table, official and
palette-swapped: the bootloader starts Enaga from the flash, the menu's page chooses the file, POWER starts it, it is
used, POWER switches it off, and the PRU brings the bootloader and Enaga back. See RoundTrip below.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_stock
"""
import os
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

BOOT = 300_000_000
MS = 372_000
OK, DOWN, UP, CLR = 23, 25, 17, 30
SEEDS = {5: (0x6D2DCD30, 0x1FC67D2F), 12: (0x8061B03E, 0x2929E2B7), 8: (0x9763BE13, 0x2C577CBB)}   # cmtd, mmtd


def crc_skip(block, at, seed):
    """zlib's CRC-32 from `seed`, the CRC field at `at` counted as zeros (smpltrek-re tools/palette_swap.py)."""
    return zlib.crc32(block[at + 4:], zlib.crc32(b"\0" * 4, zlib.crc32(block[:at], seed))) & 0xFFFFFFFF


def update_file(version, family=5, seeds_of=None, body=b"\x00" * 64, address=0xC1500000, damage=False):
    """A Sonicware-style update: a cmtd container holding one SYSTEM part (an mmtd block of one section at
    `address`, its entry the section's start), CRCs from `seeds_of`'s seeds (the family's own by default)."""
    cseed, mseed = SEEDS[seeds_of or family]
    section = b"sect" + struct.pack("<II", address, len(body)) + body
    m = bytearray(b"mmtd" + struct.pack("<III", 36 + len(section), 0, 0) + struct.pack("<III", *version)
                  + struct.pack("<II", address, 1) + section)
    struct.pack_into("<I", m, 8, crc_skip(bytes(m), 8, mseed) ^ (1 if damage else 0))
    f = bytearray(b"cmtd" + struct.pack("<IIII", 48 + len(m), 0, 0, family) + struct.pack("<I", 1)
                  + struct.pack("<IIIIII", 3, 0, 0, 0, 48, len(m)) + m)
    struct.pack_into("<I", f, 8, crc_skip(bytes(f), 8, cseed))
    return bytes(f)


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class StockPage(unittest.TestCase):
    def start(self, files=None, bootloader_file="SmplTrek.bin"):
        from emulate import Emulation
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        card = {}
        for name, data in (files or {}).items():
            local = Path(folder.name) / name
            local.write_bytes(data)
            card[f"/STOCK/{name}"] = local
        self.emu = Emulation(HERE / "apps" / "battery", "BATTERY", card_files=card, bootloader_file=bootloader_file,
                             card_mib=8)
        self.addCleanup(self.emu.close)
        self.assertIsNone(self.emu.run(BOOT)["error"])
        self.emu.cpu.gpio_input(3, 0, True)            # POWER up (active low)
        self.run_ms(500)

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def press(self, key):
        self.emu.key(key, True)
        self.run_ms(30)
        self.emu.key(key, False)
        self.run_ms(150)

    def open_page(self):
        """F1 + POWER opens the menu over the app; the lines: BATTERY, SETTINGS, USB DRIVE, STOCK FIRMWARE."""
        self.emu.key(19, True)
        self.run_ms(30)
        self.emu.cpu.gpio_input(3, 0, False)
        self.run_ms(100)
        self.emu.cpu.gpio_input(3, 0, True)
        self.emu.key(19, False)
        self.run_ms(100)
        self.assertEqual(self.emu.word("menu_active"), 1)
        for _ in range(3):
            self.press(DOWN)
        self.press(OK)
        self.run_ms(500)

    def log_since(self, count):
        """The log lines after the first `count` (emu.log() keeps only the last 16)."""
        from emulate import LOG_LINES
        now = self.emu.word("log_count")
        raw = self.emu.cpu.read(self.emu.names["log_lines"], LOG_LINES * 40)
        return [raw[(i % LOG_LINES) * 40:(i % LOG_LINES) * 40 + 40].split(b"\0")[0].decode("ascii", "replace")
                for i in range(max(count, now - LOG_LINES), now)]

    def stock_lines(self):
        return [line for line in self.log_since(0) if line.startswith("STOCK")]

    def test_the_line_only_on_a_smpltrek(self):
        """No card: the status page, OK the menu (SETTINGS, USB DRIVE, then STOCK FIRMWARE on a SmplTrek, STATUS).
        Two lines down and OK opens the stock page on a SmplTrek and the status page elsewhere."""
        from emulate import Emulation
        for file, shown in (("SmplTrek.bin", True), ("Lofi-12 XT.bin", False), ("CyDrums.bin", False), (None, False)):
            with self.subTest(file=file), Emulation(bootloader_file=file) as emu:
                self.emu = emu
                self.assertIsNone(emu.run(BOOT)["error"])
                emu.cpu.gpio_input(3, 0, True)
                self.press(OK)
                for _ in range(2):
                    self.press(DOWN)
                self.press(OK)
                self.run_ms(300)
                self.assertEqual(emu.word("page") != 0, shown)
                self.assertEqual(emu.word("menu_status"), 0 if shown else 1)
                if shown:
                    self.assertIn("NO CARD", emu.log())

    def test_no_stock_folder(self):
        self.start()
        self.open_page()
        self.assertFalse(self.emu.word("app_current"))          # the app stopped as the page opened
        self.assertIn("NO FILES IN /STOCK", self.emu.log())
        self.press(CLR)
        self.assertEqual(self.emu.word("menu_active"), 1)        # back to the menu, the app not restarted
        self.assertFalse(self.emu.word("app_current"))

    def test_the_list_and_each_problem(self):
        self.start({
            "A-known-version.bin": update_file((3, 2, 174)),                       # 3.2.174's version, other code
            "B-unknown.bin": update_file((9, 9, 9), family=12),
            "C-junk.bin": b"not an update file" * 10,
            "D-swapped.bin": update_file((1, 5, 205), family=5, seeds_of=5),       # Lofi-12 XT's version, SmplTrek's
            "E-damaged.bin": update_file((3, 2, 174), damage=True),                # header (a palette swap)
            "F-elsewhere.bin": update_file((3, 0, 148), address=0xC3000000),       # a section over the way back
            "notes.txt": b"not listed",
        })
        self.open_page()
        self.assertEqual(self.stock_lines(), [
            "STOCK: SMPLTREK 3.2.174",
            "STOCK: LOFI-12 XT 9.9.9 NO",
            "STOCK: C-junk.bin ?",
            "STOCK: LOFI-12 XT 1.5.205",
            "STOCK: SMPLTREK 3.2.174",
            "STOCK: SMPLTREK 3.0.148",
        ])
        expected = [("UNKNOWN BUILD", "STOCK SMPLTREK 3.2.174"), (None, None), (None, None),
                    ("UNKNOWN BUILD", "STOCK LOFI-12 XT 1.5.205"), ("FILE DAMAGED", "STOCK SMPLTREK 3.2.174"),
                    ("NOT SUPPORTED", "STOCK SMPLTREK 3.0.148")]
        for i, (problem, named) in enumerate(expected):
            with self.subTest(file=i):
                before = self.emu.word("log_count")
                self.press(OK)
                self.run_ms(300)
                new = self.log_since(before)
                if problem is None:                            # not a version Enaga knows: OK does nothing
                    self.assertEqual(new, [])
                    self.assertEqual(self.emu.word("page"), 2)  # LIST
                else:
                    self.assertEqual(new, [named, problem])
                    self.assertEqual(self.emu.word("page"), 5)  # PROBLEM
                    self.press(CLR)                            # back to the list
                    self.assertEqual(self.emu.word("page"), 2)
                self.press(DOWN)
        self.press(CLR)
        self.assertEqual(self.emu.word("page"), 0)              # closed: the menu


# ---- the round trip, on the bootloader and Sonicware's own files (local only) ----

RE = paths.EMULATOR.parent if paths.EMULATOR else None
DUMP = RE / "work/a4/A4DUMP.BIN" if RE else None           # a unit's two flash chips: BOOT 1.0.17, its settings, ...
BOOT_SECTIONS = RE / "work/a4/boot-1.0.17" if RE else None   # the bootloader as its AIS stream loads it
BOOT_ENTRY = 0xC70A1160
PRODUCTS = (("smpltrek", "firmware/smpltrek", "*.zip"), ("lofi12", "firmware/lofi12", "*.zip"),
            ("cydrums", "firmware/cydrums", "CyDrums_v*.zip"))
FAMILY = {"smpltrek": 5, "lofi12": 12, "cydrums": 8}
STUB, STASH_END = 0xC3000000, 0xC303B438                  # firmware/kernel/stock.c
SCRIPT = (0x80001000, 64 * 12)                             # the PRU's script, in the shared RAM
RAM = ((0xC0000000, 0x08000000, None), (0x11800000, 0x40000, 0x00800000), (0x11E00000, 0x8000, 0x00E00000),
       (0x11F00000, 0x8000, 0x00F00000), (0x80000000, 0x20000, None))
MIXER, HOME = 21, 27


def sections_of(data):
    """The lowest and highest address of an update file's SYSTEM sections."""
    le = lambda o: struct.unpack_from("<I", data, o)[0]
    off = [le(24 + 24 * i + 16) for i in range(le(20)) if le(24 + 24 * i) == 3][0]
    m, spans, p = data[off:], [], 36
    for _ in range(struct.unpack_from("<I", m, 32)[0]):
        address, length = struct.unpack_from("<II", m, p + 4)
        spans.append((address, address + length))
        p += 12 + length
    return min(a for a, _ in spans), max(b for _, b in spans)


def local_files():
    return bool(RE and DUMP.is_file() and BOOT_SECTIONS.is_dir() and (RE / "firmware").is_dir())


def firmwares():
    """(label, update file bytes) for every official file under smpltrek-re's firmware/, and the newest Lofi-12 XT and
    CyDrums palette-swapped for a SmplTrek, as smpltrek-re's tools/palette_swap.py makes them."""
    import zipfile
    sys.path.insert(0, str(RE / "tools"))
    import palette_swap
    out = []
    for product, folder, pattern in PRODUCTS:
        for z in sorted((RE / folder).glob(pattern)):
            with zipfile.ZipFile(z) as archive:
                name = [n for n in archive.namelist() if n.lower().endswith(".bin")][0]
                data = archive.read(name)
            out.append((f"{product} {z.stem}", data))
    for label, data in list(out):
        if label.startswith(("lofi12 Lofi-12XT_v1.5.205", "cydrums CyDrums_v2.0.97")):
            swapped, _ = palette_swap.convert(data, palette_swap.parse_system_update(data), "smpltrek")
            out.append((label + " swapped", bytes(swapped)))
    return out


def round_trip(job):
    """One firmware through the menu and back. In its own process: returns what happened, for the test to judge."""
    label, data, image, names, work = job
    paths.use_emulator()
    from cpu import CPU, CoreFault
    import card
    r32 = lambda cpu, a: struct.unpack("<I", cpu.read(a, 4))[0]
    result = {"label": label, "steps": []}
    work = Path(work)
    work.mkdir(parents=True, exist_ok=True)
    local = work / "STOCK.bin"
    local.write_bytes(data)
    lo, hi = sections_of(data)
    result["sections"] = (lo, hi)
    files = {"/STOCK/STOCK.bin": local}
    if label.startswith("cydrums"):                      # CyDrums stops at BLANK MEDIA without its card content
        import zipfile
        with zipfile.ZipFile(RE / "firmware/cydrums/CyDrums_folder.zip") as archive:
            for item in archive.infolist():
                if not item.is_dir():
                    target = work / "content" / item.filename
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(archive.read(item))
                    files["/" + item.filename] = target
    card_image = card.make(work / "card.img", 128, "fat", files).read_bytes()
    flash = bytearray(DUMP.read_bytes())
    system = bytearray(image[48:])                      # Enaga's SYSTEM part, as an update writes it to the flash:
    struct.pack_into("<I", system, 12, 0xFFFFFFFE)       # at 0x40000, its +12 word as the unit's dump has it
    flash[0x40000:0x440000] = b"\xff" * 0x400000
    flash[0x40000:0x40000 + len(system)] = system
    cpu = CPU()
    cpu.enable_board(profile=1)
    for address, size, alias in RAM:
        cpu.map(address, size, 7)
        if alias is not None:
            cpu.alias(alias, address, size)
    for section in sorted(BOOT_SECTIONS.glob("section-*.bin")):
        cpu.write(int(section.stem.split("-")[2], 16), section.read_bytes())
    cpu.nor_load(0, bytes(flash[:0x1000000]))
    cpu.nor_load(1, bytes(flash[0x1000000:]))
    cpu.sd_load(card_image)
    for bank, pin in ((3, 14), (3, 15), (3, 12), (3, 10), (5, 2), (5, 0), (5, 5), (5, 4), (5, 7), (5, 8)):
        cpu.gpio_input(bank, pin, True)                  # the encoders at rest
    cpu.reserved_low_writes()                            # as smpltrek-re's stock tests run its firmware
    cpu.reserved_low_reads()
    shots = Path(os.environ["STOCK_SHOTS"]) / label.replace(" ", "_") if os.environ.get("STOCK_SHOTS") else None

    def shot(name):
        if shots:
            from display import png
            shots.mkdir(parents=True, exist_ok=True)
            (shots / f"{name}.png").write_bytes(png(cpu.oled_frame()[0]))
    cpu.reset(BOOT_ENTRY, return_address=None)          # the bootloader, as the boot ROM leaves it
    cpu.gpio_input(3, 0, False)                          # POWER held, as at a power-on

    def run(ms):
        left = int(ms * MS)
        while left:
            part = min(left, 500 * MS)
            try:
                state = cpu.run(part)
            except CoreFault as e:
                raise RuntimeError(f"fault {e}")
            if state["status"] != "budget":
                raise RuntimeError(f"stopped: {state['status']} at pc {state['pc']:08x}")
            left -= part

    def press(key, ms=150):
        cpu.key_input(key, True); run(30); cpu.key_input(key, False); run(ms)

    def log():
        count = r32(cpu, names["log_count"])
        raw = cpu.read(names["log_lines"], 32 * 40)
        return [raw[(i % 32) * 40:(i % 32) * 40 + 40].split(b"\0")[0].decode("ascii", "replace")
                for i in range(max(0, count - 32), count)]

    def pc():
        return cpu.state()["pc"]

    def in_stock():
        return lo <= pc() < hi

    def frame():
        return hash(cpu.oled_frame()[0])

    try:
        run(1500)
        cpu.gpio_input(3, 0, True)
        run(2500)
        result["steps"].append("enaga" if any(line.startswith("ENAGA ") for line in log()) else "no enaga")
        press(OK)                                        # the status page (no apps): OK, the menu
        press(DOWN); press(DOWN); press(OK)              # SETTINGS, USB DRIVE, STOCK FIRMWARE
        run(500)
        press(OK)                                        # the only file
        run(2000)
        result["log_before"] = [line for line in log() if line.startswith("STOCK")]
        if "STOCK READY" not in log():
            result["steps"].append("not ready")
            return result
        cpu.gpio_input(3, 0, False)                      # POWER pressed and held: the hand-over
        for _ in range(2000):
            run(1)
            if in_stock():
                break
        result["steps"].append("in stock" if in_stock() else f"not in stock (pc {pc():08x})")
        stash = cpu.read(STUB, STASH_END - STUB)
        script = cpu.read(*SCRIPT)
        run(1000)
        cpu.gpio_input(3, 0, True)
        run(6000)
        result["hold_after_start"] = bool(r32(cpu, 0x01E26064) >> 11 & 1)
        shot("1-started")
        before = frame()
        for key in (CLR, DOWN, DOWN, UP, MIXER, HOME):  # a notice cleared, the cursor moved, its main screens
            press(key, 400)
        result["screen_changed"] = frame() != before
        shot("2-keys")
        cpu.gpio_input(3, 0, False)                      # POWER held: switch it off, and keep holding
        for _ in range(5000):
            run(1)
            if not in_stock():                           # held by the PRU (its pc reads as the boot ROM's)
                break
        result["steps"].append(f"left stock at pc {pc():08x}")
        result["stash_kept"] = cpu.read(STUB, STASH_END - STUB) == stash
        result["script_kept"] = cpu.read(*SCRIPT) == script
        try:                                             # the stock firmware's options off for the bootloader and
            cpu.reserved_low_writes(False)               # Enaga: the write policy forbids the exception Enaga's
            cpu.reserved_low_reads(False)                # backstop unmasks
        except ValueError as e:
            result["emulator_limit"] = str(e)
            return result
        run(1500)
        cpu.gpio_input(3, 0, True)
        run(4000)
        result["log_after"] = log()
        result["back"] = "BACK FROM STOCK FIRMWARE" in result["log_after"]
    except RuntimeError as e:
        result["steps"].append(str(e))
    finally:
        cpu.close()
    return result


# GitHub's runner never has Sonicware's files or the unit's flash dump, and CI fails on any skip: there the round
# trip isn't collected at all. Elsewhere, missing files show as a skip.
@unittest.skipUnless(paths.emulator_present() and build_app.tools_present() and local_files(),
                     "needs ENAGA_EMULATOR in a smpltrek-re checkout with work/a4 and firmware/, and the toolchain")
class StockRoundTrip(unittest.TestCase):
    """Every firmware in Enaga's table, official and two palette-swapped, through the menu and back (round_trip):
    the bootloader starts Enaga from a unit's flash; the page lists the file and checks it; POWER held starts it,
    and its sections are where the DSP runs; it holds the power itself once POWER is let go; its screen answers
    keys (CyDrums is given its card content, without which it stops at BLANK MEDIA); POWER held switches it off,
    the PRU holds the DSP (nothing at STUB or in its script written meanwhile), puts the bootloader back, and Enaga
    starts and says it came back. Not checked: sound. With no project loaded these firmwares play silence from a
    clean start too (pads, PLAY); 3.2.174 playing a built project after the hand-over is in docs/design.md."""

    def test_every_firmware_goes_and_comes_back(self):
        import os
        from concurrent.futures import ProcessPoolExecutor
        from emulate import firmware_build
        fw = firmware_build.build()
        jobs = [(label, data, fw["image"], fw["symbols"], str(paths.BUILD / "stock" / str(i)))
                for i, (label, data) in enumerate(firmwares())]
        with ProcessPoolExecutor(max_workers=min(len(jobs), os.cpu_count() or 4)) as pool:
            results = list(pool.map(round_trip, jobs))
        limits = [r["emulator_limit"] for r in results if "emulator_limit" in r]
        if limits:
            self.skipTest("the emulator can't switch its reserved-low policy off once the firmware has handed back "
                          f"(smpltrek-re: {limits[0]}); every step before that: "
                          + ", ".join(f'{r["label"]}: {r["steps"]}' for r in results))
        for r in results:
            with self.subTest(firmware=r["label"]):
                self.assertEqual(r["steps"][:2], ["enaga", "in stock"], r)
                self.assertTrue(r.get("hold_after_start"), r)   # r["steps"] ends with why the emulator stopped
                self.assertTrue(r.get("screen_changed"), r)
                self.assertTrue(r.get("stash_kept") and r.get("script_kept"), r)
                self.assertTrue(r.get("back"), r)


if os.environ.get("CI") and not local_files():
    del StockRoundTrip


if __name__ == "__main__":
    unittest.main()
