"""The `enaga` command: one way in to the tools, for developers making apps and for work on Enaga itself.

    ./enaga                          # what there is (python enaga ... on Windows)
    ./enaga new ~/my-synth           # an app folder from the template
    ./enaga build ~/my-synth         # its package, APP.ENA
    ./enaga test ~/my-synth          # its tests on this PC (in Enaga's repository with no folder: the test suite)
    ./enaga install ~/my-synth       # built, sent to the unit over USB, written to the card and started

Each command runs one of the scripts in tools/ (or tests/run.py, firmware/build.py), passing the rest of its
arguments on, so `enaga build --help` is build_app.py's help. The scripts still work on their own. In the SDK only
the commands for making apps are there; in Enaga's repository the ones for working on Enaga are too.
Standard library only.
"""
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
REPO = (ROOT / "firmware").is_dir() and (ROOT / "tests" / "run.py").is_file()   # else the SDK


def script(path):
    return [sys.executable, "-B", str(ROOT / path)]


def tool(name):
    return script(f"tools/{name}.py")


# name: (group, summary, how). how(args) -> the command line to run, or None when the command handles itself.
# Groups: "app" (making apps: in the SDK and the repository), "unit" (a unit on USB), "enaga" (the repository only).
COMMANDS = {}


def command(name, group, summary):
    def add(how):
        COMMANDS[name] = (group, summary, how)
        return how
    return add


def is_app(path):
    p = Path(path)
    return p.is_dir() and (any(p.glob("*.cpp")) or any(p.glob("*.c")))


@command("new", "app", "a new app folder, from the template")
def _new(args):
    if len(args) != 1 or args[0].startswith("-"):
        sys.exit("usage: enaga new FOLDER   (a new folder; its name becomes the app's)")
    target = Path(args[0]).expanduser()
    if target.exists():
        sys.exit(f"enaga new: {target} is already there")
    shutil.copytree(ROOT / "template", target)
    folder = "".join(c for c in target.name.upper() if c.isalnum() or c in "_-")[:31] or "MYAPP"
    manifest = target / "enaga-app.json"
    if manifest.exists():                     # the template's placeholders, named after the folder
        manifest.write_text(manifest.read_text().replace('"MYSYNTH"', f'"{folder}"')
                            .replace('"My Synth"', f'"{target.name[:23]}"'))
    print(f"made {target}: build it with `enaga build {args[0]}`")
    return None


@command("build", "app", "build an app into its package, APP.ENA")
def _build(args):
    return tool("build_app") + (args or ["."])


@command("test", "app", "an app's tests on this PC (no app, in Enaga: the suite)")
def _test(args):
    first = next((a for a in args if not a.startswith("-")), None)
    if first is not None and is_app(first):
        return tool("host_test") + args                    # an app named
    if first is None and is_app("."):
        return tool("host_test") + [".", *args]            # in an app's folder
    if REPO:
        return script("tests/run.py") + args              # Enaga's suite: test file names, as run.py takes them
    return tool("host_test") + [".", *args]


@command("release", "app", "build enaga-app.json's apps for a release, or --check")
def _release(args):
    return tool("release_app") + args


@command("send", "unit", "run an app (folder or .ENA) on the unit, from memory")
def _send(args):
    return package_then("run", args)


@command("install", "unit", "install an app (folder or .ENA) on the unit and start it")
def _install(args):
    return package_then("install", args)


@command("unit", "unit", "the debug port: log, status, screen, press, profile...")
def _unit(args):
    return tool("usb_debug") + args


@command("video", "unit", "a video of the unit: its screen, enlarged, and its sound")
def _video(args):
    return tool("video") + args


@command("doctor", "app", "what is set up here, and what each part is for")
def _doctor(args):
    sys.path.insert(0, str(HERE))
    import paths
    rows = [("tic6x GCC", paths.toolchain_present(), "building apps (and Enaga)",
             f"unpack the toolchain into {ROOT / 'tools'} (getting-started, step 1)"),
            ("TI cl6x", paths.ti_present(), "faster *.ti.c loops and DSP library", "optional: tools/paths.py, TI_CGT"),
            ("g++ and gcc", bool(shutil.which("g++") and shutil.which("gcc")), "enaga test on this PC",
             "install your system's C++ compiler"),
            ("python-rtmidi", _module("rtmidi"), "the unit over USB (send, install, unit)", "pip install python-rtmidi"),
            ("sounddevice", _module("sounddevice"), "the unit's sound, for enaga video", "pip install sounddevice"),
            ("ffmpeg", bool(shutil.which("ffmpeg")), "enaga video", "install ffmpeg, on the PATH")]
    if REPO:
        rows += [("emulator", paths.emulator_present(), "the test suite, enaga emulate and panel",
                  "clone smpltrek-re and set ENAGA_EMULATOR to its emulator folder"),
                 ("node", bool(shutil.which("node")), "the screen page's tests, the website", "install Node 22")]
    for name, ok, what, fix in rows:
        print(f"{'ok ' if ok else '-- '} {name:14} {what}" + ("" if ok else f"\n     {fix}"))
    return None


