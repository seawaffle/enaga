"""Apps as WebAssembly (tools/web.py, runtime/host/web.cpp): the same input gives the same samples and the same
screen, bit for bit, as the same code built for this PC by g++, and an app that fails is stopped with its reason.
Needs Emscripten, Node and g++; the page itself (website/static/try) is not covered.

    python3 -B -m unittest tests.test_web
"""
import io
import json
import math
import shutil
import struct
import subprocess
import sys
import tarfile
import unittest
from unittest import mock
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "tools"))

import paths  # noqa: E402
import web  # noqa: E402

WORK = paths.BUILD / "web-test"
F1, OK, STEP1 = 19, 23, 32

CRASH = """#include <enaga/app.hpp>
class Crash : public enaga::App {
    void on_key(int key, bool down) override {
        if (down && key == ENAGA_KEY_STEP1) enaga::fatal("OUT OF IDEAS");
    }
};
ENAGA_APP(Crash)
"""


STOPS = """#include <enaga/app.hpp>
class Stops : public enaga::App {
    void update(uint32_t ms) override { if (ms > 2000) enaga::fatal("NO IDEAS"); }
};
ENAGA_APP(Stops)
"""
HANGS = """#include <enaga/app.hpp>
class Hangs : public enaga::App {
    volatile int n_ = 0;
    void update(uint32_t) override { for (;;) n_ = n_ + 1; }
};
ENAGA_APP(Hangs)
"""
NEEDS = """#include <enaga/app.hpp>
#include <enaga/files.hpp>
class Needs : public enaga::App {
    bool init() override { char c[8]; if (enaga::files::read_all("/ENAGA/DATA/TEST/KIT.TXT", c, sizeof c) <= 0) enaga::fatal("NO KIT"); return true; }
};
ENAGA_APP(Needs)
"""
PARTS = {"enaga-app.json": "{}", "core/level.hpp": "float level();\n", "core/level.cpp": "float level() { return LEVEL; }\n",
         "app/app.cpp": """#include "level.hpp"
#include <enaga/app.hpp>
class Parts : public enaga::App {
    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = level();
    }
};
ENAGA_APP(Parts)
"""}


