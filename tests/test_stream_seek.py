"""Stream seeks on the emulator (abi.h stream_seek; firmware/kernel/files.c seek_step): tests/apps/seek moves one
playback stream about a 4 MiB file whose every word holds its own offset, and checks where each read lands. The
file's clusters are mapped once (FatFs's fast seek: after the open's first fill, or at a seek before it), so the
seeks read no FAT sector.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_stream_seek
"""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import card  # noqa: E402
import paths  # noqa: E402

MS = 372_000
PATTERN = b"".join(struct.pack("<I", offset) for offset in range(0, 4 << 20, 4))
EXPECTED = {
    "open": 0, "open_at": 1000,
    "far_seek": 0, "far_state": 0, "far_read_now": 0, "far_underruns": 0, "far_at": 3 << 20,
    "first_seek": 0, "second_seek": 0, "twice_at": 2 << 20,
    "past_seek": 0, "past_state": 2,
    "back_seek": 0, "back_at": 4,
    "create": 0, "seek_recording": -10, "seek_closed": -10,
}


def fat_sectors(image):
    """The card's FAT sectors (both copies), from its first partition's boot sector."""
    data = image.read_bytes()
    start = struct.unpack_from("<I", data, 0x1C6)[0]
    boot = data[start * 512:start * 512 + 512]
    reserved, fats = struct.unpack_from("<H", boot, 0x0E)[0], boot[0x10]
    per_fat = struct.unpack_from("<H", boot, 0x16)[0] or struct.unpack_from("<I", boot, 0x24)[0]
    first = start + reserved
    return range(first, first + fats * per_fat)


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class StreamSeek(unittest.TestCase):
    def test_seeks_land_where_asked_and_read_no_fat(self):
        from emulate import Emulation
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "card.img"
            package = build_app.build(HERE / "apps" / "seek", paths.BUILD / "apps" / "seek", "SEEK")["package"]
            card.make(image, 16, "fat", {"/SAMPLES/PAT.RAW": PATTERN, "/ENAGA/APPS/SEEK/APP.ENA": package})
            fat = fat_sectors(image)
            with Emulation() as emu:
                emu.cpu.sd_load(image.read_bytes())
                mark = done = None
                for _ in range(2000):                               # 5 ms at a time, up to 10 s
                    self.assertIsNone(emu.run(5 * MS)["error"])
                    log = emu.report()["log"]
                    if mark is None and "SEEK MARK" in log:
                        mark = emu.cpu.sd_log(0)[1]
                    if mark is not None and done is None and "SEEK DONE" in log:
                        done = emu.cpu.sd_log(0)[1]
                    if "SEEK SAVED" in log:
                        break
                self.assertIn("SEEK SAVED", log, log)
                rows = [r for r in emu.cpu.sd_log(mark)[0] if r["sequence"] < done]
                # A card this small is standard capacity, addressed in bytes, not sectors.
                sectors = [r["argument"] // 512 for r in rows if r["command"] in ("CMD17", "CMD18")]
                self.assertTrue(sectors)                            # the seeks did read the file
                self.assertEqual([n for n in sectors if n in fat], [], "FAT read while seeking")
                self.assertEqual(emu.word("map_count"), 1)          # the one stream's, made once, not at each seek
                image.write_bytes(emu.cpu.sd_read())
            results = dict(line.rsplit(" ", 1) for line in card.get(image, "/ENAGA/DATA/SEEK/RESULTS.TXT").decode().splitlines())
            self.assertEqual({k: int(v) for k, v in results.items()}, EXPECTED)


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class SeekBenchmark(unittest.TestCase):
    def test_b12_runs_through_on_the_emulator(self):
        """Benchmark B12's app (tests/apps/seekbench) end to end: it makes its files, then each line comes, the playing
        streams lose nothing, and the reopen phase's OPEN time is there. (The emulator's card has no real timing.)"""
        from emulate import Emulation
        with Emulation(HERE / "apps" / "seekbench", "SEEKBENCH", card_mib=128) as emu:
            for _ in range(200):                                        # up to 100 s
                self.assertIsNone(emu.run(500 * MS)["error"])
                log = emu.report()["log"]
                if "B12 done" in log:
                    break
        lines = [line for line in log if line.startswith("B12 ")]
        self.assertEqual([line.split()[1] for line in lines], ["start", "ready", "SEEK", "OPEN", "REOPEN", "BUSY", "SAVE", "done"], lines)
        fields = {line.split()[1]: line.split() for line in lines}
        self.assertEqual(fields["SEEK"][2], "40")
        self.assertEqual(len(fields["OPEN"]), 4)
        self.assertEqual(fields["REOPEN"][-2], "GAP")
        self.assertTrue(all(len(line) <= 39 for line in lines), lines)   # what the log keeps
        self.assertEqual(fields["BUSY"][fields["BUSY"].index("UND") + 1], "0")
        self.assertEqual(fields["SAVE"][fields["SAVE"].index("UND") + 1], "0")


if __name__ == "__main__":
    unittest.main()
