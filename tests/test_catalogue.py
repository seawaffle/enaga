"""The app catalogue (catalogue/*.json, tools/catalogue.py): every entry is valid and its app starts on the emulator,
and the checks refuse the entries they should (a folder that isn't the file's name, a bad kind, a commit that isn't
a full hash, a path out of the repository, a repository without a commit, unknown fields).

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_catalogue
"""
import copy
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import catalogue  # noqa: E402
import paths  # noqa: E402

GOOD = {
    "name": "Grain Cloud", "folder": "GRAINS", "author": "Someone", "licence": "MIT", "kind": "instrument",
    "summary": "Granular textures.", "description": "A longer paragraph.",
    "source": {"repo": "https://github.com/someone/grains", "commit": "4b825dc642cb6eb9a060e54bf8d69288fbee4904", "path": "."},
}


class Entries(unittest.TestCase):
    def test_the_catalogue_is_valid(self):
        entries = catalogue.load()
        self.assertGreaterEqual(len(entries), 5)
        self.assertIn("SYNTH", [e["folder"] for e in entries])

    def test_a_good_outside_entry_passes(self):
        catalogue.check_entry(copy.deepcopy(GOOD), "GRAINS")

    def test_bad_entries_are_refused(self):
        def bad(change, stem="GRAINS"):
            entry = copy.deepcopy(GOOD)
            change(entry)
            with self.assertRaises(catalogue.Invalid):
                catalogue.check_entry(entry, stem)
        bad(lambda e: None, stem="OTHER")                                   # the file's name
        bad(lambda e: e.update(folder="grains"), stem="grains")             # lower case
        bad(lambda e: e.update(kind="plugin"))
        bad(lambda e: e.update(name="x" * 24))
        bad(lambda e: e.update(summary=""))
        bad(lambda e: e.update(extra=1))
        bad(lambda e: e["source"].update(commit="4b825dc"))                 # not a full hash
        bad(lambda e: e["source"].update(path="../elsewhere"))
        bad(lambda e: e["source"].update(repo="git@github.com:someone/grains"))
        bad(lambda e: e["source"].pop("commit"))                            # a repository needs its commit
        bad(lambda e: e.update(source={"path": "no/such/folder"}))          # in this repository: must exist
        bad(lambda e: e.pop("licence"))

    def test_an_entry_from_this_repository_needs_only_a_path(self):
        entry = copy.deepcopy(GOOD)
        entry["source"] = {"path": "examples/tone"}
        catalogue.check_entry(entry, "GRAINS")
        self.assertEqual(catalogue.source_url(entry, "v0.4.0"), "https://github.com/seawaffle/enaga/tree/v0.4.0/examples/tone")


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class OnTheEmulator(unittest.TestCase):
    def test_every_app_starts(self):
        lines = []
        self.assertEqual(catalogue.check(say=lines.append), [], lines)


if __name__ == "__main__":
    unittest.main()
