#!/usr/bin/env python3
"""Apps in a web page, without a unit or the emulator: each app compiled to WebAssembly with the stand-in host
(runtime/host/host.cpp, web.cpp) and played on the site's Try page (website/static/try).

    python3 -B tools/web.py examples/synth ~/my-app --serve          # then open http://127.0.0.1:8767/try/
    python3 -B tools/web.py examples/sampler --file /SAMPLES/Kick.wav=kick.wav    # files on every app's card
    python3 -B tools/web.py --published website/static/apps/builds   # the site's job, after tools/catalogue.py

With app folders it writes a folder of static files, build/web/site, that any web server can serve: the page is try/.
With --published it builds every app on the Apps page from the source at its release's tag, writes the modules beside
the list (web/) and names each in the list's "web". An app that doesn't build has the reason in "web_skipped" instead,
and the pages don't offer it. An app whose source isn't one folder is built as catalogue/web.json says. Nothing of a
repository is run, only compiled: of its manifest's "build" flags, only gcc's -D are used.

Needs Emscripten: em++ on the PATH, or $EMSDK, or ~/emsdk. An app's code, the DSP library and the firmware's text
drawing are the same sources a unit runs; the audio load, the Enaga menu, the audio input, MIDI and a worker job's
slices are not here.
"""
import argparse
import functools
import hashlib
import http.server
import io
import json
import os
import shutil
import signal
import subprocess
import sys
import tarfile
import urllib.error
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_app  # noqa: E402
import objcache  # noqa: E402
import paths  # noqa: E402

INCLUDE = paths.ROOT / "include"
RUNTIME = paths.ROOT / "runtime"
FIRMWARE = paths.ROOT / "firmware"
STATIC = paths.ROOT / "website" / "static"
WORK = paths.BUILD / "web"
RECIPES = paths.ROOT / "catalogue" / "web.json"
SOURCE_MAX, UNPACKED_MAX = 128 * 1024 * 1024, 512 * 1024 * 1024   # bytes of a published app's repository
BUILD_SECONDS = 300                                                # for a published app
COMMON = ["-O2", "-msimd128", "-Wall", "-Wextra", f"-I{INCLUDE}"]
LINK = ["-O2", "-sSTANDALONE_WASM", "--no-entry", "-sALLOW_MEMORY_GROWTH", "-sINITIAL_MEMORY=32MB",
        "-sMAXIMUM_MEMORY=256MB", "-sSTACK_SIZE=1MB"]


def emscripten():
    """The folder with emcc and em++, or None."""
    found = shutil.which("em++")
    if found:
        return Path(found).parent
    for sdk in filter(None, [os.environ.get("EMSDK"), Path.home() / "emsdk"]):
        folder = Path(sdk) / "upstream" / "emscripten"
        if (folder / "em++").exists():
            return folder
    return None


def sources(app, folders=("",)):
    """(file, extra flags) for everything an app's module is made of: the stand-in host first, so it is constructed
    before anything of the app's. The app's own are in `folders` of it, each also an include path."""
    app = Path(app).resolve()
    roots = [app / f for f in folders]
    own = [src for root in roots for src in build_app.app_sources(root)]
    if not own:
        raise ValueError(f"no sources in {app}")
    flags = build_app.file_flags(app, own) if len(roots) == 1 and roots[0] == app else {}
    include = [f"-I{root}" for root in roots]
    return [(RUNTIME / "host" / "host.cpp", []), (RUNTIME / "host" / "web.cpp", []),
            (FIRMWARE / "hal" / "gfx.c", [f"-I{FIRMWARE / 'include'}"]),
            *((src, []) for src in sorted((RUNTIME / "dsp").glob("*.c"))),
            *((src, [*include, *(["-fno-exceptions", "-fno-rtti"] if src.suffix == ".cpp" else []),
                     *(f for f in flags.get(src, {}).get("gcc", []) if f.startswith("-D"))]) for src in own)]


def build(app, out, folders=("",)):
    """The app's module, out/app.wasm, from `folders` of it. Raises CalledProcessError if a compile fails."""
    app, out = Path(app).resolve(), Path(out)
    tools = emscripten()
    if tools is None:
        raise RuntimeError("Emscripten not found: put em++ on the PATH, or set EMSDK")
    files = sources(app, folders)
    out.mkdir(parents=True, exist_ok=True)

    def compile_one(job):
        i, (src, extra) = job
        c = src.suffix == ".c"
        obj = out / f"{i:03d}-{src.name}.o"
        cmd = [tools / ("emcc" if c else "em++"), "-std=gnu11" if c else "-std=c++20", *COMMON, *extra, "-c", "-o", obj, src]
        return objcache.compile(cmd, cmd[0], obj, out, "gcc")

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        objects = list(pool.map(compile_one, enumerate(files)))
    wasm = out / "app.wasm"
    subprocess.run([str(a) for a in (tools / "em++", *LINK, *objects, "-o", wasm)], check=True)
    return wasm


def place(folder, wasm, builds):
    """The module copied beside the list, as the list's "web" names it."""
    data = Path(wasm).read_bytes()
    file = f"web/{folder}-{hashlib.sha256(data).hexdigest()[:12]}.wasm"
    (builds / "web").mkdir(parents=True, exist_ok=True)
    (builds / file).write_bytes(data)
    return {"file": file, "size": len(data)}


