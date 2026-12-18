"""files::space on the emulator (abi.h card_space; firmware/kernel/files.c files_space): tests/apps/space asks for the
card's free space on FAT and exFAT cards of several sizes, then saves 1 MiB and removes it. The free space must be
what FatFs on the PC finds on the same image, and move by the file's clusters.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_card_space
"""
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


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class CardSpace(unittest.TestCase):
    def test_free_space_matches_the_card_and_follows_a_file(self):
        from emulate import Emulation
        package = build_app.build(HERE / "apps" / "space", paths.BUILD / "apps" / "space", "SPACE")["package"]
        for mib, fs in ((16, "fat"), (512, "fat"), (64, "exfat")):
            with self.subTest(card=f"{mib} MiB {fs}"), tempfile.TemporaryDirectory() as d:
                image = Path(d) / "card.img"
                card.make(image, mib, fs, {"/ENAGA/APPS/SPACE/APP.ENA": package})
                expected = card.free(image) // 1024
                with Emulation() as emu:
                    emu.cpu.sd_load(image.read_bytes())
                    for _ in range(200):
                        self.assertIsNone(emu.run(20 * MS)["error"])
                        log = emu.report()["log"]
                        if "SPACE DONE" in log:
                            break
                rows = [list(map(int, line.split()[1:])) for line in log if line.startswith("SPACE ") and line != "SPACE DONE"]
                self.assertEqual(len(rows), 3, log)
                (r0, free0, total), (r1, free1, _), (r2, free2, _) = rows
                self.assertEqual((r0, r1, r2), (0, 0, 0))
                self.assertTrue(mib * 1024 * 0.9 < total <= mib * 1024, total)
                # Enaga writes its boot record before the app asks, and the save makes the app's folder: a few clusters.
                self.assertTrue(0 <= expected - free0 < 64, (expected, free0))
                self.assertTrue(1024 <= free0 - free1 < 1024 + 64, (free0, free1))
                self.assertTrue(0 <= free0 - free2 < 64, (free0, free2))      # the file's clusters back


if __name__ == "__main__":
    unittest.main()
