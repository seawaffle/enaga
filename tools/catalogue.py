#!/usr/bin/env python3
"""The app catalogue (catalogue/*.json) for the site's Apps page: checks the entries, builds each app from its source
for each release of Enaga, runs it on the emulator, and writes what the page serves.

    python3 -B tools/catalogue.py check                 # every entry valid, built with this tree, started on the emulator
    python3 -B tools/catalogue.py site website/static/apps/builds

An entry names its source: `{"path": ...}` for an app in this repository (the examples), or `{"repo": ..., "commit":
..., "path": ...}` for one elsewhere, fetched at that commit (website/docs/developers/catalogue.md has the format).

`site` builds every entry for each release from v0.4.0 on (the newest three), each with that release's own
build_app.py from its tag's files (an in-repository app from that tag's tree too) and this checkout's
compiler; an app that doesn't build for an older release is left out of that release. It then starts each app as
this tree builds it on the emulator (ENAGA_EMULATOR) and keeps its screen. The output: <out>/index.json (the
entries, each with its builds, sizes and SHA-256s and its screen), <out>/<version>/<FOLDER>.ENA,
<out>/screens/<FOLDER>.png. Fails if an entry is invalid, builds for no release, or crashes on the emulator.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import paths  # noqa: E402

CATALOGUE = paths.ROOT / "catalogue"
WORK = paths.BUILD / "catalogue"
REPO_URL = "https://github.com/seawaffle/enaga"
KINDS = ("instrument", "tool", "game", "example")
FIRST_RELEASE = (0, 4, 0)                    # the first release the catalogue builds for
RELEASES = 3                                  # how many of the newest it keeps
MS = 372_000


class Invalid(Exception):
    pass


def check_entry(entry, stem):
    """Raises Invalid, naming the field, for anything an entry must not be."""
    def need(cond, why):
        if not cond:
            raise Invalid(f"{stem}.json: {why}")
    for key in ("name", "folder", "author", "licence", "kind", "summary", "description", "source"):
        need(key in entry, f"no {key}")
    extra = set(entry) - {"name", "folder", "author", "licence", "kind", "summary", "description", "source"}
    need(not extra, "unknown fields: " + ", ".join(sorted(extra)))
    need(isinstance(entry["name"], str) and re.fullmatch(r"[ -~]{1,23}", entry["name"]) is not None,
         "name: 1 to 23 printable ASCII characters (the menu shows it)")
    need(entry["folder"] == stem, f"folder: must be {stem}, as the file is named")
    need(re.fullmatch(r"[A-Z0-9_-]{1,8}", entry["folder"]) is not None, "folder: 1 to 8 of A-Z 0-9 _ -")
    for key in ("author", "licence", "description"):
        need(isinstance(entry[key], str) and entry[key].strip(), f"{key}: empty")
    need(entry["kind"] in KINDS, "kind: one of " + ", ".join(KINDS))
    need(isinstance(entry["summary"], str) and 0 < len(entry["summary"]) <= 120, "summary: 1 to 120 characters")
    src = entry["source"]
    need(isinstance(src, dict) and isinstance(src.get("path"), str), "source.path: missing")
    need(not set(src) - {"repo", "commit", "path"}, "source: only repo, commit and path")
    path = src["path"]
    need(path == "." or (not path.startswith("/") and ".." not in Path(path).parts and "\\" not in path),
         "source.path: a folder inside the repository")
    if "repo" in src or "commit" in src:
        need(isinstance(src.get("repo"), str) and re.fullmatch(r"https://[^\s]+", src["repo"]) is not None,
             "source.repo: an https URL")
        need(isinstance(src.get("commit"), str) and re.fullmatch(r"[0-9a-f]{40}", src["commit"]) is not None,
             "source.commit: a full 40-character commit hash")
    else:
        need((paths.ROOT / path).is_dir(), f"source.path: {path} is not a folder of this repository")


def load():
    """[(entry)] sorted by folder; raises Invalid."""
    entries, names = [], set()
    for f in sorted(CATALOGUE.glob("*.json")):
        try:
            entry = json.loads(f.read_text())
        except json.JSONDecodeError as e:
            raise Invalid(f"{f.name}: not JSON ({e})")
        check_entry(entry, f.stem)
        if entry["name"] in names:
            raise Invalid(f"{f.name}: the name {entry['name']} is taken")
        names.add(entry["name"])
        entries.append(entry)
    return entries


def run(cmd, cwd=None, env=None):
    return subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, check=True, capture_output=True, text=True)


def fetch(entry):
    """The folder holding an outside app's source at its commit (cached), or None for one in this repository."""
    src = entry["source"]
    if "repo" not in src:
        return None
    clone = WORK / "sources" / entry["folder"]
    if not (clone / ".git").exists():
        clone.mkdir(parents=True, exist_ok=True)
        run(["git", "init", "-q"], clone)
        run(["git", "remote", "add", "origin", src["repo"]], clone)
    have = subprocess.run(["git", "cat-file", "-e", src["commit"] + "^{commit}"], cwd=clone, capture_output=True).returncode == 0
    if not have:
        run(["git", "fetch", "-q", "--depth", "1", "origin", src["commit"]], clone)
    run(["git", "checkout", "-q", "--detach", src["commit"]], clone)
    return clone / src["path"]