def site(apps, files=(), out=WORK / "site"):
    """The page with `apps` (folders) to choose from, each with `files` ((card path, local file) pairs) on its card."""
    out = Path(out)
    shutil.rmtree(out, ignore_errors=True)
    for name in ("try", "shared", "connect", "img"):
        shutil.copytree(STATIC / name, out / name)
    builds = out / "apps" / "builds"
    (builds / "data").mkdir(parents=True)
    card = []
    for i, (path, local) in enumerate(files):
        shutil.copyfile(local, builds / "data" / str(i))
        card.append({"path": path, "file": f"data/{i}"})
    listed = []
    for app in apps:
        app = Path(app).resolve()
        wasm = build(app, WORK / app.name)
        about = build_app.find_manifest(app) or {}
        folder = about.get("folder", app.name)
        listed.append({"folder": folder, "name": about.get("name", app.name), "summary": about.get("summary", ""),
                       "files": card, "web": place(folder, wasm, builds)})
        print(f"{app.name}: {wasm.stat().st_size} bytes")
    (builds / "index.json").write_text(json.dumps({"apps": listed}, indent=1) + "\n")
    return out


def fetch_source(repo, tag):
    """A repository at a tag, as GitHub's .tar.gz."""
    url = f"https://codeload.github.com/{repo}/tar.gz/refs/tags/{urllib.parse.quote(tag)}"
    request = urllib.request.Request(url, headers={"User-Agent": "enaga-apps-page"})
    with urllib.request.urlopen(request, timeout=60) as r:
        data = r.read(SOURCE_MAX + 1)
    if len(data) > SOURCE_MAX:
        raise ValueError(f"its source is over {SOURCE_MAX // 2**20} MiB")
    return data


def unpack(data, out):
    """The archive in `out`, nothing of it outside; returns its one top folder."""
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        total = 0
        for member in tar:
            total += member.size
            if total > UNPACKED_MAX:
                raise ValueError(f"its source unpacks to over {UNPACKED_MAX // 2**20} MiB")
            try:
                tar.extract(member, out, filter="data")
            except tarfile.FilterError:              # a link that leads outside, say: left out
                pass
    top, = out.iterdir()
    return top


def build_apart(app, out, folders):
    """build() in a process of its own, stopped with its compilers after BUILD_SECONDS."""
    command = [sys.executable, "-B", str(Path(__file__).resolve()), "--module", str(out), *map(str, (app, *folders))]
    with subprocess.Popen(command, start_new_session=True) as p:
        try:
            code = p.wait(BUILD_SECONDS)
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, signal.SIGKILL)
            raise ValueError(f"not built after {BUILD_SECONDS} s") from None
    if code:
        raise ValueError("it doesn't compile to WebAssembly")
    return Path(out) / "app.wasm"


def published(builds, fetch=fetch_source, say=print):
    """The modules of the apps in builds/index.json (tools/catalogue.py), built and named there."""
    if emscripten() is None:
        raise RuntimeError("Emscripten not found: put em++ on the PATH, or set EMSDK")
    builds = Path(builds)
    index = json.loads((builds / "index.json").read_text())
    recipes = json.loads(RECIPES.read_text())["sources"]
    repos = {}
    for app in index["apps"]:
        key, folder = (app["repo"], app["version"]), app["folder"]
        try:
            if key not in repos:
                repos[key] = unpack(fetch(*key), WORK / "published" / f"source-{len(repos)}")
            folders = recipes.get(app["repo"], {}).get(folder, [""])
            wasm = build_apart(repos[key] / app["path"], WORK / "published" / folder, folders)
            app["web"] = place(folder, wasm, builds)
            say(f"  {folder}: {app['web']['size']} bytes")
        except (ValueError, OSError, tarfile.TarError) as error:      # a URLError is an OSError
            app["web_skipped"] = str(error)
            say(f"::warning::{app['repo']} {app['version']} {folder} isn't on the Try page: {error}")
    (builds / "index.json").write_text(json.dumps(index, indent=1) + "\n")
    return index


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("app_dirs", type=Path, nargs="*", help="app folders")
    ap.add_argument("--file", action="append", default=[], metavar="CARD_PATH=LOCAL", help="a file on the apps' card")
    ap.add_argument("--serve", action="store_true", help="serve the page on this computer until Ctrl-C")
    ap.add_argument("--port", type=int, default=8767)
    ap.add_argument("--published", type=Path, metavar="BUILDS", help="build the Apps page's apps, listed in BUILDS/index.json")
    ap.add_argument("--module", type=Path, metavar="OUT", help=argparse.SUPPRESS)     # build_apart: APP [FOLDER...]
    args = ap.parse_args(argv)
    if not args.app_dirs and not args.published:
        ap.error("name an app folder, or --published")
    try:
        if args.module:
            build(args.app_dirs[0], args.module, [str(f) for f in args.app_dirs[1:]] or [""])
            return 0
        if args.published:
            published(args.published)
            return 0
        out = site(args.app_dirs, [f.split("=", 1) for f in args.file])
    except (RuntimeError, ValueError, OSError) as error:
        print(f"web: {error}", file=sys.stderr)
        return 2
    except subprocess.CalledProcessError:          # the compiler has said why
        print("web: the build failed", file=sys.stderr)
        return 2
    print(f"page: {out / 'try'}")
    if args.serve:
        print(f"open http://127.0.0.1:{args.port}/try/ (Ctrl-C stops)", flush=True)
        handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=out)
        try:
            http.server.ThreadingHTTPServer(("127.0.0.1", args.port), handler).serve_forever()
        except KeyboardInterrupt:
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
