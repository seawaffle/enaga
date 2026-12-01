#!/usr/bin/env python3
"""The site's screenshots of the unit, taken on the emulator: website/static/img/screens/*.png, 128 x 128 (the site
shows them with square pixels). Run again when an app's screen or the menu changes.

    ENAGA_EMULATOR=/path/to/emulator python3 -B tools/site_screens.py

menu.png: the menu with the examples installed; status.png: the status page on a card with no apps (what an
install ends on); one per example app as it starts (synth.png, tone.png after STEP 3, sampler.png, recorder.png,
widgets.png).
"""
import io
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402

OUT = paths.ROOT / "website" / "static" / "img" / "screens"
MS = 372_000
STEP1, DOWN = 32, 25
APPS = {"SYNTH": "synth", "TONE": "tone", "SAMPLER": "sampler", "RECORDER": "recorder", "WIDGETS": "widgets"}


def save(emu, name):
    from display import png                  # the emulator's (on the path once an Emulation exists)
    frame, oled = emu.cpu.oled_frame()
    if not oled["complete_frames"]:
        raise RuntimeError(f"{name}: no frame drawn")
    (OUT / f"{name}.png").write_bytes(png(frame))
    print(f"wrote {OUT / name}.png")


def press(emu, key):
    emu.key(key, True)
    emu.run(40 * MS)
    emu.key(key, False)
    emu.run(40 * MS)


def main():
    from emulate import Emulation
    if not paths.emulator_present():
        print("set ENAGA_EMULATOR to the SmplTrek emulator directory (README.md, \"Testing without a unit\")", file=sys.stderr)
        return 2
    OUT.mkdir(parents=True, exist_ok=True)
    for name, folder in APPS.items():
        with Emulation(paths.ROOT / "examples" / folder, name=name, card_mib=16) as emu:
            emu.run(700 * MS)
            if name == "TONE":
                press(emu, STEP1 + 2)
            emu.run(200 * MS)
            save(emu, folder)
    work = paths.BUILD / "site-screens"
    work.mkdir(parents=True, exist_ok=True)
    files = {}
    for name, folder in APPS.items():
        package = build_app.build(paths.ROOT / "examples" / folder, paths.BUILD / "apps" / folder, name.title())["package"]
        (work / f"{name}.ENA").write_bytes(package)
        files[f"/ENAGA/APPS/{name}/APP.ENA"] = work / f"{name}.ENA"
    with Emulation(card_files=files, card_mib=16) as emu:
        emu.run(800 * MS)
        press(emu, DOWN)
        press(emu, DOWN)
        emu.run(100 * MS)
        save(emu, "menu")
    (work / "README.TXT").write_text("a card with no apps\n")
    with Emulation(card_files={"/README.TXT": work / "README.TXT"}, card_mib=16) as emu:
        emu.run(800 * MS)
        save(emu, "status")
    return 0


if __name__ == "__main__":
    sys.exit(main())