def source_url(entry, ref):
    src = entry["source"]
    if "repo" in src:
        return src["repo"].rstrip("/") + "/tree/" + src["commit"] + ("" if src["path"] == "." else "/" + src["path"])
    return f"{REPO_URL}/tree/{ref}/{src['path']}"


def releases():
    """[(tag, version text)] of the newest RELEASES tags from FIRST_RELEASE on whose build.py VERSION matches."""
    tags = run(["git", "tag", "-l", "v*"], paths.ROOT).stdout.split()
    found = []
    for tag in tags:
        m = re.fullmatch(r"v(\d+)\.(\d+)\.(\d+)", tag)
        if not m or tuple(map(int, m.groups())) < FIRST_RELEASE:
            continue
        build_py = run(["git", "show", f"{tag}:firmware/build.py"], paths.ROOT).stdout
        v = re.search(r"^VERSION = \((\d+), (\d+), (\d+)\)", build_py, re.M)
        if v and v.groups() == m.groups():
            found.append((tuple(map(int, m.groups())), tag))
    found.sort()
    return [(tag, ".".join(map(str, key))) for key, tag in found[-RELEASES:]]


def worktree(tag):
    """The tag's files (cached, from git archive: nothing registered in the repository), for its build tool and its
    own apps."""
    tree = WORK / "releases" / tag
    if not (tree / "tools" / "build_app.py").exists():
        tree.mkdir(parents=True, exist_ok=True)
        archive = subprocess.run(["git", "archive", tag], cwd=paths.ROOT, check=True, capture_output=True).stdout
        subprocess.run(["tar", "-x", "-C", str(tree)], input=archive, check=True)
    return tree


