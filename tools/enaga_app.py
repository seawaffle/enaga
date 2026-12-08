"""An app's listing on Enaga's Apps page: its manifest (enaga-app.json), its package (APP.ENA) and its thumbnail, as
the page's scheduled job (tools/catalogue.py) and the SDK's release tool (tools/release_app.py) both check them.
Standard library only: it runs on the site's runner and on an author's machine without the toolchain.

enaga-app.json, at the top of the app's repository (website/docs/developers/publishing.md has the guide):

    {
      "enaga": "0.5.0",                     the release of Enaga whose SDK builds it: the oldest it runs on
      "apps": [{
        "folder": "GRAINCLOUD",             its folder on the card (/ENAGA/APPS, /ENAGA/DATA): 1-31 of A-Z 0-9 _ -
        "name": "Grain Cloud",              the name the menu and the page show: 1-23 printable ASCII
        "kind": "instrument",               instrument, tool, game or example
        "summary": "Granular textures.",    one line, up to 120 characters
        "description": "A paragraph.",      up to 1000 characters
        "path": "app",                      optional: the folder of its source in the repository (default ".")
        "thumbnail": "docs/screen.png",     optional: a PNG in the repository, up to 256 KiB and 1024 pixels a side
        "licence": "MIT",                   optional: else the licence GitHub finds in the repository
        "documentation": "https://...",     optional: the app's manual or guide for users, an https:// link (up to
                                            300 characters); the Apps page links to it
        "build": {"cl6x": {"dsp/reverb.ti.c": ["--opt_for_speed=5"]}},
                                            optional: extra compiler flags (tools/build_app.py), per compiler
                                            (gcc, cl6x), for "*" (every file it builds) or files by their path
        "files": [{"path": "KITS/808 Kick.wav", "asset": "808-kick.wav", "source": "data/kick.wav"}]
                                            optional: data files for /ENAGA/DATA/<folder>/<path>, each attached to
                                            the release as `asset` (by release_app.py from `source`, a file in the
                                            repository, or by hand); the Apps page writes those missing at install
      }]
    }

A release of the repository carries each app as an asset named <folder>.ENA.
"""
import json
import re
import struct
import zlib

MANIFEST = "enaga-app.json"
KINDS = ("instrument", "tool", "game", "example")
FOLDER = re.compile(r"[A-Z0-9_-]{1,31}")      # firmware/include/kernel.h APPS_FOLDER: 32 bytes with the NUL
NAME = re.compile(r"[ -~]{1,23}")             # include/enaga/abi.h ENAGA_NAME_BYTES: 24 with the NUL
VERSION = re.compile(r"(\d+)\.(\d+)\.(\d+)")
APP_FIELDS = {"folder", "name", "kind", "summary", "description", "path", "thumbnail", "licence", "documentation", "build",
              "files"}
FILES_MAX = 64                                # data files an app may list
FILE_MAX = 16 * 1024 * 1024                   # bytes in one, and in all of an app's together:
DATA_MAX = 32 * 1024 * 1024
DATA_PATH_MAX = 200                           # firmware/kernel/card_files.c: the whole path on the card
FAT_BAD = set('\\:*?"<>|')
COMPILERS = ("gcc", "cl6x")
SUMMARY_MAX, DESCRIPTION_MAX = 120, 1000
DOCUMENTATION_MAX = 300
LINK = re.compile(r"https://[^\s/?#]+\.[^\s/?#]+(?:[/?#]\S*)?")   # https, a host with a dot, no spaces
THUMBNAIL_MAX, THUMBNAIL_SIDE = 256 * 1024, 1024
PACKAGE_MAX = 16 * 1024 * 1024

# The package (include/enaga/abi.h enaga_package_header_t, tools/build_app.py).
MAGIC = 0x41474E45
HEADER = struct.Struct("<10I24s")
BASE = 0xC0400000
FLAG_ICON = 1
ICON_BYTES = 16 * 16 // 2


class Invalid(Exception):
    pass


def version(text):
    """"0.5.0" -> (0, 5, 0); raises Invalid."""
    m = VERSION.fullmatch(text) if isinstance(text, str) else None
    if not m:
        raise Invalid(f"a version is three numbers, as 0.5.0 (got {text!r})")
    return tuple(map(int, m.groups()))


