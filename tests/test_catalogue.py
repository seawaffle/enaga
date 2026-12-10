"""The Apps page's list (tools/catalogue.py, tools/enaga_app.py, tools/release_app.py), against a GitHub kept in
memory: what is listed, for which releases of Enaga, and what is left out and why. Enaga's own enaga-app.json is
valid, its "enaga" is this tree's version, and (with the toolchain) release_app.py builds its apps into packages the
checks accept.

    python3 -B -m unittest tests.test_catalogue
"""
import json
import re
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import catalogue  # noqa: E402
import enaga_app  # noqa: E402
import paths  # noqa: E402
import release_app  # noqa: E402

APP = {"folder": "GRAINCLOUD", "name": "Grain Cloud", "kind": "instrument", "summary": "Granular textures.",
       "description": "A longer paragraph."}


def package(name="Grain Cloud", abi=0, icon=True, payload=b"\x01\x02\x03\x04" * 64):
    header = enaga_app.HEADER.pack(enaga_app.MAGIC, enaga_app.HEADER.size, abi, enaga_app.BASE, len(payload), 0, 0,
                                   zlib.crc32(payload) & 0xFFFFFFFF, 1, enaga_app.FLAG_ICON if icon else 0,
                                   name.encode().ljust(24, b"\0"))
    return header + payload + (bytes(range(128)) if icon else b"")


PNG = enaga_app.icon_png(bytes(128), scale=2)       # 32 x 32


class FakeGitHub:
    """Repositories in memory, each with one release; Enaga's releases with their app interface."""

    def __init__(self, enaga_releases=(("v0.4.0", 0), ("v0.5.0", 0))):
        self.repos = {}
        self.enaga = [{"tag_name": t, "html_url": ""} for t, _ in enaga_releases]
        self.abi = dict(enaga_releases)

    def add(self, full_name, manifest, assets=None, files=None, created="2026-12-01", fork=False, licence="MIT",
            tag="v1.0.0"):
        owner = full_name.split("/")[0]
        self.repos[full_name] = {
            "full_name": full_name, "created_at": created, "fork": fork, "html_url": f"https://github.com/{full_name}",
            "owner": {"login": owner, "html_url": f"https://github.com/{owner}"},
            "license": {"spdx_id": licence} if licence else None,
            "release": {"tag": tag, "files": {enaga_app.MANIFEST: json.dumps(manifest).encode(), **(files or {})},
                        "assets": assets or {}}}

    def topic_repos(self):
        return [r for n, r in self.repos.items() if n != catalogue.ENAGA]

    def repo(self, full_name):
        return self.repos.get(full_name)

    def releases(self, full_name):
        return self.enaga

    def latest_release(self, full_name):
        rel = self.repos[full_name]["release"]
        return {"tag_name": rel["tag"], "html_url": "",
                "assets": [{"name": n, "browser_download_url": f"dl://{full_name}/{n}"} for n in rel["assets"]]}

    def file(self, full_name, ref, path):
        if full_name == catalogue.ENAGA and path == "tools/build_app.py":
            return f"ABI_VERSION = {self.abi[ref]}\n".encode() if ref in self.abi else None
        rel = self.repos[full_name]["release"]
        return rel["files"].get(path) if ref == rel["tag"] else None

    def download(self, url, limit=enaga_app.PACKAGE_MAX):
        full_name, name = url[len("dl://"):].rsplit("/", 1)
        data = self.repos[full_name]["release"]["assets"].get(name)
        return None if data is not None and len(data) > limit else data


def manifest(*apps, enaga="0.5.0"):
    return {"enaga": enaga, "apps": [dict(APP, **a) for a in apps] or [dict(APP)]}


def run(gh, blocked=None):
    """(index, files, {"owner/repo" or "owner/repo FOLDER": why skipped})"""
    index, files = catalogue.collect(gh, blocked or {}, lambda *_: None)
    skipped = {}
    for s in index["skipped"]:
        words = s["repo"].split(" ")
        skipped[words[0] if len(words) == 1 else f"{words[0]} {words[-1]}"] = s["why"]
    return index, files, skipped