def archive(files, link=None):
    """A repository as GitHub gives it: one top folder, .tar.gz."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:gz") as tar:
        for path, text in files.items():
            member = tarfile.TarInfo("repo-1.0.0/" + path)
            member.size = len(text)
            tar.addfile(member, io.BytesIO(text.encode()))
        if link:
            member = tarfile.TarInfo("repo-1.0.0/" + link[0])
            member.type, member.linkname = tarfile.SYMTYPE, link[1]
            tar.addfile(member)
    return out.getvalue()


def wav(path, frames=20000):
    data = b"".join(struct.pack("<h", round(16000 * math.sin(i * i / 4e5))) for i in range(frames))
    path.write_bytes(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " +
                     struct.pack("<IHHIIHH", 16, 1, 1, 44100, 88200, 2, 16) + b"data" + struct.pack("<I", len(data)) + data)


def native(app, out):
    """web.cpp, the stand-in host and the app by gcc and g++, with tests/web/native.cpp to drive it."""
    out.mkdir(parents=True, exist_ok=True)
    objects = []
    for i, (src, extra) in enumerate([*web.sources(app), (HERE / "web" / "native.cpp", [])]):
        c = src.suffix == ".c"
        objects.append(out / f"{i:03d}.o")
        subprocess.run([str(a) for a in ("gcc" if c else "g++", "-std=gnu11" if c else "-std=c++20", "-O2",
                                         f"-I{web.INCLUDE}", *extra, "-c", "-o", objects[-1], src)], check=True)
    subprocess.run(["g++", *map(str, objects), "-lm", "-o", str(out / "app")], check=True)
    return out / "app"


@unittest.skipUnless(web.emscripten() and shutil.which("node") and shutil.which("g++"), "needs Emscripten, Node and g++")
class Web(unittest.TestCase):
    def wasm(self, app, script):
        out = WORK / app.name
        module = web.build(app, out / "wasm")
        result = subprocess.run(["node", str(HERE / "web" / "render.mjs"), str(module), str(out / "wasm.raw")],
                                input=script, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        return (out / "wasm.raw").read_bytes(), result.stdout

    def same(self, app, script, blocks):
        """Both builds give the same bytes; returns the peak of the last `blocks` blocks, which end the script."""
        app = ROOT / "examples" / app
        got, _ = self.wasm(app, script)
        program = native(app, WORK / app.name / "native")
        subprocess.run([str(program), str(WORK / app.name / "native.raw")], input=script, text=True, check=True,
                       capture_output=True)
        self.assertEqual(len(got), (WORK / app.name / "native.raw").stat().st_size)
        self.assertTrue(got == (WORK / app.name / "native.raw").read_bytes(), "the samples or the screen differ")
        sound = got[-512 * blocks:]
        return max(map(abs, struct.unpack(f"<{len(sound) // 4}f", sound)))

    def test_tone(self):
        self.assertAlmostEqual(self.same("tone", f"start\nblocks 50\nkey {STEP1} 1\ncanvas\nblocks 200\n", 200), 0.25, 3)

    def test_synth(self):
        script = "start\nblocks 50\npad 0 100\npad 7 127\nblocks 800\nturn 0 5\nblocks 400\npad 0 0\ncanvas\nblocks 400\n"
        self.assertGreater(self.same("synth", script, 400), 0.05)

    def test_sampler_loads_a_file_and_plays_it(self):
        WORK.mkdir(parents=True, exist_ok=True)
        wav(WORK / "kick.wav")
        script = (f"file /SAMPLES/Kick.wav {WORK / 'kick.wav'}\nstart\nblocks 50\nkey {F1} 1\nkey {F1} 0\nblocks 100\n"
                  f"key {OK} 1\nkey {OK} 0\nblocks 200\ncanvas\npad 0 127\nblocks 300\n")
        self.assertGreater(self.same("sampler", script, 300), 0.1)

    def test_fatal_stops_the_app_with_its_reason(self):
        app = WORK / "crash"
        app.mkdir(parents=True, exist_ok=True)
        (app / "app.cpp").write_text(CRASH)
        _, log = self.wasm(app, f"start\nblocks 5\nkey {STEP1} 1\nblocks 5\n")
        self.assertIn("stopped: OUT OF IDEAS", log)
        self.assertEqual(log.count("time:"), 1)           # nothing ran after it

    def test_the_site_job_builds_the_listed_apps(self):
        """--published: an app in one folder, one in several with a recipe, and the ones that can't be built."""
        builds = WORK / "published-site"
        shutil.rmtree(builds, ignore_errors=True)
        builds.mkdir(parents=True)
        define = {"enaga": "0.6.0", "apps": [{"folder": "FLAT", "name": "Flat", "kind": "tool", "summary": "s",
                                              "description": "d", "path": "app", "build": {"gcc": {"*": ["-DLEVEL=0.5f"]}}}]}
        flat = {"enaga-app.json": json.dumps(define), "app/app.cpp": PARTS["app/app.cpp"],
                "app/level.hpp": PARTS["core/level.hpp"], "app/level.cpp": PARTS["core/level.cpp"]}
        parts = {**PARTS, "core/level.hpp": "#define LEVEL 0.25f\nfloat level();\n",
                 "core/level.cpp": '#include "level.hpp"\n' + PARTS["core/level.cpp"], "tools/other.cpp": "not C++"}
        repos = {"a/flat": archive(flat), "b/parts": archive(parts, link=("core/out.cpp", "/etc/passwd")),
                 "c/broken": archive({"app.cpp": "#error no"}), "d/empty": archive({"README.md": ""}),
                 "f/stops": archive({"app.cpp": STOPS}), "g/hangs": archive({"app.cpp": HANGS}),
                 "h/needs": archive({"app.cpp": NEEDS})}
        fetched = []

        def fetch(repo, tag):
            fetched.append(repo)
            if repo not in repos:
                raise OSError("no such repository")
            return repos[repo]

        listed = [{"repo": r, "version": "v1.0.0", "folder": r[2:].upper(), "path": "app" if r == "a/flat" else ".",
                   "builds": {"0.6.0": {"sha256": r}}, "files": []} for r in (*repos, "e/gone")]
        (builds / "kit.txt").write_text("here")
        listed[6]["files"] = [{"path": "KIT.TXT", "file": "kit.txt", "sha256": "1"}]
        self.assertEqual(listed[6]["repo"], "h/needs")
        kept = WORK / "kept"
        shutil.rmtree(kept, ignore_errors=True)

        def run():
            (builds / "index.json").write_text(json.dumps({"apps": listed}))
            fetched.clear()
            with mock.patch.object(web, "RECIPES", recipes), mock.patch.object(web, "CHECK_LIMIT", 10):
                web.published(builds, fetch, say=lambda *_: None, kept=kept)
            return {a["folder"]: a for a in json.loads((builds / "index.json").read_text())["apps"]}
        recipes = WORK / "recipes.json"
        recipes.write_text(json.dumps({"sources": {"b/parts": {"PARTS": ["core", "app"]}}}))
        apps = run()
        for folder, level in (("FLAT", 0.5), ("PARTS", 0.25)):
            module, raw = builds / apps[folder]["web"]["file"], WORK / "published.raw"
            subprocess.run(["node", str(HERE / "web" / "render.mjs"), str(module), str(raw)], input="start\nblocks 1\n",
                           text=True, check=True, capture_output=True)
            self.assertEqual(struct.unpack("<128f", raw.read_bytes()), (level,) * 128)
        self.assertIn("web", apps["NEEDS"])                          # it stops without its data file
        for folder, why in (("BROKEN", "compile"), ("EMPTY", "compile"), ("GONE", "no such repository"),
                            ("STOPS", "it stops when it starts: NO IDEAS"), ("HANGS", "it hangs")):
            self.assertNotIn("web", apps[folder])
            self.assertIn(why, apps[folder]["web_skipped"])

        self.assertEqual(run(), apps)                                # again: only the failed download is tried
        self.assertEqual(fetched, ["e/gone"])
        listed[0]["builds"]["0.6.0"]["sha256"] = "another package"   # a new release of one: only it is built
        del listed[3]
        self.assertEqual(run()["FLAT"], {**apps["FLAT"], "builds": listed[0]["builds"]})
        self.assertEqual(fetched, ["a/flat", "e/gone"])
        self.assertEqual(len(list(kept.iterdir())), 6)               # d/empty's and the old a/flat's are gone

    def test_the_recipes_read(self):
        for repo, apps in json.loads(web.RECIPES.read_text())["sources"].items():
            self.assertRegex(repo, r"^[^/]+/[^/]+$")
            self.assertTrue(all(isinstance(folders, list) and folders for folders in apps.values()))


if __name__ == "__main__":
    unittest.main()