def build_release(entries, tag, version, out, say):
    """Builds every entry with the tag's build_app.py; {folder: {file, size, sha256}} of those that built."""
    tree = worktree(tag)
    env = dict(os.environ, ENAGA_TOOLCHAIN=str(paths.TOOLCHAIN), ENAGA_BUILD=str(WORK / "build" / tag))
    built = {}
    (out / version).mkdir(parents=True, exist_ok=True)
    for entry in entries:
        app = fetch(entry) or tree / entry["source"]["path"]
        target = out / version / f"{entry['folder']}.ENA"
        if not app.is_dir():
            say(f"  {entry['folder']} for {version}: not in {tag}")
            continue
        try:
            run([sys.executable, "-B", tree / "tools" / "build_app.py", app, "-o", target, "--name", entry["name"]], env=env)
        except subprocess.CalledProcessError as e:
            say(f"  {entry['folder']} for {version}: does not build ({(e.stderr or e.stdout).strip().splitlines()[-1:]})")
            continue
        data = target.read_bytes()
        built[entry["folder"]] = {"file": f"{version}/{target.name}", "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        say(f"  {entry['folder']} for {version}: {len(data)} bytes")
    return built


def try_on_emulator(entry, screen=None):
    """Builds the app with this tree and starts it on the emulator; None, or why it failed. Saves its screen as a
    128 x 128 PNG at `screen` if given."""
    from emulate import Emulation
    app = fetch(entry) or paths.ROOT / entry["source"]["path"]
    with Emulation(app, name=entry["folder"], card_mib=16) as emu:
        result = emu.run(1200 * MS)
        if result["error"]:
            return f"the emulator stopped: {result['error']}"
        report = emu.report()
        if not report["app_running"]:
            return f"not running after 1.2 s: {report['app_status']} {report.get('crash_reason', '')}".strip()
        if screen is not None:
            from display import png
            frame, _ = emu.cpu.oled_frame()
            screen.parent.mkdir(parents=True, exist_ok=True)
            screen.write_bytes(png(frame))
    return None


def site(out, say=print):
    entries = load()
    out = Path(out)
    rels = releases()
    if not rels:
        raise Invalid("no release tags to build for")
    builds = {e["folder"]: {} for e in entries}
    for tag, version in rels:
        say(f"{tag}:")
        for folder, b in build_release(entries, tag, version, out, say).items():
            builds[folder][version] = b
    problems = [f"{folder}: builds for no release" for folder, b in builds.items() if not b]
    have_emulator = paths.emulator_present()
    for entry in entries:
        if not have_emulator:
            break
        why = try_on_emulator(entry, out / "screens" / f"{entry['folder']}.png")
        if why:
            problems.append(f"{entry['folder']}: {why}")
    if problems:
        raise Invalid("; ".join(problems))
    latest_tag = rels[-1][0]
    index = {
        "about": "The apps on Enaga's Apps page, built by tools/catalogue.py from catalogue/*.json.",
        "releases": [v for _, v in rels],
        "apps": [{
            "name": e["name"], "folder": e["folder"], "author": e["author"], "licence": e["licence"], "kind": e["kind"],
            "summary": e["summary"], "description": e["description"],
            "source": source_url(e, latest_tag),
            "screen": f"screens/{e['folder']}.png" if have_emulator else None,
            "builds": builds[e["folder"]],
        } for e in sorted(entries, key=lambda e: (KINDS.index(e["kind"]), e["name"].lower()))],
    }
    (out / "index.json").write_text(json.dumps(index, indent=1) + "\n")
    say(f"wrote {out / 'index.json'}: {len(entries)} apps for {', '.join(index['releases'])}")


def check(say=print):
    entries = load()
    say(f"{len(entries)} entries valid")
    if not paths.emulator_present():
        say("no ENAGA_EMULATOR: not built or started")
        return []
    problems = []
    for entry in entries:
        why = try_on_emulator(entry)
        say(f"  {entry['folder']}: {why or 'starts'}")
        if why:
            problems.append(f"{entry['folder']}: {why}")
    return problems


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="command", required=True)
    sub.add_parser("check", help="validate, build with this tree, start on the emulator")
    s = sub.add_parser("site", help="build every entry for each release, for the Apps page")
    s.add_argument("out", type=Path)
    args = ap.parse_args(argv)
    try:
        if args.command == "check":
            problems = check()
            if problems:
                print("catalogue: " + "; ".join(problems), file=sys.stderr)
                return 1
        else:
            site(args.out)
    except Invalid as e:
        print(f"catalogue: {e}", file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as e:
        print(f"catalogue: {' '.join(map(str, e.cmd))} failed: {(e.stderr or '').strip()}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