def _module(name):
    import importlib.util
    return importlib.util.find_spec(name) is not None


@command("emulate", "enaga", "run Enaga and an app on the emulator, scripted")
def _emulate(args):
    return tool("emulate") + args


@command("panel", "enaga", "play Enaga and an app in the emulator's web panel")
def _panel(args):
    return tool("panel") + args


@command("firmware", "enaga", "build Enaga's firmware and update files")
def _firmware(args):
    return script("firmware/build.py") + args


@command("sdk", "enaga", "make the SDK zip for a tag (enaga sdk v0.6.0)")
def _sdk(args):
    return tool("make_sdk") + args


@command("unit-card", "enaga", "stage the card for a session on a unit")
def _unit_card(args):
    return tool("unit_card") + args


@command("unit-test", "enaga", "the unit test scripts, over USB or --emulator")
def _unit_test(args):
    return tool("unit_test") + args


@command("dry-run", "enaga", "walk a unit session's checklist on the emulator")
def _dry_run(args):
    return tool("unit_dry_run") + args


@command("bench", "enaga", "the DSP library's benchmark, cl6x against GCC")
def _bench(args):
    return tool("bench") + args


@command("screens", "enaga", "the site's screenshots, taken on the emulator")
def _screens(args):
    return tool("site_screens") + args


@command("logo", "enaga", "the logo's images and firmware header from its art")
def _logo(args):
    return tool("logo") + args


@command("catalogue", "enaga", "the Apps page's list, as the site's job makes it")
def _catalogue(args):
    return tool("catalogue") + args


def package_then(how, args):
    """send/install: an app folder is built first (into its usual build folder); an .ENA is sent as it is."""
    if not args or args[0].startswith("-"):
        sys.exit(f"usage: enaga {'send' if how == 'run' else 'install'} APP_FOLDER_OR_ENA"
                 + (" [FOLDER]" if how == "install" else ""))
    source, rest = Path(args[0]).expanduser(), args[1:]
    if source.is_dir():
        sys.path.insert(0, str(HERE))
        import paths
        app = source.resolve()
        out = paths.BUILD / "apps" / app.name if app.is_relative_to(paths.ROOT) else app / "build"
        result = subprocess.run(tool("build_app") + [str(source)])
        if result.returncode:
            sys.exit(result.returncode)
        package = out / "APP.ENA"
        name = app.name.upper()
    else:
        package, name = source, source.stem.upper()
    if how == "install":
        folder = rest[0] if rest and not rest[0].startswith("-") else "".join(
            c for c in name if c.isalnum() or c in "_-")[:31]
        return tool("usb_debug") + ["install", str(package), folder.upper(), "--run",
                                    *[a for a in rest if a != folder]]
    return tool("usb_debug") + ["run", str(package), *rest]


GROUPS = [("app", "Making apps"), ("unit", "A unit on USB"), ("enaga", "Working on Enaga (its repository only)")]


def available():
    return {name: c for name, c in COMMANDS.items() if REPO or c[0] != "enaga"}


def usage():
    lines = ["usage: enaga COMMAND [ARGUMENTS]   (enaga COMMAND --help: that script's own options)", ""]
    for group, title in GROUPS:
        names = [n for n, c in available().items() if c[0] == group]
        if names:
            lines.append(title + ":")
            lines += [f"  {n:10} {available()[n][1]:57} {script_of(n)}" for n in names]
            lines.append("")
    return "\n".join(lines).rstrip()


def script_of(name):
    """What a command runs, as a path from the top, for the list (the scripts work on their own too)."""
    return {"new": "copies template/", "doctor": "checks", "test": "tools/host_test.py | tests/run.py",
            "send": "tools/usb_debug.py run", "install": "tools/usb_debug.py install", "unit": "tools/usb_debug.py",
            "build": "tools/build_app.py", "release": "tools/release_app.py", "firmware": "firmware/build.py",
            "sdk": "tools/make_sdk.py", "unit-card": "tools/unit_card.py", "unit-test": "tools/unit_test.py",
            "dry-run": "tools/unit_dry_run.py", "screens": "tools/site_screens.py"}.get(name, f"tools/{name}.py")


def resolve(argv):
    """The command line `enaga argv` runs, or None for one that ran in here (new, doctor)."""
    if not argv or argv[0] in ("-h", "--help", "help"):
        print(usage())
        return None
    name, args = argv[0], argv[1:]
    if name not in available():
        hint = " (that one is for Enaga's repository)" if name in COMMANDS else ""
        sys.exit(f"enaga: no command {name!r}{hint}; enaga --help lists them")
    return available()[name][2](args)


def main(argv=None):
    cmd = resolve(sys.argv[1:] if argv is None else argv)
    if cmd is None:
        return 0
    interrupted = False
    with subprocess.Popen(cmd) as process:
        while True:
            try:
                code = process.wait()
                return 130 if interrupted and code else code
            except KeyboardInterrupt:          # the script has it too, and ends by itself: video finishes its file
                interrupted = True


if __name__ == "__main__":
    sys.exit(main())
