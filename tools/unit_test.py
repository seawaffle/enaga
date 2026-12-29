#!/usr/bin/env python3
"""Tests on a unit, as scripts: each drives the unit over the debug port (tools/usb_debug.py) and checks what it does.

    python3 -B tools/unit_test.py                         # every script in tests/unit/, on the unit
    python3 -B tools/unit_test.py basics crash            # only those whose names contain one of these
    python3 -B tools/unit_test.py --emulator              # the same scripts on the emulator (needs ENAGA_EMULATOR)
    python3 -B tools/unit_test.py --packages DIR --out DIR --port NAME

A script is a Python file with `run(u)`, `u` the Unit below:

    def run(u):
        u.step("the tone app from RAM")         # a caption, in the transcript
        u.run_app("TONE")                       # packages/TONE.ENA, sent and started (a check)
        u.expect_log(r"tone ready")             # waits up to 5 s for a log line (a check)
        u.press("STEP1"); u.turn("VALUE", 3); u.pad(0, 100)
        u.expect_status("APP_STATUS", "APP RUNNING")
        u.check(u.status()["CRASH"] == "-", "no crash")
        u.screen("after")                       # OUT/<script>-after.png

A failed check is counted and the script goes on; an exception ends the script, counted as a failure. The run
writes OUT/transcript.txt (every step, check and log line) and OUT/results.json, and exits 1 if anything failed.

Apps come by name from the packages folder (NAME.ENA): build/unit-tests/packages when staged by tools/unit_card.py,
else built from examples/, tests/apps/ or tests/unit/ when the toolchain is here. `u.on_unit` is False on the emulator, for the
parts only a unit can show.
"""
import argparse
import importlib.util
import json
import re
import sys
import time
import traceback
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import usb_debug  # noqa: E402

SCRIPTS = HERE.parent / "tests" / "unit"


class Unit:
    """What a script uses: the unit (or the emulator) over the debug port, with checks and a transcript."""

    def __init__(self, client, packages, out, on_unit, say=print):
        self.client, self.packages, self.out, self.on_unit, self.say = client, Path(packages), Path(out), on_unit, say
        self.script, self.passed, self.failed, self.lines = "", 0, 0, []
        self.log_seen = []                       # log lines since the script began
        client.log(True)
        for _ in range(20):                      # the lines the unit kept from before: not this run's
            if not client.log_lines(0.5):
                break

    # ---- the transcript and checks ----

    def step(self, text):
        self.say(f"  - {text}")

    def check(self, ok, what):
        """A check: counted, and in the transcript; the script goes on either way."""
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        self.say(f"    {'ok  ' if ok else 'FAIL'} {what}")
        return bool(ok)

    # ---- the unit's log and state ----

    def logs(self, timeout=0.0):
        """Log lines that came since the last call (waiting up to timeout for one)."""
        new = [text for _, text in self.client.log_lines(timeout)]
        for text in new:
            self.say(f"    log: {text}")
        self.log_seen += new
        return new

    def expect_log(self, pattern, timeout=5.0, since=None):
        """Waits for a log line matching pattern (a regular expression), from `since` (a mark()) or the script's
        start; a check."""
        start = since if since is not None else 0
        end = self.client.clock() + timeout
        while True:
            self.logs(0.1)
            if any(re.search(pattern, text) for text in self.log_seen[start:]):
                return self.check(True, f"log: {pattern}")
            if self.client.clock() >= end:
                return self.check(False, f"log: {pattern} (not within {timeout} s)")

    def mark(self):
        """Where the log is now, for expect_log(since=)."""
        self.logs(0)
        return len(self.log_seen)

    def status(self):
        """STATUS as a dict of NAME: VALUE."""
        return dict(line.split(" ", 1) for line in self.client.status() if " " in line)

    def expect_status(self, name, pattern, timeout=5.0):
        """Waits for STATUS's `name` to match pattern; a check."""
        end, value = self.client.clock() + timeout, None
        while True:
            value = self.status().get(name)
            if value is not None and re.search(pattern, value):
                return self.check(True, f"status {name}: {value}")
            if self.client.clock() >= end:
                return self.check(False, f"status {name}: {value!r}, not {pattern} within {timeout} s")
            self.client.wait(0.2)

    def screen(self, name):
        """The screen as a PNG, OUT/<script>-<name>.png; returns the frame (128 rows of 128 greys)."""
        frame = self.client.screen()
        path = self.out / f"{self.script}-{name}.png"
        path.write_bytes(usb_debug.png(frame))
        self.say(f"    screen: {path.name}")
        return frame

    # ---- input ----

    def press(self, *keys, hold=0.0):
        self.client.press(*keys, hold=hold)
        self.client.release()

    def turn(self, encoder, detents):
        self.client.turn(encoder, detents)
        self.client.release()

    def pad(self, pad, velocity=100, hold=0.0):
        self.client.pad(pad, velocity)
        if hold:
            self.client.wait(hold)
        self.client.pad(pad, 0)
        self.client.release()

    def wait(self, seconds):
        self.client.wait(seconds)
        self.logs(0)

    # ---- apps ----

    def package(self, name):
        path = self.packages / f"{name.upper()}.ENA"
        if not path.exists():
            build(name, path)
        return path.read_bytes()

    def run_app(self, name):
        """packages/NAME.ENA sent and started from RAM; a check that it is running."""
        try:
            return self.check(self.client.send_app(self.package(name)) == "APP RUNNING", f"{name} running")
        except (RuntimeError, TimeoutError) as e:
            return self.check(False, f"{name}: {e}")

    def install_app(self, name, folder, run=False):
        """packages/NAME.ENA written to /ENAGA/APPS/<folder>/APP.ENA (and started); a check."""
        try:
            result = self.client.send_app(self.package(name), folder=folder, run=run)
            return self.check(result == "APP RUNNING" if run else True, f"{name} installed as {folder}")
        except (RuntimeError, TimeoutError) as e:
            return self.check(False, f"{name} as {folder}: {e}")