class Manifest(unittest.TestCase):
    def test_a_good_manifest_passes(self):
        m = enaga_app.check_manifest(manifest({"path": "app", "thumbnail": "docs/screen.png", "licence": "MIT",
                                                   "documentation": "https://example.org/grains#manual"}))
        self.assertEqual(m["enaga"], (0, 5, 0))
        self.assertEqual(m["apps"][0]["path"], "app")
        self.assertEqual(enaga_app.check_manifest(manifest())["apps"][0]["path"], ".")

    def test_bad_manifests_are_refused(self):
        def bad(change):
            m = manifest()
            change(m)
            with self.assertRaises(enaga_app.Invalid):
                enaga_app.check_manifest(m)
        bad(lambda m: m.update(enaga="0.5"))
        bad(lambda m: m.update(extra=1))
        bad(lambda m: m.update(apps=[]))
        bad(lambda m: m["apps"][0].update(folder="grains"))            # lower case
        bad(lambda m: m["apps"][0].update(folder="G" * 32))            # 31 at most
        bad(lambda m: m["apps"][0].update(folder="A B"))
        bad(lambda m: m["apps"][0].update(name="x" * 24))
        bad(lambda m: m["apps"][0].update(kind="plugin"))
        bad(lambda m: m["apps"][0].update(summary=""))
        bad(lambda m: m["apps"][0].update(summary="x" * 121))
        bad(lambda m: m["apps"][0].update(description=" "))
        bad(lambda m: m["apps"][0].update(path="../elsewhere"))
        bad(lambda m: m["apps"][0].update(path="/abs"))
        bad(lambda m: m["apps"][0].update(thumbnail="screen.jpg"))
        bad(lambda m: m["apps"][0].update(colour="red"))
        bad(lambda m: m["apps"][0].update(documentation="http://example.org/manual"))    # https only
        bad(lambda m: m["apps"][0].update(documentation="javascript:alert(1)"))
        bad(lambda m: m["apps"][0].update(documentation="https://example.org/a b"))
        bad(lambda m: m["apps"][0].update(documentation="https://localhost"))
        bad(lambda m: m["apps"][0].update(documentation="https://example.org/" + "x" * 300))
        bad(lambda m: m["apps"][0].pop("description"))
        bad(lambda m: m["apps"].append(dict(APP)))                     # the same folder twice
        bad(lambda m: m["apps"][0].update(files=[{"path": "../x", "asset": "x"}]))
        bad(lambda m: m["apps"][0].update(files=[{"path": "a:b", "asset": "x"}]))
        bad(lambda m: m["apps"][0].update(files=[{"path": "KITS/", "asset": "x"}]))
        bad(lambda m: m["apps"][0].update(files=[{"path": "A", "asset": "x"}, {"path": "a", "asset": "y"}]))
        bad(lambda m: m["apps"][0].update(files=[{"path": "A", "asset": "x/y"}]))
        bad(lambda m: m["apps"][0].update(files=[{"path": "A"}]))
        bad(lambda m: m["apps"][0].update(files=[{"path": "x" * 190, "asset": "x"}]))
        bad(lambda m: m["apps"][0].update(files=[{"path": f"F{i}", "asset": "x"} for i in range(65)]))

    def test_a_31_character_folder_passes(self):
        enaga_app.check_manifest(manifest({"folder": "A" * 31}))


class Package(unittest.TestCase):
    def test_a_package_reads_back(self):
        info = enaga_app.check_package(package())
        self.assertEqual((info["name"], info["abi"], len(info["icon"])), ("Grain Cloud", 0, 128))
        self.assertIsNone(enaga_app.check_package(package(icon=False))["icon"])

    def test_damaged_packages_are_refused(self):
        good = package()
        for bad in (good[:-1], good + b"\0", b"XXXX" + good[4:], good[:70] + b"\xff" + good[71:], b"", good[:40]):
            with self.assertRaises(enaga_app.Invalid):
                enaga_app.check_package(bad)

    def test_thumbnails(self):
        self.assertEqual(enaga_app.check_png(PNG), (32, 32))
        self.assertEqual(enaga_app.check_png(enaga_app.icon_png(bytes(128))), (128, 128))
        for bad in (b"GIF89a" + bytes(40), PNG[:20], PNG[:16] + struct.pack(">II", 4096, 32) + PNG[24:]):
            with self.assertRaises(enaga_app.Invalid):
                enaga_app.check_png(bad)