def _relative(path):
    return (isinstance(path, str) and path != "" and not path.startswith("/") and "\\" not in path
            and ".." not in path.split("/"))


def check_manifest(manifest):
    """The manifest as checked: {"enaga": (x, y, z), "apps": [app, ...]}, each app with "path" filled in. Raises
    Invalid naming the field."""
    def need(cond, why):
        if not cond:
            raise Invalid(f"{MANIFEST}: {why}")
    need(isinstance(manifest, dict), "not a JSON object")
    need(set(manifest) <= {"enaga", "apps"}, "unknown fields: " + ", ".join(sorted(set(manifest) - {"enaga", "apps"})))
    try:
        enaga = version(manifest.get("enaga"))
    except Invalid as e:
        raise Invalid(f"{MANIFEST}: enaga: {e}")
    apps = manifest.get("apps")
    need(isinstance(apps, list) and 1 <= len(apps) <= 16, "apps: a list of 1 to 16 apps")
    checked, folders = [], set()
    for i, app in enumerate(apps):
        where = f"apps[{i}]"
        need(isinstance(app, dict), f"{where}: not an object")
        need(not set(app) - APP_FIELDS, f"{where}: unknown fields: " + ", ".join(sorted(set(app) - APP_FIELDS)))
        for key in ("folder", "name", "kind", "summary", "description"):
            need(key in app, f"{where}: no {key}")
        need(isinstance(app["folder"], str) and FOLDER.fullmatch(app["folder"]) is not None,
             f"{where}.folder: 1 to 31 of A-Z 0-9 _ -")
        need(app["folder"] not in folders, f"{where}.folder: {app['folder']} twice")
        folders.add(app["folder"])
        need(isinstance(app["name"], str) and NAME.fullmatch(app["name"]) is not None,
             f"{where}.name: 1 to 23 printable ASCII characters (the menu shows it)")
        need(app["kind"] in KINDS, f"{where}.kind: one of " + ", ".join(KINDS))
        need(isinstance(app["summary"], str) and 0 < len(app["summary"].strip()) and len(app["summary"]) <= SUMMARY_MAX,
             f"{where}.summary: 1 to {SUMMARY_MAX} characters")
        need(isinstance(app["description"], str) and 0 < len(app["description"].strip())
             and len(app["description"]) <= DESCRIPTION_MAX, f"{where}.description: 1 to {DESCRIPTION_MAX} characters")
        path = app.get("path", ".")
        need(path == "." or _relative(path), f"{where}.path: a folder inside the repository")
        if "thumbnail" in app:
            need(_relative(app["thumbnail"]) and app["thumbnail"].lower().endswith(".png"),
                 f"{where}.thumbnail: a .png file inside the repository")
        if "licence" in app:
            need(isinstance(app["licence"], str) and 0 < len(app["licence"]) <= 64, f"{where}.licence: 1 to 64 characters")
        if "documentation" in app:
            link = app["documentation"]
            need(isinstance(link, str) and len(link) <= DOCUMENTATION_MAX and LINK.fullmatch(link) is not None,
                 f"{where}.documentation: an https:// link, up to {DOCUMENTATION_MAX} characters")
        if "build" in app:
            build = app["build"]
            need(isinstance(build, dict) and set(build) <= set(COMPILERS), f"{where}.build: an object of gcc and cl6x")
            for compiler, table in build.items():
                need(isinstance(table, dict) and all(
                    isinstance(file, str) and (file == "*" or _relative(file)) and isinstance(flags, list)
                    and all(isinstance(flag, str) and flag.startswith("-") for flag in flags)
                    for file, flags in table.items()),
                    f'{where}.build.{compiler}: files ("*" or a path in the app\'s folder) to lists of flags')
        if "files" in app:
            listed = app["files"]
            need(isinstance(listed, list) and len(listed) <= FILES_MAX, f"{where}.files: a list of up to {FILES_MAX}")
            seen = set()
            for j, entry in enumerate(listed):
                at = f"{where}.files[{j}]"
                need(isinstance(entry, dict) and {"path", "asset"} <= set(entry) <= {"path", "asset", "source"},
                     f"{at}: an object of path, asset and optionally source")
                need("source" not in entry or _relative(entry["source"]),
                     f"{at}.source: a file inside the repository, which release_app.py attaches as the asset")
                need(data_path_ok(app["folder"], entry["path"]),
                     f"{at}.path: a path inside the app's data folder, its parts without \\ : * ? \" < > |, "
                     f"and under {DATA_PATH_MAX} characters on the card")
                need(entry["path"].upper() not in seen, f"{at}.path: {entry['path']} twice")
                seen.add(entry["path"].upper())
                need(isinstance(entry["asset"], str) and 0 < len(entry["asset"]) <= 255 and "/" not in entry["asset"],
                     f"{at}.asset: the name of a file attached to the release")
        checked.append({**app, "path": path})
    return {"enaga": enaga, "apps": checked}


