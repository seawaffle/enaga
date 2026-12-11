---
slug: /developers/debug-port
sidebar_position: 3
title: The debug port
---

<!-- SPDX-License-Identifier: MIT -->

A unit running Enaga has a second USB MIDI port, the debug port. `enaga unit` (the SDK's `tools/usb_debug.py`) uses
it to:

- follow the log as it happens, including your app's `enaga::log` lines;
- read Enaga's state: the app, crashes, audio load, USB, MIDI and card counters;
- take screenshots of the display;
- press keys, turn knobs and press pads, from the command line or a Python script;
- send an app and start it from memory, or install it to the card;
- write data files to an app's folder on the card;
- sample where the CPU spends its time, by function.

The debug port changes nothing for apps: it sends nothing until a computer asks, and an app's own USB MIDI keeps
working beside it. This site's [Connect](pathname:///enaga/connect/) and [Apps](pathname:///enaga/apps/) pages use
it too, from the browser.

## Setting up

You need Python 3.9 or newer and python-rtmidi, on Windows, macOS or Linux, and the unit on USB:

```bash
pip install python-rtmidi
enaga unit status
```

The tool finds the debug port by asking each Enaga MIDI port, and prints the one it chose. `enaga unit ports` lists
the MIDI ports, and `--port NAME` picks one.

- **One program at a time:** on Windows only one program can open a MIDI port. Close anything holding the debug
  port, including this site's pages, first.
- **WSL** doesn't see the PC's MIDI ports: run the tool with Windows' own Python, as `python enaga unit status` in the
  SDK's folder.
- **Matching versions:** the tool needs the firmware it came with.
- **The Connect and Apps pages** log what goes wrong to the browser's developer console (F12, then Console), each
  line starting `[Enaga]`. Choose the Verbose level to also see messages the page didn't expect.

## Recording a video

`enaga video jam.mp4` records the unit's display, enlarged, and its stereo output over the same cable, until Ctrl-C, and
writes a video. `--shape wide` and `--shape tall` put the display in a 1920 × 1080 or 1080 × 1920 frame, and `--keep`
keeps the sound as a WAV file too. It needs [ffmpeg](https://ffmpeg.org/download.html) and one more package:

```bash
pip install sounddevice
enaga video jam.mp4
```

It is newer than release 0.6.0: until the next release, run it from
[Enaga's repository](https://github.com/seawaffle/enaga), as `./enaga video` (`python enaga video` on Windows). The
guide has [all its options](https://github.com/seawaffle/enaga/blob/main/docs/usb-debug.md#recording-a-video).

## Commands

| Command | Does |
|---|---|
| `log` | the last 32 log lines, then each new one, until Ctrl-C; `--out FILE` keeps a copy |
| `status` | Enaga's state, one `NAME VALUE` line each |
| `screen shot.png` | the display as a PNG |
| `press KEY [KEY ...]` | keys pressed together, then let go; `--hold MS` |
| `turn ENCODER DETENTS` | a knob, A–D or VALUE; negative turns it anticlockwise |
| `pad PAD` | pad 0–14 pressed and let go; `--velocity`, `--hold MS` |
| `release` | lets go of everything held from the computer |
| `run APP.ENA` | sends an app and starts it from memory, gone after a switch-off |
| `install APP.ENA FOLDER [--run]` | writes it to `/ENAGA/APPS/FOLDER/APP.ENA`, and starts it |
| `push LOCAL PATH` | writes a data file to the card, at a PATH under `/ENAGA/DATA/<FOLDER>/` (only there); the running app stops first |
| `profile --app APP.ELF` | where the CPU spends its time, by function, from samples taken on the unit; `--seconds` (5) |

Key names are `STEP1`–`STEP16`, `F1`–`F8`, `OK`, `CLR`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `SELECT_LEFT`,
`SELECT_RIGHT`, `OCTAVE_LEFT`, `OCTAVE_RIGHT`, `PUSH_A`–`PUSH_D`, `PUSH_VALUE` and `POWER` (only with `F1`, for the
menu):

```bash
enaga unit press F1 POWER          # open the menu
enaga unit screen menu.png         # see it
enaga unit pad 5 --velocity 30     # a soft hit on pad 5
```

While input comes from the computer, a small square shows at the top right of the unit's screen; touching anything
on the unit takes over again.

The whole protocol, for writing your own tools, is in
[docs/usb-debug.md](https://github.com/seawaffle/enaga/blob/main/docs/usb-debug.md).
