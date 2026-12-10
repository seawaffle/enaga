#!/usr/bin/env python3
"""The Apps page's list (website/static/apps): apps published by their authors on GitHub, found and copied by a
scheduled job (.github/workflows/site.yml). Nothing is reviewed here, or built: tools/web.py then adds the modules the
Try page plays.

    python3 -B tools/catalogue.py site website/static/apps/builds     # GH_TOKEN or GITHUB_TOKEN for the API

An app is listed when its repository has the GitHub topic `enaga-app`, an enaga-app.json at the top (tools/enaga_app.py
has the format) at its latest release's tag, and that release carries each app as <FOLDER>.ENA. Enaga's own
repository is always looked at, for the apps it publishes with each release (enaga-app.json here). For each app the
job checks the package (tools/enaga_app.py check_package), takes the thumbnail the manifest names or else draws the
package's icon, and copies both here, with the data files the manifest lists ("files", release assets, up to 16 MiB
each and 32 MiB an app): the page's Install and Try it buttons read the package in the browser, which
GitHub's download servers don't allow from another site. The copy's SHA-256 is in the index, and the Download link
goes to the author's release.

Which releases of Enaga an app is offered for: the manifest's "enaga" (the SDK it was built with) and every later
one with the same app interface (ENAGA_ABI_VERSION, in the package's header and in each release's build_app.py).

Not listed, with the reason in index.json's "skipped": a repository in catalogue/blocklist.json, a fork, a release
without the manifest or an asset, a package or thumbnail that fails the checks, an app for no release the page has,
or a folder another repository has (the older repository keeps it; Enaga's own apps come first).
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import enaga_app  # noqa: E402
import paths  # noqa: E402

API = "https://api.github.com"
RAW = "https://raw.githubusercontent.com"
ENAGA = "seawaffle/enaga"
TOPIC = "enaga-app"
BLOCKLIST = paths.ROOT / "catalogue" / "blocklist.json"
FIRST_RELEASE = (0, 4, 0)                    # the first release with apps sent from the computer (protocol 7)
RELEASES = 3                                  # the newest releases of Enaga the page offers apps for


class GitHub:
    """The few GitHub reads the job needs. The API with the workflow's token; downloads without it (release assets
    redirect to storage that refuses a second credential)."""

    def __init__(self, token=None):
        self.token = token

    def _get(self, url, api=False, limit=enaga_app.PACKAGE_MAX):
        headers = {"User-Agent": "enaga-apps-page"}
        if api:
            headers["Accept"] = "application/vnd.github+json"
            if self.token:
                headers["Authorization"] = f"Bearer {self.token}"
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=60) as r:
                data = r.read(limit + 1)
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return None
            raise
        if len(data) > limit:
            raise enaga_app.Invalid(f"{url}: bigger than {limit} bytes")
        return data

    def api(self, path):
        data = self._get(API + path, api=True, limit=8 * 1024 * 1024)
        return None if data is None else json.loads(data)

    def topic_repos(self):
        found = []
        for page in range(1, 11):
            r = self.api(f"/search/repositories?q=topic:{TOPIC}&sort=updated&per_page=100&page={page}")
            found += r["items"]
            if len(r["items"]) < 100:
                break
        return found

    def repo(self, full_name):
        return self.api(f"/repos/{full_name}")

    def latest_release(self, full_name):
        return self.api(f"/repos/{full_name}/releases/latest")

    def releases(self, full_name):
        return self.api(f"/repos/{full_name}/releases?per_page=100") or []

    def file(self, full_name, ref, path):
        return self._get(f"{RAW}/{full_name}/{urllib.parse.quote(ref)}/{urllib.parse.quote(path)}")

    def download(self, url, limit=enaga_app.PACKAGE_MAX):
        return self._get(url, limit=limit)


def enaga_releases(gh, say=print):
    """[(version, abi)] of Enaga's newest RELEASES published releases from FIRST_RELEASE, oldest first; the app
    interface from the release's tools/build_app.py."""
    found = []
    for rel in gh.releases(ENAGA):
        m = re.fullmatch(r"v(\d+)\.(\d+)\.(\d+)", rel.get("tag_name", ""))
        if not m or rel.get("draft") or rel.get("prerelease"):
            continue
        v = tuple(map(int, m.groups()))
        if v < FIRST_RELEASE:
            continue
        tool = gh.file(ENAGA, rel["tag_name"], "tools/build_app.py")
        abi = re.search(rb"^ABI_VERSION = (\d+)", tool or b"", re.M)
        if not abi:
            say(f"Enaga {rel['tag_name']}: no ABI_VERSION in its build_app.py; left out")
            continue
        found.append((v, int(abi.group(1))))
    found.sort()
    return found[-RELEASES:]


