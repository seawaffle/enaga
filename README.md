# <picture><source media="(prefers-color-scheme: dark)" srcset="docs/img/icon-dark.png"><img src="docs/img/icon.png" alt="" width="34" height="32"></picture> Enaga

Enaga is replacement firmware for the **Sonicware SmplTrek** that turns it into a platform for apps. The
**Lofi-12 XT** and **CyDrums** are the same board with differently printed panels, and the build makes an update
file for each, but Enaga has only run on a SmplTrek so far (below, "Installing"). An app
is a whole instrument written in C++: Enaga starts it from the SD card, hands it the pads, keys, encoders,
display and a real-time audio callback, and recovers cleanly if it crashes.

**Status: 1.0 released.** Enaga runs on a SmplTrek: the kernel, audio engine, display, keys, pads, SD card,
USB and the Enaga menu with app switching have all run on units, in 34 sessions so far (docs/hardware.md "Checks
on a unit"), and everything is also tested on an emulator. The app interface (`include/enaga/abi.h`) is stable
from 1.0: apps built for it keep running on every 1.x (below, "Installing").
The site, [seawaffle.github.io/enaga](https://seawaffle.github.io/enaga/), has the guide for users, apps to
install from the browser, and the unit's screen and controls over USB (its source is in `website/`).
The app interface is documented in [docs/api.md](docs/api.md); the design and plan are in
[docs/design.md](docs/design.md); the hardware facts Enaga relies on are in [docs/hardware.md](docs/hardware.md),
most of them established by [smpltrek-re](https://github.com/seawaffle/smpltrek-re). A unit's log, screen and
controls are reachable over USB with `tools/usb_debug.py` ([docs/usb-debug.md](docs/usb-debug.md)).

## Writing an app

To write apps without this repository, each release has an SDK and a prebuilt compiler:
[docs/getting-started.md](docs/getting-started.md) goes from an empty folder to an app on the card. `template/`
is the app to start from.

```cpp
#include <enaga/app.hpp>

class Beep : public enaga::App {
public:
    void on_key(int key, bool down) override { if (key == ENAGA_KEY_F5) playing_ = down; }
    void audio(const float *, float *out, uint32_t frames) override {   // input unused
        for (uint32_t i = 0; i < frames; i++) {
            float s = 0.0f;
            if (playing_) s = (phase_++ & 32) ? 0.2f : -0.2f;   // a 750 Hz square wave
            out[2 * i] = out[2 * i + 1] = s;                    // interleaved stereo, full scale +-1.0
        }
    }
    void draw(enaga::Canvas &canvas) override { canvas.clear(); canvas.text(0, 0, "BEEP"); }

private:
    volatile bool playing_ = false;                      // written in the main context, read in audio
    uint32_t phase_ = 0;
};

ENAGA_APP(Beep)
```

The points below are the overview; [docs/api.md](docs/api.md) is the full reference, header by header.

- `init`, `update(ms)`, `draw(canvas)`, `stop`, `on_key`, `on_encoder`, `on_pad_press(pad, velocity)`,
  `on_pad_release`, `on_pad_pressure` (aftertouch, 0-127), `on_pad` (every raw pressure reading) run in Enaga's main loop, which sleeps between
  interrupts: a pass, so `update`, runs at least 750 times a second (after every audio block), not flat out.
  `audio` runs in the audio interrupt every 64 frames (1.33 ms at 48 kHz) and must not block, allocate,
  draw or touch files.
- The canvas is 128 x 128 pixels, one byte per pixel, grey 0 (black) to 15.
- Apps are C++20 with `-fno-exceptions -fno-rtti`. The freestanding standard library offers headers such as
  `<array>`, `<algorithm>`, `<span>`, `<optional>`, `<variant>`, `<type_traits>`, `<bit>`, `<atomic>` and
  `<numbers>`. `new`/`delete` work on the app's heap (everything above Enaga, about 124 MiB). `<cmath>`
  has the standard float functions (no double ones); there are no allocating standard containers. Global destructors never run: Enaga discards an app's
  memory after calling `stop()`. A function's stack frame is limited to 16 KiB and VLAs and `alloca` are
  refused at build time (Enaga's interrupt entry protects the 16 KiB below the stack pointer; see
  `firmware/start.s`): put large arrays in statics or on the heap.
- Panel LEDs by name, levels 0-10, from the main loop: `enaga::pad_led(pad, r, g, b)`, `step_led(n, red, green)`,
  `button_led(key, red, green)`, `vol_led`, `mic_led`, `value_led`. Enaga switches them all off when an app stops.
- `<enaga/dsp.hpp>` is the DSP library: fast math (`exp2`, `semitones`, `sin`, `tanh`, `sqrt`, `pow`, `atan2`,
  `tan_pi`, decibels and more), band-limited oscillators, wavetable oscillators on the app's tables (with a morph between two),
  a state-variable filter (and a two-stage cascade), cookbook biquads (low- and high-pass, band-pass, notch,
  all-pass, peak, shelves), FIR filters on the app's taps, a one-pole, a DC blocker, ADSR envelopes, LFOs, delay
  lines (with modulated, interpolated block reads), a chorus, a stereo delay and a reverb; a compressor (with a side
  chain), a look-ahead limiter and a bitcrusher; hard sync between oscillators
  (`Oscillator::sync_add`, band-limited); samples in memory and a sample player (cubic interpolation, loops,
  reverse), sample format and rate conversion, and voice allocation (`VoiceAllocator`, `NoteStack`). Its classes wrap a C interface, `<enaga/dsp.h>`:
  plain state structs, per-sample steps, and block functions that process a buffer per call (`Svf::process`,
  `Envelope::render`, `Oscillator::render_add`, `StereoDelay::process`, `Reverb::process`, delay-line block reads
  and writes, buffer arithmetic such as `enaga_mix`, `enaga_multiply`, `enaga_ramp_stereo_add`, and `exp2`, `tan_pi` and
  `reciprocal` over a buffer, for control values gathered across voices). The block functions (`runtime/dsp`) are built with TI's C6000 compiler (cl6x) when it
  is installed, several times faster than GCC's code, and with GCC otherwise; both give the same samples. Process
  in blocks: per-sample `step()` calls are there for code that needs them (feedback loops), but compile with GCC.
- Inner loops of your own can go in `*.ti.c` files, built by cl6x the same way (see "Building"). cl6x pipelines
  only loops without branches inside: use `cond ? a : b` selects rather than `if`. The files must be C, compile
  with GCC too, and export plain C functions, since C++ objects don't mix between the two compilers; they can
  include `<enaga/dsp.h>` and work on the library's state. Everything else builds with GCC (`-O2
  -funroll-loops`). The synth's worst case takes 30% of the audio budget with cl6x and 65% with GCC alone
  (emulator figures).
- `<enaga/files.hpp>` reads and writes the SD card (FAT or exFAT, long names; paths like `/SAMPLES/Kick 01.wav`).
  Small files at once: `files::save(path, data, bytes)` (safe against a pulled card: the old file or the new one
  survives) and `files::read_all`. Large ones in the background, with a callback in the main context when done:
  `files::load`, `files::list`, and `files::File` reads and writes. An app reads anywhere and writes in its own
  folder (`files::data_folder()`, `/ENAGA/DATA/<package name>`), `/SAMPLES` and `/RECORD`. `on_card(bool)` says
  when the card is removed or inserted. Not from `audio()`, except streams: `files::Stream` plays a file into
  `audio()` or records one from it through a ring buffer Enaga keeps filled or drained in the main loop, and
  `<enaga/wav.hpp>` reads and writes WAV headers, and its `Loader` reads a whole file into a sample in the
  background, converted to 48 kHz. `<enaga/queue.hpp>` passes events from one context to the other. `<enaga/sequencer.hpp>` turns the clock's ticks into steps (with swing),
  ends notes after their length (no stuck notes) and has step probability and conditions; `<enaga/music.hpp>` has
  note names, scales and tempo conversions. `<enaga/settings.hpp>` keeps an app's own settings
  (`settings.get("TEMPO", 120)`, `settings.set("TEMPO", tempo)`, `save()`) as text in its data folder.
- `enaga::system::open_menu()` opens the Enaga menu as F1 + POWER does; `enaga::system::set_busy(true)` keeps the
  unit from switching itself off (the AUTO OFF setting) while the app works unattended, e.g. recording;
  `enaga::system::speaker(false)` mutes the built-in speaker (e.g. while monitoring the built-in microphone). `headphones()` says whether headphones are plugged in; `device()`
  says which of the SmplTrek, Lofi-12 XT and CyDrums Enaga runs on; `input(source, level)` chooses the audio
  input (built-in mic, Hi-Z, dynamic mic, stereo or mono line, or the computer over USB; LOW, NORMAL or HIGH).
- USB audio: the unit is a class-compliant USB audio interface (48 kHz, 16-bit, stereo each way) beside USB MIDI;
  the computer's audio is an input source, and the app's output goes to the computer.
- MIDI on the DIN jacks and over USB (the unit is a class-compliant USB MIDI device): `on_midi(message)` and
  `on_midi_sysex` receive (running status, real-time, SysEx and active sensing handled), `<enaga/midi.hpp>` sends
  (notes, controls, clock, SysEx, raw bytes), and the user's MIDI CH, MIDI THRU, MIDI IN and MIDI OUT settings
  live in the Enaga menu.
- A tempo clock at 96 ticks to the quarter note (`<enaga/clock.hpp>`): driven by the app, by MIDI clock or by
  SYNC IN pulses (the CLOCK SRC setting); `ticks()` in the audio callback gives each tick's frame; transport
  events; MIDI clock out and SYNC out follow it.
- `enaga::fatal(reason)` stops the app; Enaga shows the reason and keeps running. Enaga's watchdog stops an
  app the same way when a main-loop call (including `init` and `stop`) has not returned after 1 s, or `audio`
  after 100 ms; `stop` has 3 s in all, even while it is saving to the card. When an app is switched away from,
  its sound fades out before `stop` is called.

See `examples/tone` for a minimal app and `examples/synth` for a whole instrument: an eight-voice virtual
analogue synthesizer with hard sync and a ring modulator, a filter, three envelopes, two LFOs that can fade in,
a modulation matrix, unison, chorus, delay and reverb, played from the pads and STEP keys, edited page by
page, with sixteen user patch slots and the last sound kept on the card. `examples/widgets` shows the UI toolkit
(`<enaga/ui.hpp>`): a list and a grid, a page of parameters on the knobs in rows or columns, text entry, a
confirmation dialog, a map of the pads and a file browser, with a status line, key hints, notices and input
meters. The toolkit also draws waveforms: a sample's, zoomed and marked (`Waveform`), or a short buffer's
(`scope`). `examples/sampler` puts a WAV file on each pad (loaded in the background from `/SAMPLES`), trimmed,
tuned and reversed on a waveform, eight voices through a limiter. `examples/recorder` records the input to WAV
files (16-bit, 24-bit or float) with `wav::Writer`, which converts `audio()`'s floats and writes the header when
the take is closed.

An app's sound can be tested on a PC: `tools/host_test.py` builds each `tests/*.cpp` in an app's folder with the
app's sources, the DSP library and a stand-in for Enaga's host table, using the PC's g++, and runs it
(`--sanitize` adds AddressSanitizer and UBSan). `<enaga/testing.hpp>` has test signals, block runners,
measurements, checks, and WAV files in and out. `examples/sampler/tests` is an example.

## Building

Requirements: Linux, Python 3.10 or newer, host `gcc`/`g++`, and the GCC cross-compiler for TI C6000
(`tic6x-elf`, with C++), built once from source by the scripts in `tools/`:

```sh
tools/build_tic6x_binutils.sh       # a few minutes; installs into tools/tic6x
tools/build_tic6x_gcc.sh            # 10-30 minutes
```

Set `ENAGA_TOOLCHAIN` to use an existing installation elsewhere. Optionally install TI's C6000 code generation
tools (free from TI; tested with 8.5.0.LTS) for the DSP library and `*.ti.c` files: `tools/paths.py` uses the newest
`~/ti/ti-cgt-c6000_*`, or `ENAGA_TI_CGT` (`ENAGA_TI_CGT=none` builds them with GCC). The library is built once
into `build/dsplib/` and again when it changes. A release's SDK carries the library prebuilt by cl6x
(`runtime/prebuilt/`, `tools/make_sdk.py --prebuilt`), which apps link when the developer has no cl6x and the
library's sources are unchanged. Then:

```sh
./enaga build examples/tone                     # -> build/apps/tone/APP.ENA (tools/build_app.py)
./enaga firmware                                # -> build/firmware/<device>/<card name>, ENAGA_1_0_0.bin
```

`./enaga` alone lists every command, grouped (making apps, a unit on USB, working on Enaga), with the script in
`tools/` each one runs; the scripts work on their own too. `./enaga doctor` says what is set up here and what each
part is for. On Windows: `python enaga ...`.

## Installing

1.0.0 runs on a SmplTrek, and its app interface is stable: apps built for 1.0 keep running and building on every
1.x (docs/api.md, "Compatibility"). Open items are in docs/design.md.
The Lofi-12 XT and CyDrums files are **untested**: their update format is checked against official releases,
but nobody has installed Enaga on one, and what their own bootloaders leave behind is unknown. Only try one if
you are prepared to restore it with its official update.

Each version tag (`v0.1.0`, ...) publishes the three update files on the repository's Releases page, one zip
per device, built by `.github/workflows/release.yml` (the tag must match `VERSION` in `firmware/build.py`).

1. Copy the file for your device to the root of the SD card, keeping its name: `build/firmware/smpltrek/SmplTrek.bin`,
   `build/firmware/lofi12xt/Lofi-12 XT.bin` or `build/firmware/cydrums/CyDrums.bin` (`ENAGA_<version>.bin` is
   the SmplTrek's under the release name). Copy an app's package to `/ENAGA/APPS/<NAME>/APP.ENA` (8.3 names); once Enaga runs, the
   menu's USB DRIVE page puts the card on a computer over USB for this, without taking it out. It runs at USB full
   speed, up to about 1 MB/s; a port on the computer's CPU-side USB controller (often the rear ones) can be several
   times faster than one on the chipset's.
2. Hold the fourth key of the upper function row (F4: HOME on a SmplTrek, PAD on a Lofi-12 XT or CyDrums) while
   switching on to reach BOOT MODE, and choose SYSTEM UPDATE.

Enaga starts the last app that ran (or the only one installed); **F1 + POWER** opens the Enaga menu, which lists
the apps and switches between them and holds the settings (volume, brightness, pad sensitivity, auto-off, speaker, kept in
`/ENAGA/SETTINGS.TXT`), and holding F1 while switching on opens it instead of an app.

To go back, install an official SmplTrek system update the same way. Enaga never modifies the bootloader or
the original sounds in flash, so that restores the unit completely. See docs/hardware.md, "Installing and
recovery".

## Testing without a unit

Enaga's tests and `tools/emulate.py` run the real firmware and apps on the **SmplTrek emulator**, a
cycle-level C674x and board emulator from the separate SmplTrek reverse-engineering project,
[smpltrek-re](https://github.com/seawaffle/smpltrek-re). Clone it and point `ENAGA_EMULATOR` at its `emulator/`
directory (the one containing `cpu.py`); it builds its core into its own `work/` folder on first use, which needs a
C++20 compiler (`g++` or `clang++`):

```sh
export ENAGA_EMULATOR=/path/to/smpltrek-re/emulator
./enaga test                                                          # every test file side by side: ~2.5 min on 16 cores
./enaga test usb_debug e1                                             # only some files (parts of their names)
python3 -B -m unittest discover -s tests -v                           # one after another, in one process
./enaga emulate examples/tone --key 32@300000000                      # press STEP 1; writes build/emulate/
./enaga emulate examples/synth --turn 0:3@350000000 --power-off 450000000 \
    --get /ENAGA/DATA/SYNTH/LAST.SYN                                  # knob A 3 detents, switch off, the saved file
```

The emulator compiles the code a run spends its time in to host code, with your C++ compiler. This is on by default and
changes no result or guest cycle count, only how long a run takes: `tools/capacity.py` takes 18 s instead of 79 s. The
first run of a new build is slower than later ones, while the cache fills. The cache is in the emulator checkout's
`work/emulator/blocks`; nothing empties it, so it grows as builds change, and it can be deleted at any time. To turn
compiling off, set `ENAGA_COMPILED=0`, or in Python pass `Emulation(..., compiled=False)`. Runs with `--cache` are always
interpreted from the cycle they count from.

To play an app live, with the display, every control and the sound in a browser, run it in the emulator's web
panel:

```sh
./enaga panel examples/synth                          # then open http://127.0.0.1:8766, press Enable audio
./enaga panel examples/tone -- --port 8770            # options after -- go to the panel (stock_ui.py --help)
./enaga panel examples/synth --file "/SAMPLES/Kick long name.wav=kick.wav"   # more files on the card
```

It builds the firmware and the apps, puts them on a fresh 64 MiB card image (`build/panel/card.img`; `--card-mib`
for another size) with any `--file` files, long names included, and starts the panel on Enaga's update file; Ctrl-C stops it. The emulator runs the synth at about 0.8x real time on a current PC, so
heavy patches break up.

Without `ENAGA_EMULATOR` the emulator tests are skipped; `tests/test_dsp.py` (the DSP library on the host) needs
only `g++`, and `test_sysimage.py` and `test_api_docs.py` need nothing. `tools/emulate.py` writes the last screen to
`build/emulate/frame.png`, the whole run's output to `build/emulate/audio.wav` (32-bit samples, as the codec gets
them), and a JSON report. Its other options (`--help`): `--card-mib` for a larger card, `--file` to put files on it
(long names too), `--turn` for the knobs, `--power-off` (the app's `stop()` runs, as when the unit is switched off) and
`--get` to save files from the card afterwards. In Python, `Emulation` in the same file does each step by step.

## Layout

| Path | What it is |
|---|---|
| `include/enaga/abi.h` | The C boundary between Enaga and an app: package header, host table, app table, events, key names |
| `include/enaga/app.hpp` | The C++ layer: `enaga::App`, `enaga::Canvas`, `ENAGA_APP(Type)`, `enaga::log`, `enaga::fatal`, `enaga::system` |
| `include/enaga/dsp.hpp`, `dsp.h`, `dsp/` | The DSP library: C++ classes over a C interface |
| `include/enaga/files.hpp`, `wav.hpp`, `settings.hpp`, `queue.hpp` | Files and streams, WAV headers and loading, an app's own settings, the queue between contexts |
| `include/enaga/sequencer.hpp`, `music.hpp` | Step timing, note-offs, probability; note names, scales, tempo |
| `include/enaga/testing.hpp` | Helpers for an app's tests on a PC (`tools/host_test.py`) |
| `include/enaga/midi.hpp`, `clock.hpp`, `ui.hpp`, `bytes.hpp` | MIDI out, the tempo clock and transport, the UI toolkit, packed data at any address |
| `template/` | The app to start from (a one-voice synth on a parameter page), shipped in the SDK |
| `runtime/dsp/` | The DSP library's block functions, built by cl6x or GCC into every app |
| `runtime/` | Linked into every app: entry point, static constructors, heap, `new`/`delete`, C++ ABI hooks, `app.ld`; `host/host.cpp`, the stand-in host table for tests on a PC |
| `loader/` | The package loader (freestanding C, used by the firmware and the tests) |
| `firmware/` | Enaga itself: `hal/` drivers, `kernel/` (interrupts, audio engine, app host, menu, settings, device detection, exceptions, watchdog, main loop), `start.s`, `link.ld`, `build.py` |
| `examples/` | `synth` (the virtual analogue synthesizer); `widgets` (the UI toolkit); `sampler` (WAV files on the pads, with tests on a PC); `recorder` (the input to WAV files); `tone` (STEP 1-8 play 750 Hz x step); `cxxcheck` (exercises the C++ runtime) |
| `tests/` | `run.py`: runs the test files side by side, each with its own build folder under build/test-runs/ (its logs too); `test_e0.py`: packages through the loader and runtime on the emulator's CPU; `test_e1.py`: the whole firmware on the emulated board; `test_check.py` and `unit/check`: the CHECK app for sessions on a unit; `test_synth.py`: the synth example; `test_files.py` and `apps/files`: the file service; `test_streams.py`, `apps/streams` and `apps/writer`: streams, WAV and `wav::Writer` with its ring full; `test_menu.py` and `apps/menu`: the Enaga menu, boot policy, app switching and settings; `test_dsp.py` and `dsp/`: the DSP library on the host (in both compilers' forms); `test_ui.py` and `ui/`: the UI toolkit on the host, `test_widgets.py`: on the firmware; `test_midi.py`, `test_clock.py`, `test_usb.py`, `test_usb_drive.py`, `test_usb_audio.py` (and `_high`, `_all` at high speed), `test_usb_outputs.py`, `test_input.py`: MIDI, the clock and SYNC, USB MIDI, USB DRIVE, USB audio, outputs to the computer, input selection; `test_memcpy.py`: `memcpy` on the emulated C674x; `test_worker.py`: the app's background job; `test_battery.py`: the battery; `test_sysimage.py`: the update files for each device; `test_card_files.py`: extra files, long names included, on the emulator tools' cards; `test_fsinfo.py`: FAT32's FSInfo sector against a card formatted by mkfs.fat; `test_sdk.py`: the SDK and the packaged toolchain, built from outside the repository; `test_bytes.py`: the byte helpers; `test_math.py` and `apps/math`: libm and the fast math on the emulated C674x; `test_sampler.py` and `apps/sampler`: loading WAV files into samples and playing them; `test_sampler_example.py`: the sampler example; `test_recorder_example.py`: the recorder example; `test_host_test.py`: tests on a PC (`tools/host_test.py`); `test_usb_debug.py`: the USB debug port; `test_lifecycle.py`: an app's start, failure and crash at their edges, paths and resource limits, the settings page left without OK; `test_api_docs.py`: every public name is in docs/api.md |
| `enaga` | The command for all of it (`tools/enaga_cli.py`): `./enaga` lists what it runs |
| `tools/` | `build_app.py`, `host_test.py` (an app's tests on a PC), `bench.py` (the DSP library's cycles, cl6x and GCC, on the emulator), `usb_debug.py` (a unit's log, state, screen and memory over its USB debug port, and its keys, knobs and pads; docs/usb-debug.md), `emulate.py`, `panel.py` (apps live in the emulator's web panel), `card.py` (FAT and exFAT card images through Enaga's own FatFs), `unit_card.py` and `unit_dry_run.py` (files for a session on a unit, and the session walked on the emulator), `sysimage.py` (the update-file format), `register_capture.py` (Enaga's peripheral register accesses phase by phase, to diff against the original firmware's), `paths.py`, toolchain build scripts; `make_sdk.py` and `package_toolchain.py` (release archives) |
| `docs/` | `getting-started.md` (an app from the SDK), `api.md` (the app interface reference), `design.md` (decisions, architecture, plan, log), `hardware.md` (the hardware notes) |

## Licence

Enaga is released under the [MIT licence](LICENSE). FatFs (`firmware/third_party/fatfs`) is © ChaN under its own
BSD-style licence. TinyUSB (`firmware/third_party/tinyusb`, a subset with a few marked changes) is © hathach and
contributors under the MIT licence. `tools/patches/` holds patches to GNU binutils and GCC, which fall under those projects' own licence (GPL).
Enaga contains no Sonicware code.