class Listing(unittest.TestCase):
    def test_an_app_is_listed_for_its_release_and_later(self):
        gh = FakeGitHub((("v0.4.0", 0), ("v0.5.0", 0), ("v0.6.0", 0)))
        gh.add("someone/grains", manifest({"thumbnail": "screen.png"}), {"GRAINCLOUD.ENA": package()}, {"screen.png": PNG})
        index, files, _ = run(gh)
        self.assertEqual(index["releases"], ["0.4.0", "0.5.0", "0.6.0"])
        app, = index["apps"]
        self.assertEqual(sorted(app["builds"]), ["0.5.0", "0.6.0"])
        self.assertEqual((app["author"], app["licence"], app["source"]),
                         ("someone", "MIT", "https://github.com/someone/grains/tree/v1.0.0"))
        self.assertEqual((app["repo"], app["path"]), ("someone/grains", "."))      # tools/web.py builds from these
        self.assertEqual(files[app["builds"]["0.5.0"]["file"]], package())
        self.assertEqual(app["builds"]["0.5.0"]["crc32"], f"{int.from_bytes(package()[28:32], 'little'):08x}")
        self.assertEqual(files[app["screen"]], PNG)
        self.assertEqual(app["download"], "dl://someone/grains/GRAINCLOUD.ENA")
        self.assertEqual(app["documentation"], "")

    def test_a_documentation_link_is_listed(self):
        gh = FakeGitHub((("v0.5.0", 0),))
        gh.add("someone/grains", manifest({"documentation": "https://someone.github.io/grains/"}),
               {"GRAINCLOUD.ENA": package()})
        app, = run(gh)[0]["apps"]
        self.assertEqual(app["documentation"], "https://someone.github.io/grains/")

    def test_the_icon_stands_in_for_a_missing_thumbnail(self):
        gh = FakeGitHub()
        gh.add("a/one", manifest(), {"GRAINCLOUD.ENA": package()})
        gh.add("b/two", manifest({"folder": "PLAIN", "name": "Plain"}), {"PLAIN.ENA": package("Plain", icon=False)})
        index, files, _ = run(gh)
        shots = {a["folder"]: a["screen"] for a in index["apps"]}
        self.assertEqual(enaga_app.check_png(files[shots["GRAINCLOUD"]]), (128, 128))
        self.assertIsNone(shots["PLAIN"])

    def test_another_app_interface_is_not_offered(self):
        gh = FakeGitHub((("v0.5.0", 0), ("v0.6.0", 1)))
        gh.add("a/one", manifest(), {"GRAINCLOUD.ENA": package(abi=0)})
        gh.add("b/two", manifest({"folder": "NEW", "name": "New"}, enaga="0.6.0"), {"NEW.ENA": package("New", abi=1)})
        gh.add("c/three", manifest({"folder": "ODD", "name": "Odd"}, enaga="0.6.0"), {"ODD.ENA": package("Odd", abi=0)})
        index, _, skipped = run(gh)
        builds = {a["folder"]: sorted(a["builds"]) for a in index["apps"]}
        self.assertEqual(builds, {"GRAINCLOUD": ["0.5.0"], "NEW": ["0.6.0"]})
        self.assertIn("for none of", skipped["c/three ODD"])

    def test_what_is_left_out(self):
        gh = FakeGitHub()
        gh.add("x/blocked", manifest({"folder": "B1", "name": "B1"}), {"B1.ENA": package("B1")})
        gh.add("x/fork", manifest({"folder": "F1", "name": "F1"}), {"F1.ENA": package("F1")}, fork=True)
        gh.add("x/noasset", manifest({"folder": "N1", "name": "N1"}))
        gh.add("x/badname", manifest({"folder": "W1", "name": "W1"}), {"W1.ENA": package("Other")})
        gh.add("x/damaged", manifest({"folder": "D1", "name": "D1"}), {"D1.ENA": package("D1")[:-3]})
        gh.add("x/nothumb", manifest({"folder": "T1", "name": "T1", "thumbnail": "s.png"}), {"T1.ENA": package("T1")})
        gh.add("x/badjson", {"enaga": "soon"})
        gh.add("x/old", manifest({"folder": "O1", "name": "O1"}, enaga="0.3.0"), {"O1.ENA": package("O1")})
        index, _, skipped = run(gh, {"x/blocked": "spam"})
        self.assertEqual([a["folder"] for a in index["apps"]], ["O1"])     # 0.3.0's SDK, same interface: runs on 0.4.0 on
        self.assertEqual(skipped["x/blocked"], "blocked: spam")
        self.assertEqual(skipped["x/fork"], "a fork")
        self.assertIn("no N1.ENA", skipped["x/noasset N1"])
        self.assertIn("named 'Other'", skipped["x/badname W1"])
        self.assertIn("size", skipped["x/damaged D1"])
        self.assertIn("no thumbnail", skipped["x/nothumb T1"])
        self.assertIn("enaga", skipped["x/badjson"])
        self.assertEqual(len(index["skipped"]), 7)

    def test_data_files_are_copied_with_the_app(self):
        gh = FakeGitHub()
        files = [{"path": "KITS/808 Kick.wav", "asset": "kick.wav"}, {"path": "README.TXT", "asset": "readme.txt"}]
        gh.add("a/drums", manifest({"files": files}), {"GRAINCLOUD.ENA": package(), "kick.wav": b"RIFF" * 100,
                                                       "readme.txt": b"hello"})
        gh.add("b/missing", manifest({"folder": "MISS", "name": "Miss", "files": [{"path": "A", "asset": "a.bin"}]}),
               {"MISS.ENA": package("Miss")})
        gh.add("c/big", manifest({"folder": "BIG", "name": "Big", "files": [{"path": "A", "asset": "a.bin"},
                                                                          {"path": "B", "asset": "b.bin"},
                                                                          {"path": "C", "asset": "c.bin"}]}),
               {"BIG.ENA": package("Big"), **{n: bytes(12 * 2**20) for n in ("a.bin", "b.bin", "c.bin")}})
        index, out, skipped = run(gh)
        app, = index["apps"]
        self.assertEqual([(f["path"], f["size"]) for f in app["files"]], [("KITS/808 Kick.wav", 400), ("README.TXT", 5)])
        self.assertEqual(out[app["files"][0]["file"]], b"RIFF" * 100)
        self.assertIn("no a.bin", skipped["b/missing MISS"])
        self.assertIn("over 32 MiB", skipped["c/big BIG"])

    def test_the_older_repository_keeps_a_folder(self):
        gh = FakeGitHub()
        gh.add("new/copy", manifest(), {"GRAINCLOUD.ENA": package()}, created="2026-12-02")
        gh.add("old/first", manifest(), {"GRAINCLOUD.ENA": package()}, created="2026-11-01")
        index, _, skipped = run(gh)
        self.assertEqual([a["author"] for a in index["apps"]], ["old"])
        self.assertIn("old/first's", skipped["new/copy GRAINCLOUD"])

    def test_enagas_own_apps_come_first_and_keep_their_folders(self):
        gh = FakeGitHub()
        gh.add("zz/early", manifest({"folder": "SYNTH", "name": "Synth"}), {"SYNTH.ENA": package("Synth")},
               created="2020-01-01")
        gh.add("aa/game", manifest({"folder": "PONG", "name": "Pong", "kind": "game"}), {"PONG.ENA": package("Pong")})
        gh.add(catalogue.ENAGA, manifest({"folder": "SYNTH", "name": "Synth"}), {"SYNTH.ENA": package("Synth")},
               created="2026-11-01", tag="v0.5.0")
        index, _, skipped = run(gh)
        self.assertEqual([(a["folder"], a["author"]) for a in index["apps"]],
                         [("SYNTH", "The Enaga project"), ("PONG", "aa")])
        self.assertIn("seawaffle/enaga's", skipped["zz/early SYNTH"])

    def test_the_site_writes_the_index_and_copies(self):
        gh = FakeGitHub()
        gh.add("a/one", manifest(), {"GRAINCLOUD.ENA": package()})
        with tempfile.TemporaryDirectory() as out:
            index = catalogue.site(out, gh, say=lambda *_: None)
            on_disk = json.loads((Path(out) / "index.json").read_text())
            self.assertEqual(on_disk["apps"][0]["folder"], "GRAINCLOUD")
            build = index["apps"][0]["builds"]["0.5.0"]
            self.assertEqual((Path(out) / build["file"]).read_bytes(), package())


