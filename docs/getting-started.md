# Getting started

From an empty folder to your own app running on a SmplTrek. You need:
- a Linux PC (x86-64) with Python 3.10 or newer. Windows works through WSL.
- a SmplTrek with Enaga installed, its SD card and a card reader. Installing Enaga is in the project's README,
  ["Installing"](https://github.com/seawaffle/enaga#installing): the firmware file from the same release goes on
  the card, and the unit's own SYSTEM UPDATE installs it (an official update puts the original firmware back).

The prebuilt compiler needs glibc 2.38 or newer and libzstd. Ubuntu 24.04, Debian 13 and Fedora 39 or newer
have both. On anything older, build the compiler from source instead (step 1, last paragraph).

## 1. Get the SDK and the compiler

From the [Releases](https://github.com/seawaffle/enaga/releases) page of the version you run, download:
- `enaga-sdk-<version>.zip`: the headers, the app runtime, the build tool, a template and the examples.
- `enaga-toolchain-<version>-linux-x86_64.tar.xz`: GCC 13.3 for the C6748.

In the folder you downloaded them to, unpack the SDK, then the compiler into the SDK's `tools/` folder, where the
build tool looks for it. The commands from here on run in that folder:

```sh
unzip enaga-sdk-v0.5.0.zip
tar -xf enaga-toolchain-v0.5.0-linux-x86_64.tar.xz -C enaga-sdk-v0.5.0/tools
```

You should now have `enaga-sdk-v0.5.0/tools/tic6x/bin/tic6x-elf-g++`. The SDK and the toolchain are the same
version as the firmware, and an app needs firmware of the same version: the interface is provisional until 1.0.

The SDK's `enaga` command runs its tools. Put the SDK's folder on your PATH (add the line to `~/.bashrc` to keep
it), and check what's set up:

```sh
export PATH="$PWD/enaga-sdk-v0.5.0:$PATH"
enaga doctor
enaga                  # every command, and the script each one runs
```

The compiler's source is published next to it (`enaga-toolchain-<version>-source.tar`, with how it was built).
To build it yourself instead, use `build_tic6x_binutils.sh`, then `build_tic6x_gcc.sh`, from that archive or
the repository's `tools/`. That needs flex, bison and a C++ compiler, and takes 20-30 minutes. Point
`ENAGA_TOOLCHAIN` at the result if it is not in the SDK's `tools/tic6x`.

## 2. Make your app

Make a folder for it, anywhere, from the SDK's template. Its name becomes the app's name in the Enaga menu, in
upper case (`my-synth` shows as MY-SYNTH), unless you give the build another (step 3):

```sh
enaga new ~/my-synth
```

(That copies `template/` and puts the folder's name in its `enaga-app.json`: `cp -r` of the template works too.)

`app.cpp` is a small synth with one voice: the pads and MIDI notes play it, and knobs A-D set its wave, attack,
release and level. Every `.cpp` and `.c` file in the folder is part of the app. `icon.txt` is its icon in the menu,
16 lines of 16 greys from `0` (black) to `F` (white).

## 3. Build it

```sh
enaga build ~/my-synth
```

This runs the SDK's `tools/build_app.py` and writes `~/my-synth/build/APP.ENA`, the package you put on the card. Warnings stop the build
(`-Werror`). `--name "MY SYNTH"` sets the name shown in the menu (up to 23 characters). `--checks` builds a
debugging version that stops at the first null or misaligned pointer your code uses, with the file and line as
the reason on Enaga's status page (docs/api.md, "Null pointers").

The DSP library is linked into every app. The SDK comes with it already compiled by TI's C6000 compiler (cl6x),
in `runtime/prebuilt/`, whose inner loops run several times faster than GCC's, so you need nothing more for
that. The tool's last line says which library your app got. If you change the library's sources
(`runtime/dsp/`, `runtime/libm.c`, `include/enaga/dsp*`), the prebuilt copy no longer matches them and GCC
builds the library instead: everything still works, with less audio headroom. With cl6x itself installed (free
from TI) in `~/ti/ti-cgt-c6000_*`, the build tool compiles the library with it, edited or not, and also builds
your own files named `*.ti.c` with it (docs/api.md, "Writing inner loops for cl6x"). Set `ENAGA_TI_CGT` to use a
cl6x installed elsewhere, or to `none` for GCC only, the library included.

When it is not the prebuilt copy, the DSP library is built once, into the SDK's own `build/` folder, and again
only when the SDK changes, so the SDK folder must be writable.

## 4. Put it on the card

Each app has a folder under `/ENAGA/APPS` on the card, with a name of up to 31 capital letters, digits, `_` or `-`.
That folder name is the app's *package name*: it also names the app's data folder
(`/ENAGA/DATA/<name>`), so keep it when you update the app. It is separate from the name the menu shows, which
comes from the build (step 2), so here the folder is MYSYNTH and the menu says MY-SYNTH.

```sh
mkdir -p /media/$USER/SDCARD/ENAGA/APPS/MYSYNTH
cp ~/my-synth/build/APP.ENA /media/$USER/SDCARD/ENAGA/APPS/MYSYNTH/
```

(Your card's mount point may differ.) Eject the card, put it back in the SmplTrek and switch on. Or, with the unit
on USB and `pip install python-rtmidi` done, `enaga install ~/my-synth MYSYNTH` builds it, writes it to the card
and starts it, with no card swap (`enaga send` runs it from memory instead). Enaga starts the
last app that ran (or the only one installed). **F1 + POWER** opens the menu: choose MY-SYNTH and press OK. Play
a pad.

If the app does not start, the menu says why (a build for another version, say). `enaga::log` lines and crash
reasons are on the menu's STATUS page.

## 5. Change it

Things to try in `app.cpp`, building and copying again after each:
- Change `kFirstNote` so the pads start an octave lower.
- Add a fifth parameter (a filter cutoff, with `Svf` from `<enaga/dsp.hpp>`). The page puts parameters in groups
  of four, and the selection buttons switch between groups.
- Draw your own icon in `icon.txt`.

The rules that matter most:
- **Two contexts.** The main context gets events and draws; `audio()` runs every 64 frames (1.33 ms) and must
  never wait. Share state between them in single words, each written by one side only, as the template does.
- **No libc.** `<cmath>` works for float math (`std::sin(x)` on a float; there are no double functions), and the
  DSP library's own math (`enaga::dsp::sin`, `tanh`, `exp2`, `semitones` and the rest) is faster, for audio
  code. Use `enaga::ui::Line` to put numbers into text, and `<enaga/string.h>` for `strcmp`, `memcpy` and their
  kin.
- **Allocate in `init()`.** `new` works, but never in `audio()`.
- **Big buffers used together** (delay lines): allocate each with its own `new`, not as slices of one block 64
  KiB apart, or the cache thrashes on the unit though the emulator's load doesn't show it. `docs/api.md`, "The
  caches", has the rule and how to count the misses on the emulator.
- **Packed data** (file formats, SysEx) at odd addresses: read and write it with `<enaga/bytes.hpp>`. A misaligned
  32-bit access on this processor does not fault; it silently uses the wrong address.
- **A null pointer** read returns garbage, not a crash.

## 6. Publish it

To put your app on Enaga's [Apps page](https://seawaffle.github.io/enaga/apps/), where users try and install
apps from the browser, release it from a public GitHub repository. Nobody reviews or approves it: the page picks
up each release by itself, within about six hours.

1. Edit `enaga-app.json` in your app's folder (the template has one): the `folder` and `name` above, a `summary`
   and a `description`, and optionally a `thumbnail` PNG. `"enaga"` is this SDK's release (`VERSION`), the oldest
   Enaga your app runs on. `enaga release --check`, in the app's folder, checks it.
2. Push the folder to a public GitHub repository, with the template's `.github/workflows/release.yml`.
3. Give the repository the topic `enaga-app` (on GitHub: the gear beside About).
4. Tag a version and push it: `git tag v1.0.0`, then `git push --tags`. The workflow builds the app with this SDK
   and attaches it to the release as `MYSYNTH.ENA`.

The site's guide, [Publishing an app](https://seawaffle.github.io/enaga/docs/developers/publishing/), has the
details: every field, what the page checks, and which releases of Enaga an app is offered for.

## Where next

- `docs/api.md`: the reference, header by header.
- `examples/tone`: the smallest app. `examples/widgets`: the UI toolkit's widgets. `examples/synth`: a full
  instrument (eight voices, filters, effects, patches on the card). `examples/sampler`: WAV files on the pads,
  trimmed and tuned on a waveform, with its sound tested on a PC. `examples/recorder`: the input recorded to WAV
  files in `/RECORD` (`wav::Writer`).
- To test sound code on your PC: put tests in a `tests/` folder in your app and run `enaga test ~/my-app` (the
  SDK's `tools/host_test.py`). It needs only g++ and gcc. `docs/api.md`, "Testing on a PC", has the
  helpers, and `examples/sampler/tests/engine.cpp` is an example.
- To see into your app on the unit: `enaga unit log` follows the log (your `enaga::log` lines) as it happens;
  `enaga unit screen shot.png`, `press`, `turn`, `pad` and `profile` take screenshots, work the controls and show
  where the time goes (the SDK's `tools/usb_debug.py`). `docs/usb-debug.md` has the guide.
- To run whole apps without a unit: the emulator is public, in
  [smpltrek-re](https://github.com/seawaffle/smpltrek-re). With a clone of it and of Enaga's repository
  (its README, ["Testing without a unit"](https://github.com/seawaffle/enaga#testing-without-a-unit)),
  `tools/panel.py` plays any app folder in a browser, with the screen, the controls and the sound.
