---
slug: /developers/emulator
sidebar_position: 2
title: Testing without a unit
---

<!-- SPDX-License-Identifier: MIT -->

Enaga's tests run the real firmware and apps on the **SmplTrek emulator**, a cycle-level emulator of the unit's
processor and board from the separate reverse-engineering project
[smpltrek-re](https://github.com/seawaffle/smpltrek-re). You can use it for your own apps: it needs a clone of
smpltrek-re and of Enaga's repository, Enaga's compiler, and your system's own C++20 compiler (`g++` or `clang++`),
which builds the emulator's core on first use.

```bash
git clone https://github.com/seawaffle/smpltrek-re.git
git clone https://github.com/seawaffle/enaga.git
export ENAGA_EMULATOR=$PWD/smpltrek-re/emulator
```

## Playing an app in a browser

`./enaga panel` (`tools/panel.py`) runs an app in the emulator's web panel, with the screen, every control and the
sound:

```bash
cd enaga
./enaga panel ~/my-synth                 # then open http://127.0.0.1:8766 and press Enable audio
./enaga panel ~/my-synth --file "/SAMPLES/Kick.wav=kick.wav"   # more files on the card
```

It builds the firmware and your app, puts them on a fresh card image with any `--file` files, and starts the panel.
Ctrl-C stops it. The emulator runs the synth example at about 0.8 times real speed on a current PC, so a heavy
app breaks up.

**Without the emulator**, `python3 -B tools/web.py ~/my-synth --serve` compiles the app to WebAssembly with
[Emscripten](https://emscripten.org) and plays it on this site's [Try page](pathname:///enaga/try/), served from your
computer. It takes `--file` too. Nothing of the unit is emulated there, so a heavy app plays smoothly, and its load
isn't shown.

## Scripted runs

`./enaga emulate` (`tools/emulate.py`) runs an app for a while, plays scripted key presses and knob turns, and saves
the last screen (`build/emulate/frame.png`), the audio (`build/emulate/audio.wav`) and a report:

```bash
./enaga emulate ~/my-synth --key 32@300000000          # STEP 1 at 300 million cycles
./enaga emulate ~/my-synth --turn 0:3@350000000 --power-off 450000000   # knob A, then switch off
```

`--get CARD_PATH` saves a file from the card afterwards, such as one your app wrote in `stop()`.

**Timing in audio blocks.** A press timed in cycles reaches the app at the firmware's next key sample (every 6 ms, as
on the unit), and which block that is depends on how long your `audio()` takes, so two builds of an app can render
the same music a few blocks apart. Give the time in blocks instead, `@b` and the block counted from the audio's
start, and the app gets the input just before that block in any build:

```bash
./enaga emulate ~/my-synth --key 32@b2300 --turn 0:3@b2400   # STEP 1 at block 2300, knob A at 2400
```

The report's `inputs` give each input's `delivered_block`: the block it reached the app for. That is the one asked
for unless the main loop was drawing a frame just then, when it is the next, as on the unit. In Python:
`Emulation.key_at_block(block, key, down)` and `turn_at_block(block, encoder, detents)`.

In Python, `Emulation` in the same file does each step at a time, for tests of your own.

**Speed.** In a long run, the emulator compiles the code your app spends its time in, with the same C++ compiler. The
results are the same, and later runs of the same build start faster. The compiled code is kept in smpltrek-re's
`work/emulator/blocks`, which grows as you change your app; you can delete it when no emulator is running. Set
`ENAGA_COMPILED=0` to turn compiling off for scripted runs.

## Counting cache misses

The emulator's loads leave out the caches: a buffer layout that thrashes the unit's cache costs nothing here. Its
cache model counts the misses the unit would have, by function:

```bash
./enaga emulate ~/my-synth --cache 1000000000          # count from a billion cycles on
```

The table (also `build/emulate/cache.txt`) gives L2 and L1D misses per audio frame. Keep the whole firmware and
app under 2 L2 misses a frame; the API reference's
[The caches](https://github.com/seawaffle/enaga/blob/main/docs/api.md#the-caches) has the rule behind it.

The emulator isn't the unit: how fast the card is, the exact audio timing and a few hardware details differ, and
Enaga's own checks on a unit cover those ([docs/hardware.md](https://github.com/seawaffle/enaga/blob/main/docs/hardware.md)).