def text(v):
    return ".".join(map(str, v))


def blocklist():
    if not BLOCKLIST.exists():
        return {}
    return {b["repo"].lower(): b["reason"] for b in json.loads(BLOCKLIST.read_text())["repos"]}


def collect(gh, blocked=None, say=print):
    """(index, {path under the output folder: bytes}) for the page."""
    blocked = blocked or {}
    releases = enaga_releases(gh, say)
    if not releases:
        raise enaga_app.Invalid("Enaga has no releases to offer apps for")
    repos = {r["full_name"].lower(): r for r in gh.topic_repos()}
    if ENAGA.lower() not in repos:
        enaga = gh.repo(ENAGA)
        if enaga:
            repos[ENAGA.lower()] = enaga
    # Enaga's own first, then the oldest repository first: who keeps a folder two repositories use.
    order = sorted(repos.values(), key=lambda r: (r["full_name"].lower() != ENAGA.lower(), r.get("created_at", ""),
                                                  r["full_name"].lower()))
    apps, skipped, files, taken = [], [], {}, {}

    def skip(repo, why):
        skipped.append({"repo": repo, "why": why})
        say(f"  {repo}: {why}")

    for repo in order:
        name = repo["full_name"]
        if name.lower() in blocked:
            skip(name, f"blocked: {blocked[name.lower()]}")
            continue
        if repo.get("fork"):
            skip(name, "a fork")
            continue
        try:
            rel = gh.latest_release(name)
            if not rel:
                skip(name, "no release")
                continue
            tag = rel["tag_name"]
            data = gh.file(name, tag, enaga_app.MANIFEST)
            if data is None:
                skip(name, f"no {enaga_app.MANIFEST} at {tag}")
                continue
            manifest = enaga_app.parse_manifest(data)
        except (enaga_app.Invalid, urllib.error.URLError, ValueError, KeyError) as e:
            skip(name, str(e))
            continue
        assets = {a["name"]: a for a in rel.get("assets", [])}
        own = name.lower() == ENAGA.lower()
        for app in manifest["apps"]:
            folder = app["folder"]
            where = f"{name} {tag} {folder}"
            try:
                if folder in taken:
                    raise enaga_app.Invalid(f"the folder {folder} is {taken[folder]}'s")
                asset = assets.get(f"{folder}.ENA")
                if not asset:
                    raise enaga_app.Invalid(f"the release has no {folder}.ENA")
                package = gh.download(asset["browser_download_url"])
                if package is None:
                    raise enaga_app.Invalid(f"{folder}.ENA didn't download")
                info = enaga_app.check_package(package)
                if info["name"] != app["name"]:
                    raise enaga_app.Invalid(f"the package is named {info['name']!r}, the manifest {app['name']!r}")
                offered = [v for v, abi in releases if v >= manifest["enaga"] and abi == info["abi"]]
                if not offered:
                    raise enaga_app.Invalid(f"built for Enaga {text(manifest['enaga'])} (app interface {info['abi']}): "
                                            f"for none of {', '.join(text(v) for v, _ in releases)}")
                thumb = None
                if "thumbnail" in app:
                    thumb = gh.file(name, tag, app["thumbnail"])
                    if thumb is None:
                        raise enaga_app.Invalid(f"no thumbnail {app['thumbnail']} at {tag}")
                    enaga_app.check_png(thumb)
                elif info["icon"]:
                    thumb = enaga_app.icon_png(info["icon"])
                data = []                                 # its data files: [(path, bytes)]
                for entry in app.get("files", []):
                    found = assets.get(entry["asset"])
                    if not found:
                        raise enaga_app.Invalid(f"the release has no {entry['asset']} (files: {entry['path']})")
                    if found.get("size", 0) > enaga_app.FILE_MAX:
                        raise enaga_app.Invalid(f"{entry['asset']} is over {enaga_app.FILE_MAX // 2**20} MiB")
                    got = gh.download(found["browser_download_url"], limit=enaga_app.FILE_MAX)
                    if got is None:
                        raise enaga_app.Invalid(f"{entry['asset']} didn't download")
                    data.append((entry["path"], got))
                if sum(len(b) for _, b in data) > enaga_app.DATA_MAX:
                    raise enaga_app.Invalid(f"its files come to over {enaga_app.DATA_MAX // 2**20} MiB")
            except (enaga_app.Invalid, urllib.error.URLError, ValueError) as e:
                skip(where, str(e))
                continue
            taken[folder] = name
            digest = hashlib.sha256(package).hexdigest()
            file = f"apps/{folder}-{digest[:12]}.ENA"
            files[file] = package
            screen = None
            if thumb:
                screen = f"thumbs/{folder}-{hashlib.sha256(thumb).hexdigest()[:12]}.png"
                files[screen] = thumb
            data_files = []
            for path, got in data:
                sha = hashlib.sha256(got).hexdigest()
                copy = f"data/{folder}/{sha[:16]}"
                files[copy] = got
                data_files.append({"path": path, "file": copy, "size": len(got), "sha256": sha})
            licence = app.get("licence") or ((repo.get("license") or {}).get("spdx_id") or "")
            # crc32: the package header's payload CRC (offset 28), which the unit reports for an installed app (the
            # debug port's APPS): the Apps page compares the two to say an installed app has a newer build.
            build = {"file": file, "size": len(package), "sha256": digest,
                     "crc32": f"{int.from_bytes(package[28:32], 'little'):08x}"}
            apps.append({
                "name": app["name"], "folder": folder, "kind": app["kind"],
                "summary": app["summary"], "description": app["description"],
                "documentation": app.get("documentation", ""),
                "author": "The Enaga project" if own else repo["owner"]["login"],
                "author_url": repo["owner"].get("html_url", ""),
                "licence": "" if licence == "NOASSERTION" else licence,
                "source": f"{repo['html_url']}/tree/{tag}" + ("" if app["path"] == "." else f"/{app['path']}"),
                "repo": name, "path": app["path"], "release": rel.get("html_url", ""), "version": tag,
                "download": asset["browser_download_url"],
                "enaga": text(manifest["enaga"]), "abi": info["abi"], "own": own,
                "screen": screen,
                "builds": {text(v): build for v in offered},
                "files": data_files,
            })
            say(f"  {where}: for Enaga {', '.join(text(v) for v in offered)}")
    kinds = enaga_app.KINDS
    apps.sort(key=lambda a: (not a["own"], kinds.index(a["kind"]), a["name"].lower()))
    index = {
        "about": "The apps on Enaga's Apps page: published by their authors, found by tools/catalogue.py. Not reviewed.",
        "generated": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "releases": [text(v) for v, _ in releases],
        "apps": apps,
        "skipped": skipped,
    }
    return index, files


def site(out, gh=None, say=print):
    gh = gh or GitHub(os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN"))
    index, files = collect(gh, blocklist(), say)
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    for rel, data in files.items():
        (out / rel).parent.mkdir(parents=True, exist_ok=True)
        (out / rel).write_bytes(data)
    (out / "index.json").write_text(json.dumps(index, indent=1) + "\n")
    say(f"wrote {out / 'index.json'}: {len(index['apps'])} apps for Enaga {', '.join(index['releases'])}, "
        f"{len(index['skipped'])} skipped")
    return index


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="command", required=True)
    s = sub.add_parser("site", help="find the published apps and write the page's list")
    s.add_argument("out", type=Path)
    args = ap.parse_args(argv)
    try:
        site(args.out)
    except (enaga_app.Invalid, urllib.error.URLError) as e:
        print(f"catalogue: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
