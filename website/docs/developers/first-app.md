---
slug: /developers/first-app
sidebar_position: 1
title: Your first app
---

<!-- SPDX-License-Identifier: MIT -->

From an empty folder to your own app running on a SmplTrek. You need:

- a Linux PC (x86-64) with Python 3.10 or newer. Windows works through WSL;
- a SmplTrek with Enaga installed ([Install](../users/install.mdx)).

The prebuilt compiler needs glibc 2.38 or newer and libzstd: Ubuntu 24.04, Debian 13 and Fedora 39 or newer have
both. On anything older, build the compiler from its source, published beside it with each release.

:::note The same version everywhere
The SDK, the compiler and the firmware on the unit must come from the same release. The app interface changes
between versions until 1.0, and an app built for another version doesn't start.
:::

## 1. Get the SDK and the compiler

From the [Releases page](https://github.com/seawaffle/enaga/releases) of the version on your unit, download
`enaga-sdk-<version>.zip` and `enaga-toolchain-<version>-linux-x86_64.tar.xz`. Unpack the SDK, then the compiler into
its `tools/` folder, where the build tool looks for it:

```bash
unzip enaga-sdk-<version>.zip
tar -xf enaga-toolchain-<version>-linux-x86_64.tar.xz -C enaga-sdk-<version>/tools
```

The SDK's `enaga` command runs its tools. Put the SDK's folder on your PATH (add the line to `~/.bashrc` to keep
it), and check what's set up:

```bash
export PATH="$PWD/enaga-sdk-<version>:$PATH"
enaga doctor
```

`enaga` alone lists every command and the script in the SDK's `tools/` that each one runs.

## 2. Make your app

Make a folder for it, anywhere, from the SDK's template. Its name becomes the app's name in Enaga's menu, in upper
case:

```bash
enaga new ~/my-synth
```

`app.cpp` is a small synth with one voice: the pads and MIDI notes play it, and knobs A to D set its wave, attack,
release and level. Every `.cpp` and `.c` file in the folder is part of the app, and `icon.txt` is its icon in the
menu, 16 lines of 16 greys from `0` (black) to `F` (white).

## 3. Build it

```bash
enaga build ~/my-synth
```

This writes `~/my-synth/build/APP.ENA`, the package for the unit. Warnings stop the build. While you're chasing a
bug, add `--checks`: the app then stops at the first null or misaligned pointer it uses, and Enaga's status page
names the file and line.

## 4. Run it on the unit

With the unit on USB, send the app straight into its memory. The app isn't written to the card, and switching off
forgets it. What it saves goes to `/ENAGA/DATA/TRY/` and its name, while an installed app's own folder is
`/ENAGA/DATA/` and its folder name:

```bash
pip install python-rtmidi
enaga send ~/my-synth
```

Play a pad. When you're happy with it, install it to the card as MYSYNTH, so it's in the menu from then on:

```bash
enaga install ~/my-synth MYSYNTH
```

Given a folder, both build the app first. `enaga unit log` follows your `enaga::log` lines as they happen ([The debug port](./debug-port.md)). Without a
unit, the [emulator](./emulator.md) runs the same package.

## 5. Change it

Things to try in `app.cpp`, building and sending again after each:
- Change `kFirstNote` so the pads start an octave lower.
- Add a fifth parameter, a filter cutoff with `Svf` from `<enaga/dsp.hpp>`. The page puts parameters in groups of
  four, and the selection buttons switch between groups.
- Draw your own icon in `icon.txt`.

## The rules that matter most

- **Two contexts.** Events, `update` and `draw` run in the main loop; `audio()` runs every 64 frames (1.33 ms) and
  must never wait. Share state between them in single words, each written by one side only, as the template does.
- **No libc.** `<cmath>` has the float functions (`std::sin(x)` on a float; there are no double functions), and the
  DSP library's own math is faster, for audio code. `enaga::ui::Line` puts numbers into text, and
  `<enaga/string.h>` has `strcmp`, `memcpy` and their kin.
- **Allocate in `init()`.** `new` works, but never in `audio()`. When memory runs out, a plain `new` stops the
  app ("out of memory"); to cope instead, use `new (std::nothrow)` (from `<new>`), which returns `nullptr`.
- **Packed data** at odd addresses (file formats, SysEx): read and write it with `<enaga/bytes.hpp>`. A misaligned
  32-bit access on this processor doesn't fault; it quietly uses the wrong address.
- **A null pointer** read returns garbage rather than crashing. `--checks` catches both.

## Where next

- [`docs/api.md`](https://github.com/seawaffle/enaga/blob/main/docs/api.md): the reference, header by header.
- The examples: `tone` the smallest app, `widgets` the UI toolkit, `synth` a full instrument with patches on the
  card, `sampler` WAV files on the pads with its sound tested on a PC, `recorder` the input to WAV files.
- To test sound code on your PC: tests in a `tests/` folder in your app, run with
  `enaga test ~/my-synth`. It needs only g++ and gcc.
- If your app does heavy sound processing of its own, [TI's compiler](./cl6x.md) makes those loops 2 to 10 times
  faster than GCC. It's free and optional.
- To share it: the template already has an `enaga-app.json` and a release workflow. [Publishing an
  app](./publishing.md) puts it on the Apps page from your own GitHub repository.