def build(name, path):
    """An app's package from examples/<name>, tests/apps/<name> or tests/unit/<name> (CHECK), with the toolchain (in
    a checkout). STRESS and a mix's letters after it (tests/unit/mixes.py) is tests/apps/stress under that name."""
    import build_app
    import paths
    folder = "stress" if name.upper().startswith("STRESS") else name.lower()
    for source in (HERE.parent / "examples" / folder, HERE.parent / "tests" / "apps" / folder, SCRIPTS / folder):
        if source.exists():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(build_app.build(source, paths.BUILD / "apps" / f"unit-{name.lower()}", name.upper())["package"])
            return
    raise FileNotFoundError(f"no package {path.name} and no source for it")


def run_scripts(client, scripts, packages, out, on_unit):
    """Runs each script; returns [{"script", "passed", "failed", "error"}]."""
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    transcript = (out / "transcript.txt").open("w")

    def say(text):
        print(text, flush=True)
        transcript.write(text + "\n")
        transcript.flush()

    results = []
    unit = Unit(client, packages, out, on_unit, say)
    for path in scripts:
        spec = importlib.util.spec_from_file_location(f"unit_{path.stem}", path)
        module = importlib.util.module_from_spec(spec)
        unit.logs(0)                             # what came before this script is not its
        unit.script, unit.passed, unit.failed, unit.log_seen = path.stem, 0, 0, []
        say(f"{path.stem} ({time.strftime('%H:%M:%S')})")
        error = None
        try:
            spec.loader.exec_module(module)
            module.run(unit)
            unit.logs(0)
        except Exception as e:                   # the script ends; counted as a failure
            error = f"{type(e).__name__}: {e}"
            say("    ERROR " + error)
            say("".join("      " + line for line in traceback.format_exc().splitlines(True)[-6:]))
            try:
                client.release()
            except Exception:
                pass
        ok = not error and not unit.failed
        say(f"  {'PASS' if ok else 'FAIL'} {unit.passed} ok, {unit.failed} failed" + (", stopped" if error else ""))
        results.append(dict(script=path.stem, passed=unit.passed, failed=unit.failed, error=error))
    transcript.close()
    (out / "results.json").write_text(json.dumps(results, indent=1) + "\n")
    return results


def emulator_client():
    """An emulator with Enaga booted and the debug port open; (client, emulation)."""
    from emulate import Emulation, EmulatorTransport
    emu = Emulation(HERE.parent / "tests" / "apps" / "midi", card_mib=32)   # CHECK's card test writes 4 MiB
    assert emu.run(300_000_000)["error"] is None
    emu.cpu.usb_attach()
    emu.cpu.usb_enumerate()
    transport = EmulatorTransport(emu)
    return usb_debug.Client(transport, clock=transport.clock), emu


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("only", nargs="*", help="run only the scripts whose names contain one of these")
    ap.add_argument("--scripts", type=Path, default=SCRIPTS if SCRIPTS.exists() else HERE / "scripts")
    ap.add_argument("--packages", type=Path, default=None, help="the apps, NAME.ENA (default: ./packages if here, "
                                                                "else build/unit-tests/packages)")
    ap.add_argument("--out", type=Path, default=None, help="where the transcript, results and screens go")
    ap.add_argument("--port", help="a part of the debug port's name")
    ap.add_argument("--emulator", action="store_true", help="run on the emulator instead of a unit")
    args = ap.parse_args(argv)
    scripts = sorted(p for p in args.scripts.glob("*.py") if not args.only or any(o in p.stem for o in args.only))
    if not scripts:
        print(f"unit_test: no scripts in {args.scripts}", file=sys.stderr)
        return 2
    packages = args.packages or (HERE / "packages" if (HERE / "packages").exists()
                                 else HERE.parent / "build" / "unit-tests" / "packages")
    if not args.packages and packages.parent.name == "unit-tests" and packages.parent.parent.name == "build":
        for old in packages.glob("*.ENA"):        # a checkout's cache, from earlier sources: built again as needed
            old.unlink()
    out = args.out or Path.cwd() / ("unit-test-" + time.strftime("%Y%m%d-%H%M%S"))
    if args.emulator:
        client, emu = emulator_client()
    else:
        client, emu = usb_debug.open_port(args.port), None
    try:
        results = run_scripts(client, scripts, packages, out, on_unit=not args.emulator)
    finally:
        if emu:
            emu.close()
    failed = [r["script"] for r in results if r["failed"] or r["error"]]
    print(f"{len(results) - len(failed)} of {len(results)} scripts passed" + (f"; failed: {', '.join(failed)}" if failed
          else "") + f"\nin {out}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