def data_path_ok(folder, path):
    """A data file's path inside /ENAGA/DATA/<folder>/, as firmware/kernel/card_files.c takes it."""
    if not isinstance(path, str) or not path or path.startswith("/") or path.endswith("/"):
        return False
    if len(f"/ENAGA/DATA/{folder}/{path}") >= DATA_PATH_MAX:
        return False
    for part in path.split("/"):
        if part in ("", ".", "..") or any(c in FAT_BAD or ord(c) < 0x20 or ord(c) > 0x7E for c in part):
            return False
    return True


def parse_manifest(data):
    """Bytes of enaga-app.json -> check_manifest's result."""
    try:
        manifest = json.loads(data.decode("utf-8") if isinstance(data, bytes) else data)
    except (UnicodeDecodeError, json.JSONDecodeError) as e:
        raise Invalid(f"{MANIFEST}: not JSON ({e})")
    return check_manifest(manifest)


def check_package(data):
    """APP.ENA bytes -> {"name", "abi", "app_version", "icon": bytes or None}. Raises Invalid for anything Enaga would
    refuse to load (apps.c) or that isn't one package."""
    if not isinstance(data, (bytes, bytearray)) or len(data) < HEADER.size:
        raise Invalid("too short for a package")
    if len(data) > PACKAGE_MAX:
        raise Invalid(f"bigger than {PACKAGE_MAX // (1024 * 1024)} MiB")
    (magic, header_size, abi, base, size, _bss, entry, crc, app_version, flags, name) = HEADER.unpack_from(data)
    if magic != MAGIC or header_size != HEADER.size:
        raise Invalid("not an Enaga app package")
    if base != BASE:
        raise Invalid(f"loads at {base:#010x}, not {BASE:#010x}")
    icon = ICON_BYTES if flags & FLAG_ICON else 0
    if flags & ~FLAG_ICON or len(data) != HEADER.size + size + icon:
        raise Invalid("its size doesn't match its header")
    if entry >= size:
        raise Invalid("its entry is outside its code")
    payload = bytes(data[HEADER.size:HEADER.size + size])
    if zlib.crc32(payload) & 0xFFFFFFFF != crc:
        raise Invalid("damaged (its CRC doesn't match)")
    text = name.split(b"\0")[0]
    if not text or any(b < 32 or b > 126 for b in text) or name[len(text):].strip(b"\0"):
        raise Invalid("its name isn't 1 to 23 printable characters")
    return {"name": text.decode("ascii"), "abi": abi, "app_version": app_version,
            "icon": bytes(data[HEADER.size + size:]) if icon else None}


def check_png(data):
    """(width, height) of a PNG within the thumbnail limits; raises Invalid."""
    if len(data) > THUMBNAIL_MAX:
        raise Invalid(f"thumbnail: bigger than {THUMBNAIL_MAX // 1024} KiB")
    if len(data) < 33 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        raise Invalid("thumbnail: not a PNG")
    width, height = struct.unpack_from(">II", data, 16)
    if not (16 <= width <= THUMBNAIL_SIDE and 16 <= height <= THUMBNAIL_SIDE):
        raise Invalid(f"thumbnail: {width} x {height}; 16 to {THUMBNAIL_SIDE} pixels a side")
    return width, height


def icon_png(icon, scale=8):
    """The package's 16 x 16 icon (two pixels a byte, the left one high, grey 0-15) as a grey PNG, `scale` times
    the size, for an app without a thumbnail."""
    side = 16 * scale
    rows = []
    for y in range(16):
        row = bytearray()
        for x in range(16):
            byte = icon[(y * 16 + x) // 2]
            grey = (byte >> 4 if x % 2 == 0 else byte & 15) * 17
            row += bytes([grey]) * scale
        rows += [b"\0" + bytes(row)] * scale
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))
