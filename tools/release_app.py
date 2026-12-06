#!/usr/bin/env python3
"""Build a repository's apps for a release, as its enaga-app.json lists them: each into dist/<FOLDER>.ENA, the asset
name Enaga's Apps page looks for on the repository's GitHub releases (website/docs/developers/publishing.md).

    python3 enaga-sdk-v0.6.0/tools/release_app.py                  # in the repository: ./enaga-app.json
    python3 enaga-sdk-v0.6.0/tools/release_app.py ~/grain-cloud -o ~/grain-cloud/dist
    python3 enaga-sdk-v0.6.0/tools/release_app.py --check          # the manifest and thumbnails only, no build

The manifest's "enaga" must be this SDK's release: the page offers an app for that release of Enaga and later
ones with the same app interface (ENAGA_ABI_VERSION). The SDK's template has a GitHub Actions workflow that runs
this on every tag and attaches the results to the release (template/.github/workflows/release.yml).
"""
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import enaga_app  # noqa: E402
import paths  # noqa: E402


def sdk_version():
    """This SDK's release as (x, y, z): its VERSION file, or firmware/build.py in Enaga's own repository."""
    f = paths.ROOT / "VERSION"
    if f.exists():
        return enaga_app.version(f.read_text().strip())
    m = re.search(r"^VERSION = \((\d+), (\d+), (\d+)\)", (paths.ROOT / "firmware" / "build.py").read_text(), re.M)
    return tuple(map(int, m.groups()))


def check(repo):
    """The checked manifest; also every thumbnail it names, and each app's source folder."""
    f = repo / enaga_app.MANIFEST
    if not f.exists():
        raise enaga_app.Invalid(f"no {enaga_app.MANIFEST} in {repo}")
    manifest = enaga_app.parse_manifest(f.read_bytes())
    for app in manifest["apps"]:
        if not (repo / app["path"]).is_dir():
            raise enaga_app.Invalid(f"{app['folder']}: path {app['path']} is not a folder in {repo}")
        if "thumbnail" in app:
            thumb = repo / app["thumbnail"]
            if not thumb.is_file():
                raise enaga_app.Invalid(f"{app['folder']}: no thumbnail {app['thumbnail']}")
            enaga_app.check_png(thumb.read_bytes())
        for entry in app.get("files", []):
            if "source" in entry:
                source = repo / entry["source"]
                if not source.is_file():
                    raise enaga_app.Invalid(f"{app['folder']}: no file {entry['source']} (files: {entry['path']})")
                if source.stat().st_size > enaga_app.FILE_MAX:
                    raise enaga_app.Invalid(f"{app['folder']}: {entry['source']} is over "
                                            f"{enaga_app.FILE_MAX // 2**20} MiB")
    return manifest


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("repo", type=Path, nargs="?", default=Path("."), help="the repository (default: here)")
    ap.add_argument("-o", "--output", type=Path, help="where the packages go (default: <repo>/dist)")
    ap.add_argument("--check", action="store_true", help="check the manifest and thumbnails, build nothing")
    args = ap.parse_args(argv)
    repo = args.repo.resolve()
    try:
        manifest = check(repo)
        have = sdk_version()
        if manifest["enaga"] != have:
            raise enaga_app.Invalid("enaga is %s, but this is the SDK for %s: use that release's SDK, or change "
                                    "enaga" % (".".join(map(str, manifest["enaga"])), ".".join(map(str, have))))
        if args.check:
            print(f"{enaga_app.MANIFEST}: {len(manifest['apps'])} apps, for Enaga {'.'.join(map(str, have))} on")
            return 0
        import build_app
        out = (args.output or repo / "dist").resolve()
        out.mkdir(parents=True, exist_ok=True)
        for app in manifest["apps"]:
            built = build_app.build(repo / app["path"], paths.BUILD / "release" / app["folder"], app["name"])
            package = built["package"]
            info = enaga_app.check_package(package)
            target = out / f"{app['folder']}.ENA"
            target.write_bytes(package)
            print(f"{target}: {app['name']}, {len(package)} bytes, app interface {info['abi']}"
                  + ("" if info["icon"] else ", no icon"))
            for entry in app.get("files", []):        # data files: beside the packages, attached with them
                if "source" in entry:
                    asset = out / entry["asset"]
                    asset.write_bytes((repo / entry["source"]).read_bytes())
                    print(f"{asset}: {entry['path']} for {app['folder']}")
                else:
                    print(f"attach {entry['asset']} to the release yourself ({entry['path']} for {app['folder']})")
    except (enaga_app.Invalid, ValueError) as e:
        print(f"release_app: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