class EnagasOwn(unittest.TestCase):
    def test_the_manifest_is_valid_and_names_this_release(self):
        m = release_app.check(paths.ROOT)
        self.assertEqual([a["folder"] for a in m["apps"]], ["SYNTH", "SAMPLER"])
        version = re.search(r"^VERSION = \((\d+), (\d+), (\d+)\)", (paths.ROOT / "firmware/build.py").read_text(), re.M)
        self.assertEqual(m["enaga"], tuple(map(int, version.groups())),
                         "enaga-app.json's enaga must follow firmware/build.py's VERSION")

    def test_the_template_manifest_is_valid_and_names_this_release(self):
        m = release_app.check(paths.ROOT / "template")
        self.assertEqual(m["enaga"], release_app.sdk_version(), "template/enaga-app.json's enaga must follow VERSION")

    def test_the_blocklist_reads(self):
        self.assertIsInstance(catalogue.blocklist(), dict)

    @unittest.skipUnless(build_app.tools_present(), "needs the toolchain")
    def test_release_app_builds_packages_the_page_accepts(self):
        with tempfile.TemporaryDirectory() as out:
            self.assertEqual(release_app.main([str(paths.ROOT), "-o", out]), 0)
            for app in release_app.check(paths.ROOT)["apps"]:
                info = enaga_app.check_package((Path(out) / f"{app['folder']}.ENA").read_bytes())
                self.assertEqual((info["name"], info["abi"]), (app["name"], build_app.ABI_VERSION))


if __name__ == "__main__":
    unittest.main()
