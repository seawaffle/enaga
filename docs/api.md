# Enaga API reference

What an app can use, header by header. This is the reference; `docs/getting-started.md` goes from nothing to an
app on the card, and `examples/tone` (minimal) and `examples/synth` (a whole instrument) are working code. From 1.0
the interface only grows: [Compatibility](#compatibility) says what that promises.
In the repository, `tests/test_api_docs.py` fails when a public name in `include/enaga/` is missing here.

| Header | What it gives |
|---|---|
| `<enaga/app.hpp>` | `enaga::App`, `ENAGA_APP`, `enaga::Canvas`, LEDs, `enaga::system`, `log`, `ms`, `fatal` |
| `<enaga/files.hpp>` | `enaga::files`: whole files, background reads and writes, folders, `File`, `Stream` |
| `<enaga/wav.hpp>` | `enaga::wav`: WAV headers; `Writer`, a recording; `Loader`, a whole file into a `dsp::Sample` in the background; `StreamPlayer`, a file of any length (to a WAV's 4 GiB) played from the card |
| `<enaga/queue.hpp>` | `enaga::Queue`: events from one context to the other |
| `<enaga/settings.hpp>` | `enaga::Settings`: an app's own key/value settings |
| `<enaga/midi.hpp>`, `<enaga/clock.hpp>` | `enaga::midi`: sending MIDI; `enaga::clock`: tempo, transport, ticks |
| `<enaga/sequencer.hpp>`, `<enaga/music.hpp>` | `enaga::seq`: steps with swing, self-sending note-offs, probability and conditions; `enaga::music`: note names, scales, tempo conversions |
| `<enaga/ui.hpp>` | `enaga::ui`: list, grid, parameter page, dialog, text entry, pad map, file browser; text lines, the screen's frame, notices, bars and meters |
| `<enaga/bytes.hpp>` | `enaga::bytes`: numbers in packed data at any address |
| `<enaga/dsp.hpp>` | `enaga::dsp`: math, oscillators, filters, envelopes, LFOs, delays, chorus, reverb, samples and their player, rate conversion, voice allocation |
| `<enaga/abi.h>` | The C boundary under all of it: constants, events, the host and app tables, the package header |
| `<enaga/dsp.h>`, `<enaga/dsp/math.h>` | The DSP library's C interface, for C and `*.ti.c` files |

## Contents

1. [Building and installing an app](#building-and-installing-an-app)
2. [The app](#the-app)
3. [The two contexts](#the-two-contexts)
4. [Background work](#background-work)
5. [Audio](#audio)
6. [Input](#input)
7. [Display](#display)
8. [LEDs](#leds)
9. [System](#system)
10. [Files](#files)
11. [Streams](#streams)
12. [WAV headers](#wav-headers)
13. [App settings](#app-settings)
14. [MIDI](#midi)
15. [Clock and transport](#clock-and-transport)
16. [Step sequencing](#step-sequencing)
17. [Music helpers](#music-helpers)
18. [UI toolkit](#ui-toolkit)
19. [DSP library](#dsp-library)
20. [Testing on a PC](#testing-on-a-pc)
21. [The C interface](#the-c-interface)
22. [Language and runtime](#language-and-runtime)
23. [Compatibility](#compatibility)

## Building and installing an app

Outside this repository, the SDK has what building needs (`docs/getting-started.md` goes from an empty folder to
an app on the card). Here, or in the SDK:

```sh
enaga build examples/tone                 # -> build/apps/tone/APP.ENA (enaga runs tools/build_app.py)
enaga build DIR -o /media/card/ENAGA/APPS/NAME/APP.ENA --name "MY SYNTH" --app-version 3
enaga build ~/my-app                      # outside Enaga's folder -> ~/my-app/build/APP.ENA
```

Every `*.cpp` and `*.c` file in the directory and its subfolders (but `build/`, `tests/` and hidden ones) is
compiled and linked with Enaga's runtime and the DSP library into one package. The app's folder is on the include
path, so `#include "dsp/filter.hpp"` works from any of them. Each file is compiled again only when it, a header it
reads, its flags or the compiler changed (a `.key` file beside each object in the build folder records them), so a
second build with nothing changed compiles nothing and gives the same bytes. `--name` is the display name in the Enaga menu (default: the directory's name; 1-23 printable ASCII
characters, shown upper case); `--app-version` is a number stored in the package. On the card the package goes at
`/ENAGA/APPS/<NAME>/APP.ENA`, `<NAME>` a folder name of up to 31 letters, digits, `_` or `-` (kernel.h
`APPS_FOLDER`; the Apps page and the Connect page take capitals). With Enaga on the unit,
the menu's USB DRIVE page shows the card to a computer as a USB drive, so packages can be copied without taking the
card out (the running app is stopped first; eject the drive on the computer to finish, or press OK on the unit,
which waits until the computer has stopped writing). Choosing the app afterwards loads the new package. That folder name is the app's **package name**, which
also names its data folder (`/ENAGA/DATA/<NAME>`), so keep it when updating the app.

**The icon.** An optional `icon.txt` in the directory is the app's icon in the Enaga menu, shown beside its name:
16 lines of 16 greys, each a hex digit from `0` (black) to `F` (white), or `.` for 0. Lines starting with `#` are
comments. Grey 0 shows the menu's background, which is dim grey on the selected line. An app without one gets a
generic icon. `examples/tone/icon.txt`:

```
................
...FFF..........
..FF.FF.........
.FF...F.........
```
(the first rows of a sine wave).

Apps are compiled with `-Wall -Wextra -Werror`: warnings stop the build. Files named `*.ti.c` are built with TI's
cl6x when it is installed ("Writing inner loops for cl6x" below). Without it they build with GCC, and their loops run 2 to 10
times slower ("What fits in a block").

**Extra flags** for some files go in the app's entry in `enaga-app.json` (in its folder or the repository's top),
per compiler, for `"*"` (every file that compiler builds) or files by their path from the app's folder:

```json
"build": {"gcc": {"dsp/fft.cpp": ["-O3"]}, "cl6x": {"*": ["--opt_for_speed=5"], "dsp/reverb.ti.c": ["-mh"]}}
```

`cl6x` flags apply only when cl6x builds the file; without it the file goes to GCC with the `gcc` flags. A file
named there that isn't a source stops the build (a typo would otherwise go unnoticed).

## The app

```cpp
#include <enaga/app.hpp>

class Beep : public enaga::App {
public:
    bool init() override { enaga::log("BEEP READY"); return true; }
    void on_key(int key, bool down) override { if (key == ENAGA_KEY_F5) playing_ = down; }
    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < frames; i++) {
            float s = playing_ ? ((phase_++ & 32) ? 0.2f : -0.2f) : 0.0f;   // 750 Hz square
            out[2 * i] = out[2 * i + 1] = s;
        }
    }
    void draw(enaga::Canvas &canvas) override { canvas.clear(); canvas.text(0, 0, "BEEP"); }

private:
    volatile bool playing_ = false;     // written in the main context, read in audio
    uint32_t phase_ = 0;
};

ENAGA_APP(Beep)
```

**`ENAGA_APP(Type)`** defines the app. `Type` derives from `enaga::App` and is default-constructible. Exactly one
per app.

**`enaga::App`**: override what you need; the defaults do nothing (`audio` writes silence).

| Callback | Context | When |
|---|---|---|
| `bool init()` | main | once, after the app's static constructors and the app object's constructor. Return `false` to refuse to start: the menu shows `NAME FAILED TO START` (`APP INIT FAILED` for an app sent from the computer) |
| `void update(uint32_t ms)` | main | every pass of the main loop, at least 750 times a second (after every audio block); `ms` is `enaga::ms()` |
| `void draw(Canvas &canvas)` | main | every 50 ms (20 frames a second), or more often if the app [asks](#the-frame-rate-enagasystemframe_ratefps); later if the previous frame is still being sent |
| `void stop()` | main | before the app is unloaded (switching apps, switching off): save state here |
| `void on_key(int key, bool down)` | main | a key went down or up ([Input](#input)) |
| `void on_encoder(int encoder, int delta)` | main | an encoder turned: signed detents |
| `void on_pad_press(int pad, int velocity)` | main | a pad pressed as a note: velocity 1-127 |
| `void on_pad_release(int pad)` | main | that note released |
| `void on_pad_pressure(int pad, int pressure)` | main | a held pad's pressure changed: 0-127 |
| `void on_midi(const MidiMessage &message)` | main | a MIDI message arrived ([MIDI](#midi)) |
| `void on_transport(int what, uint32_t position)` | main | the clock started, stopped, continued or was located ([Clock](#clock-and-transport)) |
| `void on_midi_sysex(int port, const uint8_t *data, uint32_t bytes, bool start, bool end)` | main | a chunk of System Exclusive arrived |
| `void on_pad(int pad, unsigned pressure)` | main | every raw pad reading, 0-16383, about 3,930 a second in all |
| `void on_card(bool usable)` | main | the SD card was inserted and mounted (`true`), or removed or unusable (`false`) |
| `void audio(const float *in, float *out, uint32_t frames)` | audio | every block ([Audio](#audio)) |

**Life of an app.** Enaga loads the package, runs its static constructors, constructs the app object and calls
`init()`. Then the main loop delivers events and calls `update` and `draw`, while the audio interrupt calls
`audio`. To switch apps or switch off, Enaga fades the output to silence over about 11 ms (the app's `audio` still
running), removes the audio callback, calls `stop()` and discards the app's whole memory. **Destructors never
run**, the app object's included: save in `stop()`, not in a destructor.

**While the Enaga menu is open** (F1 + POWER, or `enaga::system::open_menu()`) the app is paused: its `audio` goes
on, but it gets no events, `update` or `draw`. As the menu opens it is sent a release for every key and pad it was
told is down, so it never holds a stuck note. F1 + POWER again, or CLR, resumes it.

**Limits.** Enaga's watchdog stops the app when a main-context callback (`init` included) has not returned after
1 s, or `audio` after 100 ms; `stop()` gets 3 s in all, even while saving to the card. Card work in an immediate
file call extends the 1 s while it lasts, up to 5 s from the start of the callback, so one big file or a slow card
is not taken for a hang but an app looping on the card is. Work longer than that goes in a background job
("Background work"), which `init()` can start before returning. A CPU exception while the
app or Enaga on its behalf is running (in a callback, a host function it called, or a jump through a bad
function pointer, a file callback's included) stops it too. A stopped app is dropped as
by `fatal`: Enaga shows the reason on its status page and keeps running; OK opens the menu. An app that fails to
start is not restarted automatically at the next power-on.

## The two contexts

| Context | Runs | May | Must not |
|---|---|---|---|
| main | every callback except `audio` | take time (within the watchdog), use files, draw, allocate | block on something that never comes |
| audio | `audio`, in the audio interrupt, every 1.33 ms | compute, read and write streams | allocate, use files (they return `ENAGA_FILE_WRONG_CONTEXT`), draw, set LEDs (ignored), wait |
| main, in the background job | the job `enaga::worker::start` began, between passes of the main loop (below) | as main | go long without `worker::yield()` |

The audio interrupt can arrive at any point in main-context code. Share state between the two with single words
written by one side only (`volatile`, or `std::atomic` with lock-free types), or an `enaga::Queue`. Allocate
everything `audio` needs in `init()`.

**`enaga::Queue<T, N>`** (`<enaga/queue.hpp>`) carries items from one context to the other: one side only pushes,
the other only pops, and neither waits or allocates. `N` is a power of two.

| Member | Does |
|---|---|
| `push(item)` | copies `item` in; `false` (nothing changed) when full |
| `pop(out)` | the oldest item into `out`; `false` when empty |
| `size()`, `empty()`, `capacity()` | the items waiting (the other side may change it at any moment), and `N` |

```cpp
struct Event { uint8_t note, velocity; };
enaga::Queue<Event, 64> events_;
void on_pad_press(int pad, int velocity) override { events_.push({uint8_t(36 + pad), uint8_t(velocity)}); }
void audio(const float *in, float *out, uint32_t frames) override {
    Event e;
    while (events_.pop(e)) start_note(e);
    ...
}
```

It is safe because the C674x has one core: each index is written by one side only, and a compiler fence keeps an
item's copy ahead of the index that publishes it. Not for two producers or two consumers.

## Background work

Work too long for one `update()` (loading a project, a bounce, analysing a sample) goes in a **background job**:
one at a time, on its own stack, in `enaga::worker` (`<enaga/app.hpp>`). `init()` can start one and return at
once, so the screen is live while a large app sets itself up.

```cpp
bool init() override {
    enaga::worker::start(this, [](void *app) { static_cast<MyApp *>(app)->load_project(); });
    return true;
}
void load_project() {
    for (int i = 0; i < kPatterns; i++) {
        read_pattern(i);
        if (!enaga::worker::yield()) return;          // false: the app is stopping
    }
}
void draw(uint8_t *canvas) override {
    if (enaga::worker::running()) draw_loading(canvas);
    else draw_main(canvas);
}
```

| Function | Does |
|---|---|
| `start(user, job)` | main context, not from the job: runs `job(user)` from the next pass; `false` while a job is still running |
| `yield()` | from the job: returns at once within its 1 ms slice, else lets Enaga's main loop run first; `true` to carry on, `false` once the app is stopping. Elsewhere `true` at once |
| `running()` | from `start` until the job returns; any context |

- **When it runs:** where Enaga's main loop would otherwise wait for the next interrupt, a slice of about 1 ms at
  a time. So it never runs during `update()`, `draw()` or an event, and they need no locks against it: what they
  share with the job is as the job left it at its last `yield()`. `audio()` interrupts it as it does the main
  loop, so share with audio as usual (above).
- **Yield often:** at least every few milliseconds in the job's loops, or input, the screen and card work wait.
  A job that doesn't yield for 1 s stops the app (`APP NOT RESPONDING`). Files work from the job as from
  `update()`.
- **While the Enaga menu is open** the job pauses, as `update()` and `draw()` do.
- **When the app stops** (another app chosen, switching off), `yield()` returns `false` and the job has 0.5 s to
  return, closing a file it was writing, say; then `stop()` runs. A job still running after that is dropped.
- **Its stack** is 256 KiB, like the main context's. Overflowing it stops the app (`APP WORKER STACK`).
- **On a PC** (`tools/host_test.py`), `start()` runs the job to its end before returning.

### Background copies

Large moves of memory (a sample into place, a bank of patterns, a buffer for a bounce) can go to the chip's DMA
engine instead of `memcpy`, in `enaga::copy` (`<enaga/app.hpp>`). The copy runs beside `update()`, the worker and the
audio, on a transfer controller that nothing else of Enaga's uses.

**Beside the audio:** a copy runs on its own transfer controller, given a lower priority on the chip's bus than the
audio's and the processor's, so the sound keeps running and the app's own memory work slows only a little (about 1.3
times while a copy runs, measured on a unit). Should the sound's output ever stop, Enaga restarts it within about
30 ms (`AUDIO RESTARTED` in the log).

```cpp
int copy = enaga::copy::start(slot_, loaded_, bytes);   // -1: refused, -2: ENAGA_COPIES copies already waiting
...
void update(uint32_t) override {
    if (copy_ >= 0 && enaga::copy::done(copy_)) { use(slot_); copy_ = -1; }
}
```

| Function | Does |
|---|---|
| `start(dst, src, bytes)` | main context (the worker's job included): a copy number, 0 or more; -1 for a range outside the app's own memory (its image and heap), overlapping ranges or a call from `audio()`; -2 while `ENAGA_COPIES` (8) copies wait |
| `done(copy)` | any context: `true` once that copy has finished |

- **Until `done()`,** don't write the source, and don't read or write the destination. Copies run one after another
  in the order started, so once a copy is done, every copy started before it is too.
- **Speed, on a unit** (session 28, DDR to DDR, 1 MiB): about 230 MB/s, against about 110 for `memcpy`. `start()`
  itself takes the cache work: writing the source back from the cache and dropping the destination from it, about
  740 cycles a KiB (2 ms for 1 MiB), less when the source isn't in the cache. It also copies the last part past whole
  16 KiB with the CPU, so a copy under 16 KiB is a plain `memcpy`.
- **While a copy runs, the CPU's own memory use is slower:** a load that misses the caches took about 5 times as long
  on a unit, and `memcpy` 3 times. Work that stays in the caches doesn't notice. So a copy beside heavy `audio()`
  work on large buffers (long delay lines, sample playback) costs that work some load; measure with
  `audio_load_max()`.
- **When the app stops** or fails, copies still waiting are dropped and Enaga waits for the one in flight.
- **On a PC** (`tools/host_test.py`), `start()` copies at once.

## Audio

`audio(in, out, frames)` gets `frames` (`ENAGA_BLOCK_FRAMES`, 64) frames of interleaved stereo float, L R L R, at
`ENAGA_SAMPLE_RATE` (48,000 Hz): `in` is the codec input, and `out` must be written completely. Full scale is
±1.0; Enaga clips beyond it. The user's VOLUME setting and the switch fade are applied after `audio`, so write
full level.

| Function | Gives |
|---|---|
| `uint32_t enaga::audio_load()` | the last block's cost, per mille of its real-time budget (1000 = all of it) |
| `uint32_t enaga::audio_load_peak()` | the highest since the app started |
| `uint32_t enaga::audio_load_average()` | smoothed over about 0.34 s (256 blocks), so a step in load shows as a level, not one block's figure; a block counts at most 4000 |
| `uint32_t enaga::audio_load_max(bool reset = false)` | the highest since the app started or since the last `audio_load_max(true)`, which starts a new window: a guard can read it each `update` and reset it |
| `uint32_t enaga::audio_overruns()` | blocks since the app started that ran past their budget or weren't refilled in time: each one is heard as a click |

Enaga itself takes about 3 % of the budget. What the library's functions and a whole app take is under "What fits
in a block" in the DSP library.

### The input: `enaga::system::input(source, level)`

`in` carries the input the app chooses, as Lofi-12 XT and CyDrums choose theirs: a source and a level. Each
pair sets the codec and the analogue front end the way the original SmplTrek firmware sets the matching REC SRC.
Returns 0, -1 for an unknown source or level, or -2 if the codec did not answer. Main context; it takes a few
milliseconds. `in` is silent for about 10 ms around the change, which hides the switching. When the app stops,
the input goes back to stereo line, NORMAL, which is also what an app starts with.

| Source | Input | `in` | LOW | NORMAL | HIGH |
|---|---|---|---|---|---|
| `ENAGA_INPUT_MIC` | the built-in microphone | both channels; silent unless headphones are plugged in | one level | | |
| `ENAGA_INPUT_HIZ` | INPUT L, high impedance (guitar) | both channels | no front-end gain | +10 dB stage | +10 dB stage, +10 dB in the codec |
| `ENAGA_INPUT_DYNAMIC_MIC` | INPUT R through the mic preamplifier | both channels | preamplifier off | preamplifier on | preamplifier, +21 dB in the codec |
| `ENAGA_INPUT_LINE_STEREO` | INPUT L and R | left and right | -20 dB PAD | no PAD | as NORMAL |
| `ENAGA_INPUT_LINE_MONO` | INPUT L | both channels | -20 dB PAD | no PAD | as NORMAL |
| `ENAGA_INPUT_USB` | the computer's audio over USB | left and right; silent while the computer sends none | one level | | |

The levels are `ENAGA_INPUT_LOW`, `ENAGA_INPUT_NORMAL` (the default argument) and `ENAGA_INPUT_HIGH`. The
built-in microphone is heard only with headphones in, a rule every original firmware keeps against feedback
from the speaker; Enaga applies it, so apps need not. The front-end gains are the original firmware's
settings. The values in dB come from its manual and code and have not been measured; the PAD's -20 dB is the
manual's figure.

**Extra gain: `enaga::system::input_gain(db)`.** 0 to 59.5 dB in steps of 0.5, on both channels, in the codec's
amplifiers ahead of its converters. It is added to what the source and level set (59.5 dB in all at most), so a
quiet source can fill the range before it becomes samples, which multiplying `in` can't do. Returns 0, -1 out of
range, or -2 if the codec did not answer. Main context.
- **It changes live:** the codec moves half a decibel at a time and `in` isn't silenced, so a knob can drive it. A
  call takes under a millisecond.
- **It stays when `input()` changes.** Set it again when the new source wants another: 40 dB for a microphone is far too
  much for a line input.
- **It's 0 when an app starts,** and has no effect on `ENAGA_INPUT_USB` (scale `in` for that).
- **The noise rises with it.** On a unit with nothing plugged in, the input's noise was about -92 dB at no gain, -76 at 24 dB
  and -42 at 59.5. The built-in microphone is usable at 40 dB, with clear hiss.
- Watch the level as it rises (`enaga::ui::meter`): past full scale the converters clip, and no later gain mends that.

**USB audio.** Plugged into a computer, the unit is also a class-compliant USB audio interface: 48 kHz, 16-bit,
stereo each way, no driver needed. `ENAGA_INPUT_USB` makes what the computer plays the app's `in`; the jacks' input
route is left as it was. What the app writes to `out` goes to the computer whenever it records from the unit,
before VOLUME, with no app code, whatever the input. The computer's clock and the unit's differ slightly; Enaga
resamples what the computer sends to match, so nothing is dropped or repeated. The round trip (computer to `in`,
`out` back to the computer) adds about 9 ms of buffering.

**USB outputs: `enaga::usb::send(out, stereo, frames)`, `enaga::usb::outputs()`.** At high speed (the USB SPEED
setting, HIGH by default) the computer records 18 channels from the unit, 9 stereo pairs named Main L/R and Out 1
L/R to Out 8 L/R. Main is `out`, as above. Out 1-8 carry whatever the app sends them from `audio`, for example one
track or voice each, so a DAW can record them separately, sample-aligned with Main.

| Function | Context | Does |
|---|---|---|
| `void enaga::usb::send(int out, const float *stereo, uint32_t frames)` | audio | adds `frames` frames of interleaved stereo (L R L R, like `out`) to Out `out` (1-8) for this block. Calls for the same Out add up; an Out nothing is sent to is silent. Before VOLUME, clipped at ±1.0. Does nothing while no computer takes it |
| `int enaga::usb::outputs()` | any | `ENAGA_USB_OUTPUTS` (8) while a computer records all 18 channels from the unit, else 0. For skipping work nobody hears |

```cpp
void audio(const float *, float *out, uint32_t frames) override {
    float track[2 * ENAGA_BLOCK_FRAMES];
    clear(out, frames);
    for (int t = 0; t < 8; t++) {
        render_track(t, track, frames);
        add(out, track, frames);                                  // the jacks and Main: the whole mix
        if (enaga::usb::outputs()) enaga::usb::send(t + 1, track, frames);   // Out 1-8: a track each
    }
}
```

At high speed the computer sees two recording devices from the unit, which may record at the same time: "Main",
stereo, and "Multitrack", all 18 channels. Windows' own audio engine (its "shared mode", which most everyday
programs and the default recording device use) takes at most eight channels, so those programs record Main;
programs that open the device themselves (WASAPI exclusive, WDM-KS, or an ASIO driver built on them, as DAWs do)
can record Multitrack, whose first pair is Main again. While nothing records Multitrack, `outputs()` is 0 and sends
go nowhere. At full speed (USB SPEED FULL, or a computer port that is not
high speed) the computer records Main alone, as a stereo device, and `outputs()` is 0. The computer's audio to the unit stays stereo either way (`ENAGA_INPUT_USB`).
On older firmware `send` does nothing and `outputs()` is 0.
In PC tests, `set_usb_outputs` and `usb_sent` stand in for the computer (Testing on a PC, the stand-in host).

## Input

### Keys: `on_key(int key, bool down)`

`key` is an `enaga_key`. POWER never reaches an app. The 2 × 4 function block is numbered F1-F8 in reading order
(F1-F4 the upper row) because its printed labels differ between the SmplTrek, Lofi-12 XT and CyDrums; F1 is the
app's function key, though F1 + POWER always opens the Enaga menu.

| Keys | Names |
|---|---|
| Function block | `ENAGA_KEY_F1` `ENAGA_KEY_F2` `ENAGA_KEY_F3` `ENAGA_KEY_F4` (upper row), `ENAGA_KEY_F5` `ENAGA_KEY_F6` `ENAGA_KEY_F7` `ENAGA_KEY_F8` (lower row) |
| STEP 1-16 | `ENAGA_KEY_STEP1` + n - 1 |
| Cursor | `ENAGA_KEY_UP` `ENAGA_KEY_DOWN` `ENAGA_KEY_LEFT` `ENAGA_KEY_RIGHT` |
| Confirm and cancel | `ENAGA_KEY_OK` `ENAGA_KEY_CLR` |
| Octave | `ENAGA_KEY_OCTAVE_LEFT` `ENAGA_KEY_OCTAVE_RIGHT` |
| Selection buttons | `ENAGA_KEY_SELECT_LEFT` `ENAGA_KEY_SELECT_RIGHT` |
| Knob pushes | `ENAGA_KEY_PUSH_A` (0) `ENAGA_KEY_PUSH_B` (1) `ENAGA_KEY_PUSH_C` (2) `ENAGA_KEY_PUSH_D` (3) `ENAGA_KEY_PUSH_VALUE` (4) |

`ENAGA_KEY_COUNT` (48) bounds key numbers, for arrays indexed by key. Keys are debounced by Enaga.

The knob pushes are numbered like `on_encoder`'s knobs: knob n pushed is key n, 0-3 for A-D and 4 for VALUE. (Up
to 0.5.0, A and B were the other way round, as the panel reports them.)

### Encoders: `on_encoder(int encoder, int delta)`

`encoder` 0-3 are A-D, 4 is VALUE; `delta` is signed detents since the last event, clockwise positive.

### Pads

Fifteen pads, numbered 0-14 as the panel controller reports them, in two staggered rows: eight below (the even
pads, 0, 2, ... 14, left to right) and seven above (the odd, 1, 3, ... 13). docs/hardware.md "LED map" has their places.

- `on_pad_press(pad, velocity)`: a note starts when a pad's reading crosses the threshold the user's PADS setting
  chooses (1,600 / 1,000 / 600 for LOW / MEDIUM / HIGH). It is sent one reading later (at most 3.8 ms), with
  velocity 1-127 from the higher of the two readings, 127 at 3,300 or more.
- `on_pad_release(pad)`: the reading fell below 3/4 of the threshold. Every press gets its release.
- `on_pad_pressure(pad, pressure)`: aftertouch, 0-127, between a press and its release. The hit is left to
  settle for 40 readings (about 150 ms) and the reading then is the pad's baseline; pressure starts once the pad
  is pressed more than 200 above it, so resting a finger on a pad after hitting it sends nothing. The value is the
  mean of the last 9 readings put through a cube curve from the threshold to 3,300 (127 u³, as Lofi-12 XT's
  shape: most of the range is in the firmer part of the press), sent only when it moves by more than 1.
- `on_pad(pad, pressure)`: every raw reading, 0-16383, whatever the threshold, for an app's own pressure handling.
  Untouched pads read 1-2; a light press about 1,500, a hard one about 3,400.

They are independent: an app can use notes, pressure, raw readings or any mix. A press or release comes just before the
raw reading that caused it.

### The card: `on_card(bool usable)`

`true` when a card was inserted and mounted; `false` when it was removed, or an inserted card cannot be used.
Files open before a removal are dead: close them.

## Display

128 × 128 pixels (`ENAGA_SCREEN_W`, `ENAGA_SCREEN_H`), 16 greys: 0 black to 15 white (other values are reserved:
draw only 0-15, and `clear_pixel` in `image`). `draw(canvas)` paints a
fresh frame each time; Enaga sends it to the display by DMA after `draw` returns.

**`enaga::Canvas`**

| Member | Does |
|---|---|
| `width`, `height` | 128, 128 (`static constexpr`) |
| `clear(grey = 0)` | fills the canvas |
| `pixel(x, y, grey)` | one pixel; outside the canvas is ignored |
| `rect(x, y, w, h, grey)` | a filled rectangle, clipped |
| `frame(x, y, w, h, grey)` | a rectangle's outline, one pixel wide |
| `line(x0, y0, x1, y1, grey)` | a straight line, both ends drawn |
| `circle(x, y, r, grey)`, `disc(x, y, r, grey)` | a circle's outline, or filled, centred on (x, y) and 2 r + 1 across |
| `image(x, y, w, h, greys)` | a picture: w × h greys row by row, one byte each, 0-15; `clear_pixel` (0xFF) leaves what is already there |
| `text(x, y, s, grey = 15, size = 1)` | text in a 5 × 7 font, 6 pixels a character, `y` the top row. `size` 2-8 (`ENAGA_TEXT_SCALE_MAX`) makes each of the font's pixels a block that size: at 2, characters are 10 × 14 and 12 apart |
| `data()` | the pixels, `uint8_t[128 * 128]`, row-major: draw anything else here |

The font has `A`-`Z` (lower case is shown as upper case), `0`-`9`, space and `! # + - . / : = ? % > < ( ) , _ ' *
[ ]`; any other character is shown as `?`.

Whatever falls outside the canvas is cut off.

### The frame rate: `enaga::system::frame_rate(fps)`

`draw` is called `ENAGA_FRAME_RATE` (20) times a second. An app can ask for more, up to `ENAGA_FRAME_RATE_MAX` (60),
where it shows: a scope, meters, something moving. Returns 0, or -1 out of range. Main context; back to 20 when the app stops.

```cpp
void show_page(int page) { page_ = page; enaga::system::frame_rate(page == kScope ? 60 : 20); }
```

- **What it costs:** each frame is a `draw` and Enaga's conversion of the canvas, in the main context, so it takes
  time from `update`, the background job and the card, never from `audio`. On a unit a frame took about 0.2 ms with an empty
  `draw` and 0.75 ms with a simple picture: 5 % of the processor at 60 a second, against 1.5 % at 20.
- **The card comes first:** frames beyond 20 a second are left out while a stream has less than half its ring left.
- It's the most `draw` is called, not a promise. A slow `draw` gets fewer. Move things by `ms()`, not by counting frames.
- The Enaga menu always draws at 20.

## LEDs

Levels run 0 (off) to `ENAGA_LED_MAX` (10). Main context only; ignored from `audio`. Enaga switches every LED
off when an app stops. Enaga keeps the level last sent to each LED and sends only changes to the panel, so an app
can set all its LEDs on every update without keeping a copy of its own.

| Function | LED |
|---|---|
| `enaga::pad_led(pad, r, g, b)` | pad 0-14, red, green and blue |
| `enaga::step_led(step, red, green)` | STEP 1-16 |
| `enaga::button_led(key, red, green)` | a key with an LED: F1-F8, CLR, OK (an `enaga_key`) |
| `enaga::vol_led(channel, level)` | 0 = VOL L, 1 = VOL R (one colour) |
| `enaga::mic_led(level)` | the microphone LED (one colour) |
| `enaga::value_led(r, g, b)` | the VALUE encoder's ring |

The octave buttons have no LED. At the C level these are one call, `led(n, red, green, blue)`, with `n` an
`enaga_led`: `ENAGA_LED_PAD` + pad, `ENAGA_LED_VOL_L`, `ENAGA_LED_VOL_R`, `ENAGA_LED_MIC`, `ENAGA_LED_VALUE`,
`ENAGA_LED_KEY` + key, below `ENAGA_LED_COUNT`.

## System

In `<enaga/app.hpp>`. Main context.

| Function | Does |
|---|---|
| `enaga::log(text)` | one line on Enaga's log, up to 39 characters (its status page shows the last lines, and `tools/usb_debug.py log` shows them on a computer as they happen: [docs/usb-debug.md](usb-debug.md)) |
| `enaga::ms()` | milliseconds since power-on |
| `enaga::event_ms()` | in an event callback (`on_pad_press`, `on_midi`...): when that event happened, in `ms()`. Pads and DIN MIDI carry the time they arrived, within 1.33 ms (a press: when the pad first crossed the press level), so while the main loop was busy (card work, a slow `draw`) an event can be older than `ms()`. Keys, knobs and USB MIDI carry the time Enaga read them |
| `enaga::fatal(reason)` | stops the app at once; Enaga shows `reason` and keeps running. Does not return |
| `enaga::system::open_menu()` | opens the Enaga menu once the current callback returns, as F1 + POWER does |
| `enaga::system::set_busy(bool)` | while `true`, the unit does not switch itself off for being idle (the AUTO OFF setting), e.g. while playing or recording unattended. Cleared when the app stops |
| `enaga::system::frame_rate(fps)` | how often `draw` is called, 20 to 60 ([Display](#the-frame-rate-enagasystemframe_ratefps)) |
| `enaga::system::speaker(bool on)` | `false` mutes the built-in speaker, e.g. while monitoring the built-in microphone (feedback). The user's SPEAKER setting still wins. Released when the app stops |
| `enaga::system::headphones()` | `true` while headphones are plugged in; the speaker is cut in hardware meanwhile. Poll it, e.g. in `update` |
| `enaga::system::input(source, level)` | chooses the audio input ([The input](#the-input-enagasysteminputsource-level)) |
| `enaga::system::input_gain(db)` | extra gain on it, 0 to 59.5 dB (the same section) |
| `enaga::system::battery()` | the battery: 0-4 (4 full) while the unit runs on batteries, -1 on USB or adapter power. It follows the voltage over several seconds, using the user's BATTERY setting (ALKALINE, NiMH, LITHIUM). At 0 Enaga shows a warning and, if the level stays there for 30 seconds, switches the unit off, stopping the app as POWER does, so its `stop()` and file closing run before the supply gives out |
| `enaga::system::device()` | which device Enaga runs on: `ENAGA_DEVICE_SMPLTREK`, `ENAGA_DEVICE_LOFI12XT`, `ENAGA_DEVICE_CYDRUMS` or `ENAGA_DEVICE_UNKNOWN`. The three have the same board and controls in the same places; use it for what differs, such as labels printed on the panel |

Volume, brightness, pad sensitivity, AUTO OFF, SPEAKER, POL IN, POL OUT and BATTERY are the user's settings, in the Enaga menu; apps
do not set them.

## Files

In `<enaga/files.hpp>`, namespace `enaga::files`. **Main context only.**

**Paths** are absolute, UTF-8, up to `ENAGA_FILE_PATH_MAX` (255) bytes: `/SAMPLES/Kick 01.wav`. Long names, FAT
and exFAT cards; names compare without regard to case. `.`, `..` and empty parts are refused.

**Where an app may write:** its own folder, `data_folder()` (`/ENAGA/DATA/<package name>`; for an app run from memory,
sent over USB, `/ENAGA/DATA/TRY/<its name>`), and the shared
`/SAMPLES` and `/RECORD`. It may read anywhere. Folders are created as needed, these three included, and
`make_folder` may make one of the three itself; anything else outside them is `ENAGA_FILE_DENIED`.

**Results** are a byte count, a count, a handle or `ENAGA_FILE_OK` (0), or a negative `enaga_file_error`:

| Error | Meaning |
|---|---|
| `ENAGA_FILE_NO_CARD` | no card, or it was removed (handles opened before are dead) |
| `ENAGA_FILE_NOT_FOUND` | no such file or folder |
| `ENAGA_FILE_EXISTS` | it exists already |
| `ENAGA_FILE_FULL` | the card is full: a write stored fewer bytes |
| `ENAGA_FILE_DENIED` | a write outside the app's areas, or a read-only file |
| `ENAGA_FILE_TOO_MANY` | `ENAGA_FILES_OPEN` (16) files open already, or the request queue is full |
| `ENAGA_FILE_CARD_ERROR` | the card or its file system failed |
| `ENAGA_FILE_CANCELLED` | the file was closed before the request ran |
| `ENAGA_FILE_BAD_PATH` | not absolute, `.` or `..` in it, an empty part, too long |
| `ENAGA_FILE_BAD_HANDLE` | not an open file |
| `ENAGA_FILE_TOO_BIG` | the file is larger than the buffer given |
| `ENAGA_FILE_BUSY` | open elsewhere for writing, or the file has requests pending |
| `ENAGA_FILE_WRONG_CONTEXT` | called from `audio` |

`error_name(result)` gives a short upper-case name for one (`"NOT FOUND"`), or `"OK"`.

### Immediate calls

These finish before they return, stalling the main loop (never audio) meanwhile: milliseconds for small files,
and at most about 5 s of card work in one callback before the watchdog stops the app ("Limits"). Streams are kept
topped up between a large `read_all` or `save`'s pieces (from Enaga 1.1), so they play on through it.
They are what `init()` and `stop()` should use.

| Function | Does |
|---|---|
| `read_all(path, buffer, max)` | reads a whole file into `buffer`: its size, or `ENAGA_FILE_TOO_BIG` if over `max` |
| `save(path, data, bytes)` | writes a whole file **safely**: a card pulled or power lost mid-save leaves the old file or the new one, never a mix (`read_all` finds either) |
| `info(path, Info &out)` | name, size and flags (`ENAGA_FILE_FOLDER`) of a file or folder |
| `remove(path)` | a file, or an empty folder |
| `rename(from, to)` | renames or moves a file or folder, making the folders above `to`. Both must be where the app may write. Nothing is replaced: `ENAGA_FILE_EXISTS` when `to` is there already. `ENAGA_FILE_BUSY` while it's open, `ENAGA_FILE_BAD_PATH` for a folder into itself |
| `make_folder(path)` | a folder and its parents; `ENAGA_FILE_OK` if it exists |
| `space(free_kib, total_kib)` | the card's free space and its size, in KiB (Enaga 1.1). Costs nothing (FatFs keeps the count of free clusters as files grow and go, a recording's included), so ask as often as a screen needs: 288,000 bytes a second, 24-bit stereo at 48 kHz, is `free_kib * 1024 / 288000` seconds. `ENAGA_FILE_BUSY` while Enaga is still counting: after a card is mounted, on exFAT or a FAT32 card without a trusted count, it counts as soon as no stream is open, usually before the app starts. `ENAGA_FILE_NO_CARD` |
| `data_folder()` | the app's own folder, `/ENAGA/DATA/<package name>` (no trailing `/`); for an app run from memory, `/ENAGA/DATA/TRY/<its name>` |

`Info` is `enaga_file_info_t`: `name` (UTF-8, no folder part), `size` (bytes; 4 GiB or more reads as
0xFFFFFFFF), `flags`.

### Background calls

These queue a request and return `ENAGA_FILE_OK` (or an error at once); Enaga works on the queue in the main loop
between the app's callbacks, so the screen and controls stay live, and calls `done(result)` in the main context
when it finishes. Requests run in the order made. **A buffer given to one belongs to Enaga until its callback.**

| Function | Does |
|---|---|
| `load(path, buffer, max, done, user)` | reads a whole file; `done` gets its size or an error |
| `list(path, entry, done, user)` | calls `entry(user, &info)` for each entry of a folder, then `done` with the count |

The callbacks are a plain function and a pointer (`enaga_file_done_t`: `void (void *user, int32_t result)`;
`enaga_file_entry_t`: `void (void *user, const enaga_file_info_t *)`), or member functions of an object:

```cpp
class Player : public enaga::App {
    void loaded(int32_t result) { if (result >= 0) bytes_ = result; }
    void entry(const enaga::files::Info &info) { /* one file */ }
    void listed(int32_t count) {}
    bool init() override {
        enaga::files::load<&Player::loaded>("/SAMPLES/Kick.raw", buffer_, sizeof buffer_, this);
        enaga::files::list<&Player::entry, &Player::listed>("/SAMPLES", this);
        return true;
    }
    ...
};
```

A request still pending when `stop()` returns is cancelled without its callback.

### `enaga::files::File`

An open file, closed when the object goes. Not copyable. At most `ENAGA_FILES_OPEN` (16) open at a time.

| Member | Does |
|---|---|
| `File(path, mode)`, `open(path, mode)` | opens: `ENAGA_FILE_READ`, or `ENAGA_FILE_WRITE` (created, or emptied if it exists) |
| `close()` | closes; requests still pending end with `ENAGA_FILE_CANCELLED` |
| `is_open()` | whether it is open |
| `size()` | its size in bytes |
| `seek(position)` | moves to a byte position; `ENAGA_FILE_BUSY` while requests are pending |
| `read(buffer, bytes, done, user)`, `read<&T::done>(buffer, bytes, object)` | background read from the position: `done` gets the bytes read (fewer at the end) |
| `write(data, bytes, done, user)`, `write<&T::done>(data, bytes, object)` | background write at the position |

## Streams

A **stream** plays a file into `audio`, or records one from it, through a ring buffer the app gives. Enaga keeps a
playback ring topped up, and a recording ring drained to the card, in the main loop; in `audio` the app reads or
writes the ring, which never waits. Measured on a unit (benchmark B4, unit session 26): 16 playback streams of
16-bit stereo at once, the most an app has, with no underruns and 64 KiB rings; one stream is ready about 8 ms after
`open` with a 64 KiB ring, 16 opened together in 130 ms (450 ms with 256 KiB). With recordings (256 KiB rings): 8
playing with 8 16-bit or 4 24-bit stereo recordings lost nothing. **A heavy `audio` leaves the card less time,** since
the main loop starts each transfer (unit session 27, WAV files, 256 KiB rings): with `audio` at 50 % of the block, 16 playing
were clean; at 65 %, 8 playing with 2 16-bit recordings; at 80 %, 8 playing alone. Beyond that, streams underrun and
recordings lose frames. `update` can wait 10 to 20 ms behind a read then, and up to a quarter of a second while recording.

**`enaga::files::Stream`**: closed when the object goes; not copyable. Up to `ENAGA_STREAMS` (16) per app, besides
the 16 files. `open`, `create`, `status` and `close` are for the main context; `read` and `write` for either, one
context per stream.

| Member | Does |
|---|---|
| `open(path, offset, ring, ring_bytes)` | playback from byte `offset` (e.g. a WAV's `data_offset`) |
| `create(path, reserve, ring, ring_bytes)` | recording into a new file that starts with `reserve` zero bytes (room for a header) |
| `ready()` | playback: the ring has been filled, start reading |
| `seek(offset)` | playback (Enaga 1.1): plays on from byte `offset` of the file, past the end meaning at the end. Returns at once: what the ring held is dropped, `read` gives nothing (and counts no underrun) and `ready()` is false until the ring has filled from there; `position` counts on. `ENAGA_FILE_BAD_HANDLE` for a recording or a closed stream. Main context, or `audio` (as `read`: one context per stream), so a player can move where it finds it should |
| `read(out, bytes)` | in `audio`: the bytes copied; fewer is an underrun, or the end of the file |
| `write(data, bytes)` | in `audio`: the bytes taken; fewer is an underrun (the ring was full) |
| `status()` | a `Status` (`enaga_stream_status_t`): `state`, `position` (bytes read or written so far), `buffered` (bytes in the ring), `underruns` |
| `close(header = nullptr, header_bytes = 0)` | a recording is written out to the end, then `header` over the file's first bytes; this waits for the card. If the card filled, the header is still written and the result is `ENAGA_FILE_FULL`: the file holds `position - buffered` bytes after the reserve, as `status()` said before closing |
| `is_open()` | whether it is open |

`state` is `ENAGA_STREAM_FILLING` (playback, not yet full), `ENAGA_STREAM_RUNNING`, `ENAGA_STREAM_ENDED`
(playback, whole file read out), or a negative error (the card went, failed or is full).

The ring is a power of two of at least `ENAGA_STREAM_RING_MIN` (4,096) bytes, from the app's heap, and belongs to
Enaga until `close`. Size it for the card's slowest moments: 64 KiB holds about a third of a second of 16-bit
stereo, enough while the card is only read. **While anything writes to the card** (a recording, a save), a single
write can take the card 0.4 s, and every stream waits for it: give playback rings half a second or more, 256 KiB
for 24-bit stereo. In unit sessions 39 to 41, two 24-bit stereo players with 64 KiB rings (0.23 s) beside a
recording and a save every 10 s underran; with 256 KiB they didn't.

```cpp
ring_ = new uint8_t[1 << 16];
stream_.open("/SAMPLES/Loop.wav", wav.data_offset, ring_, 1 << 16);    // in init(); wait for ready()
// in audio():
uint32_t got = stream_.read(pcm_, frames * 4);                          // 16-bit stereo: 4 bytes a frame
```

**Moving in a file costs no file-system reads.** Once a stream's ring has first filled, the file's clusters are
mapped (FatFs's fast seek; a seek before that maps them first, about 1.5 ms for a 6 MB file on the unit's card), so
`seek` goes straight to the place, and reading on reads only the file. The open itself goes as before, so it isn't
held up by the map; an `open` far into a long file walks its cluster chain to get there. A file in more than 31
pieces on the card is read the old way. A `File` read in jumps gets
the same map at its first `seek`. So a sampler can start a long sample from its slices, a START point or a loop
by seeking the one stream, rather than closing it and opening another.

To play a WAV file at any rate or pitch without handling its bytes, use `wav::StreamPlayer` ("WAV headers").

## WAV headers

In `<enaga/wav.hpp>`, namespace `enaga::wav`. Fields are read byte by byte, as WAV is packed (the C674x silently
rounds misaligned word accesses down).

| Name | Is |
|---|---|
| `Format` | `encoding` (`pcm`: 8-bit unsigned, 16/24/32-bit signed; `floating`: 32-bit), `channels`, `rate`, `bits`, `data_offset` (where the samples start), `data_bytes`, `frame_bytes()` |
| `Encoding` | `pcm` = 1, `floating` = 3 |
| `parse(start, bytes, Format &out)` | `true` for a RIFF WAVE whose `fmt ` chunk and the start of its `data` chunk lie in the bytes given, in a format above (WAVE_FORMAT_EXTENSIBLE included). Other chunks are skipped |
| `header(out, format, data_bytes)` | writes the 44-byte header of a file holding `data_bytes` of samples |

Recording a WAV by hand: `create(path, 44, ...)`, write samples, then `wav::header(head, format,
status().position)` and `close(head, 44)` (if `status().state` is negative, `position - buffered`: what reached
the card). **`wav::Writer`** does all of that, and the converting:

| Member | Does |
|---|---|
| `create(path, format, ring, ring_bytes)` | a new file (an existing one is replaced) recording in `format` (`data_offset` and `data_bytes` ignored): `ENAGA_FILE_OK`, an `ENAGA_FILE_*` error, or `not_wav` for a format `parse` would not read back, or frames wider than `max_frame_bytes` (128: 32 channels of 32 bits). Main context |
| `write(in, frames)` | `frames` frames of `format().channels` interleaved floats, ±1 full scale (`audio`'s `in` or `out` as they are, for stereo), converted to the file's format by `enaga_float_to_pcm`: the frames taken |
| `write_bytes(data, bytes)` | whole frames already in the file's format: the frames taken |
| `close()` | writes out what is left, then the header with the final size; waits for the card. `ENAGA_FILE_OK` also when nothing is open. If the card filled, the file keeps what reached it, with a header saying so, and the result is `ENAGA_FILE_FULL`. Main context |
| `frames()`, `frames_lost()` | frames written so far, and frames dropped because the ring was full |
| `is_open()`, `format()`, `status()` | as a stream's; `status().state` turns negative if the card fills or fails |

`write` and `write_bytes` belong to one context at a time: `audio` for a recording, or the main context for a
file rendered faster than real time (a resampled sample, a bounced pattern). The ring is a power of two of at least
`ENAGA_STREAM_RING_MIN`, from the heap; size it for the card's slowest moments, a few tenths of a second (256 KiB
is 0.9 s of 24-bit stereo, and the card has paused for 0.37 s on a unit). When it is full, the frames that do not
fit are dropped whole and counted; a frame the ring took only part of is finished next time, so the file is always
whole frames. Close it in `stop()` as well: a file the app never closes keeps an empty header. Each Writer is
one of the app's 16 streams. On a unit (benchmark B4, unit session 26), with 256 KiB rings: four 24-bit stereo
recordings, or eight 16-bit ones, with eight files playing lost nothing; with `audio` at 65 % of the block, two
16-bit ones with eight files playing still lost nothing; at 80 % they did, and so did four 24-bit ones at 50 %. One file alone writes at about 2,580 KiB/s. Open
streams cost the audio path nothing; frames the card can't take in time are counted in `frames_lost()`.

```cpp
enaga::wav::Format format;                               // stereo at 48 kHz
format.bits = 24;
take_.create("/RECORD/TAKE1.WAV", format, ring_, 1 << 18);   // in the main context
take_.write(in, frames);                                 // in audio(): the input, as it comes
take_.close();                                           // in the main context, and in stop()
```

`examples/recorder` records the input with it.

**`wav::Loader`** reads a whole WAV file into a `dsp::Sample` ("Samples and their player") in the background, a
16 KiB chunk at a time between the app's callbacks, so the screen and controls stay live. It takes any format
`parse` knows, gives float, mono or stereo (a file with more channels gives its first two), and converts to
`ENAGA_SAMPLE_RATE` on the way with the library's resampler, unless asked to keep the file's rate. Main context.

| Member | Does |
|---|---|
| `load<&T::done>(path, sample, object, options = {})`, `load(path, sample, done, user, options = {})` | starts loading; `options` (a `Loader::Options`) combines `Loader::keep_rate` (the file's rate, not converted to the output's) and `Loader::as_int16` (an int16 sample, half the memory) with `\|`; `sample`'s old frames are released at once. Returns `ENAGA_FILE_OK`, or an error at once with no callback (`ENAGA_FILE_BUSY` while a load is under way, `ENAGA_FILE_NOT_FOUND`, ...). `done(int32_t result)` runs later: the frames loaded, or a negative error, the sample then empty |
| `load_region<&T::done>(path, first, frames, sample, object, options = {})`, `load_region(path, first, frames, sample, done, user, options = {})` | Enaga 1.1: as `load`, but only `frames` frames from frame `first` on, counted at the file's own rate (fewer if the file ends first), for part of a file too long for memory; `bad_region` for a `first` at or past the file's end, or 0 frames. A converted region starts as a file does: the resampler has nothing before it |
| `format()`, `file_frames()` | Enaga 1.1: the last file's `Format` and its length in frames at its own rate, from its header (valid from its callback on; `file_frames()` is 0 until the header is read), for choosing the next region |
| `cancel()` | stops a load, with no callback; `busy()` until the file service hands back the buffer (a main-loop pass or so) |
| `busy()`, `progress()` | whether a load is under way; how far, 0 to 1 |
| `not_wav` (-64), `no_memory` (-65), `bad_loop` (-66), `bad_region` (-67) (enum `wav::Error`; `files::error_name` names them) | its errors besides `ENAGA_FILE_*` (which stay above -64): not a WAV it can read (a sample rate outside `min_sample_rate` - `max_sample_rate` included), or no room on the heap for the sample (the app goes on); `bad_loop` is `StreamPlayer::loop`'s and `bad_region` `load_region`'s, from Enaga 1.1 |
| `chunk_bytes` | 16,384, read and converted per step |
| `min_sample_rate`, `max_sample_rate` | 8,000 and 192,000 Hz: the sample rates it takes (a lower one would make each step's conversion too long) |

```cpp
enaga::wav::Loader loader_;
enaga::dsp::Sample kick_;
bool init() override { loader_.load<&Drums::loaded>("/SAMPLES/Kick.wav", kick_, this); return true; }
void loaded(int32_t result) { if (result > 0) ready_ = true; }   // kick_ holds `result` frames
```

The sample data may start up to 1 MiB into the file (past long chunks of other kinds). A header that still says
0 bytes of data (a recording cut short) is read to the end of the file. The Loader must outlive its load, as a
member of the app does: requests pending when `stop()` returns are dropped without their callbacks. Memory: float
takes 192 KiB a second of 48 kHz stereo, so the heap holds about ten minutes; for a longer file, `load_region` takes
part of it (an editor can show the whole file's length from `file_frames()` and load the part being worked on).

**`wav::StreamPlayer`** plays a WAV file of any length (up to a WAV's 4 GiB: past 2 GiB, where `size()` stops, it
goes by the header's size) from the card in `audio`, at any rate and pitch, through a
stream: a backing track, a song, a long field recording. It takes any format `parse` knows (a file with more than
two channels plays its first two), reads the header itself, and converts the rate with `SamplePlayer`'s
interpolation on the frames as they come, so a file at 44.1 kHz plays at 48 kHz, and any file plays at a pitch.

| Member | Does |
|---|---|
| `open(path, ring, ring_bytes)` | starts opening: `ENAGA_FILE_OK` (then the header is read in the background and the stream opened), or an error at once. Main context |
| `ready()` | main context: `true` once the ring has filled, so the next `render` plays. Playback starts at the first `render` after that whether or not anything asked; until then `render` is silent and reads nothing, so the start never stutters. The same after `seek` |
| `state()` | main context: `closed`, `opening`, `filling`, `playing`, `ended` (played to its end), or a negative error: the open's (`not_wav` for a file it can't read, a sample rate outside `Loader`'s included), or the stream's (the card went or failed) |
| `render(left, right, n, rate)` | in `audio`: up to `n` frames, advancing `rate` source frames per output frame, into `left` and `right` as `SamplePlayer::render` (a mono file into `left` only). Silent where there's nothing to play. Returns the frames played |
| `render_add(left, right, n, rate, gain_l, gain_r)` | the same, added in (a mono file into both), with gains gliding from the last call's |
| `rate_for(semitones, out_rate = 48000)` | the `rate` that plays the file `semitones` up at the output rate (0: as recorded) |
| `seek(frame)` | main context: plays from that frame of the file once the ring has filled again, silent until then. Returns at once (from Enaga 1.1 it moves the open stream, `Stream::seek`; it used to close the stream and open it again, waiting on the card) |
| `loop(start, end, ring, ring_bytes)` | main context (Enaga 1.1): a loop region. Playing that reaches frame `end` (past the file's end: its end) goes on from frame `start` without a gap, so the frames before `start` play once, then `[start, end)` over and over; playing already past `end` goes to `start` at once. `ring` is a second stream's, as `open`'s (Enaga's until `close`): it waits at `start`. Called again it moves the loop, from the next `render` (`ring` may then be `nullptr`). `ENAGA_FILE_OK`, `ENAGA_FILE_BAD_HANDLE` before the header is read, `bad_loop` for fewer than `loop_min` (512) frames, or the stream's error |
| `unloop()` | main context: no loop from the next `render`; playing goes on to the file's end. The second stream stays open until `close` |
| `looping()`, `loop_start()`, `loop_end()` | the loop as `render` has taken it up |
| `close()` | main context: stops and closes; the rings are the app's again |
| `finished()` | any context: the file has played to its end (never while it loops) |
| `format()`, `frames()`, `position()`, `underruns()` | the file's format and length in frames (once the header is read); the frame playing now (back at `start` each time round a loop); blocks a dry ring cut short |
| `max_speed` | 4: the highest `rate` (source frames per output frame: two octaves up for a 48 kHz file); above it, 4 |

```cpp
enaga::wav::StreamPlayer song_;
song_.open("/SAMPLES/Song.wav", ring_, 1 << 18);              // main context; ring_ from the heap
// in audio(): silent until the ring has filled, then playing
song_.render_add(left, right, frames, song_.rate_for(0.0f), 0.8f, 0.8f);
```

- **How a loop goes round:** two streams, one playing, one waiting at the loop's start. At the loop's end `render`
  carries on from the waiting one, interpolating across the join as anywhere else, and sends the other back to
  the start (`Stream::seek` from `audio`), so it has a whole time round to fill again. A loop shorter than that
  (a seek fills a 64 KiB ring in about 7 ms on a unit, about 20 among eight playing streams; more under heavy card
  load) comes round to a ring not yet full: a gap, counted in `underruns()`, as a dry ring. On a unit with nothing
  else on the card, loops down to `loop_min` (512 frames, 10.7 ms) played clean, 16 KiB rings at 24-bit stereo (unit
  session 37); with other streams or recordings busy, keep short loops in memory, in a `dsp::Sample` with
  `SamplePlayer`. A loop moved behind the play position (or seeked past) goes to
  the new start at once, from a stream just sent there: a short gap while it fills.
- **If the ring runs dry** (the card too slow), the player waits where it is: the rest of the block is silent,
  `underruns()` counts it, and the file goes on from the same frame when the data comes, so nothing is skipped.
- **Interpolation:** 4-point cubic, the same as `SamplePlayer`'s, frame for frame. Below the file's own rate
  that's clean; well above it (more than an octave up), high frequencies alias, as they do in `SamplePlayer`.
- **Cost:** about 4,000 cycles a block for a 16-bit stereo file at 44.1 kHz played at 48 kHz, 0.8 % of the block,
  reading included (unit session 26: eight of them took 7.7 %). The `Resampler` would take about 26,000.
- **The ring:** a power of two of at least `ENAGA_STREAM_RING_MIN`, as a stream's; 256 KiB holds 1.4 s of 16-bit
  stereo at 48 kHz. Each player is one of the app's 16 streams (two once it loops), and holds one of its 16 files
  while it reads the header.
- Main context for `open`, `ready`, `state`, `seek`, `loop`, `unloop` and `close`; `render` and `render_add` in one context at a time.
  The player must outlive its open, as a member of the app does.

## App settings

`enaga::Settings` in `<enaga/settings.hpp>`: a small key/value store kept as text, `KEY=VALUE` lines, in the
app's data folder (`SETTINGS.TXT`, or the name given to the constructor), readable and editable on a computer.
Main context only.

```cpp
enaga::Settings settings;                              // a member of the app
bool init() override { settings.load(); tempo = settings.get("TEMPO", 120); return true; }
void stop() override { settings.set("TEMPO", tempo); settings.save(); }
```

| Member | Does |
|---|---|
| `Settings(file = "SETTINGS.TXT")` | the file name in the data folder |
| `load()` | reads the file; a missing one is empty settings. `ENAGA_FILE_OK` or an error |
| `save()` | writes the file (safely, as `files::save`) if anything changed since `load()` or the last `save()`. After a `load()` that failed (a file too big, a card error) it writes nothing and returns that error, so a file it could not read is not replaced |
| `get(key, fallback)` | a whole-number value, or `fallback` if missing, not a number or outside `int32_t` |
| `get(key, 0.5f)` (a `float` or `double` fallback) | a decimal value (a whole number reads too), or `fallback` if missing or not a number |
| `text(key, fallback = "")` | the text value |
| `set(key, value)` | a whole number, a decimal (`float` or `double`: kept to six places, under 2,000,000,000 either way) or text; `false` if the key or value is invalid or 64 keys are in use |
| `changed()` | whether there is something to save |

Limits: `max_keys` (64) keys; keys up to `key_bytes` - 1 (23) bytes without `=` or a line break; text values up
to `value_bytes` - 1 (63); the file up to 5,696 bytes. Lines other than `KEY=VALUE` are dropped on a save. Enaga's
own settings are separate and not here.

## MIDI

The MIDI IN and OUT jacks (DIN) and USB MIDI: plugged into a computer, the unit is a class-compliant USB MIDI
device ("Enaga SmplTrek", or the device's name), with no driver needed. The user's MIDI IN setting (DIN, USB or
both) says which ports reach the app, and MIDI OUT where its messages go; both default to BOTH. In
`<enaga/app.hpp>` (receiving) and `<enaga/midi.hpp>` (sending).

### Receiving: `on_midi(const MidiMessage &)` and `on_midi_sysex`

Every message but System Exclusive comes to `on_midi`, whole, in the main context, also while the Enaga menu is
open, so notes from outside keep playing. Enaga's parser follows the MIDI 1.0 specification:
- **Running status:** expanded, so every message has its status byte.
- **Real-time bytes:** messages of their own, even in the middle of another message or a SysEx.
- **Note on with velocity 0:** arrives as a note off (status `0x8n`, velocity 0).
- **Undefined bytes** (F4, F5, F9, FD) and data bytes without a status are dropped.
- **Active sensing** (FE) is handled by Enaga and not delivered. Once it has been seen, a gap of over 300 ms gives
  `on_midi` All Notes Off (CC 123) on all 16 channels, as the specification asks of a receiver.

`MidiMessage` has `status`, `data1`, `data2` (unused ones 0) and `port` (`ENAGA_MIDI_DIN` or `ENAGA_MIDI_USB`),
and readers for the common cases:

| Member | Gives |
|---|---|
| `type()` | `MidiMessage::note_off`, `note_on`, `poly_pressure`, `control_change`, `program_change`, `channel_pressure`, `pitch_bend`, or `system` for F0-FF (then see `status`) |
| `channel()` | 0-15 |
| `note()`, `velocity()` | for notes; `pressure()` for poly and channel pressure |
| `controller()`, `value()` | for control changes; `program()` for program changes |
| `bend()` | for pitch bend, -8192 to 8191 |

`on_midi_sysex(port, data, bytes, start, end)` gets System Exclusive in chunks of up to `ENAGA_SYSEX_CHUNK` (256)
bytes as they arrive. The first chunk (`start`) begins with F0. The last (`end`) ends with F7, unless the message
was cut short by another status byte. The data is valid only during the call.

### Sending: `enaga::midi::`

Each call queues one whole message for the ports MIDI OUT names and returns `true`. If a queue (2 KiB each) is
full it queues nothing and returns `false`: a message is never cut. With no computer connected, USB is skipped,
and so is a computer that has stopped taking what the unit sends (no program has the port open, say): after
100 ms without progress USB gets only what fits, so it never holds up the MIDI OUT jack.
USB MIDI out leaves within about a millisecond (a main-loop pass and a USB frame). Real-time messages (clock, start, continue, stop) go ahead
of whatever is queued, behind at most the byte already being sent (0.32 ms). Main or audio context. Channels are
0-15 and data bytes are masked to 7 bits.

| Function | Sends |
|---|---|
| `note_on(ch, note, velocity)`, `note_off(ch, note, velocity = 0)` | notes |
| `poly_pressure(ch, note, pressure)`, `channel_pressure(ch, pressure)` | aftertouch |
| `control_change(ch, controller, value)`, `program_change(ch, program)` | controls and programs |
| `pitch_bend(ch, bend)` | -8192 to 8191 |
| `song_position(sixteenths)`, `song_select(song)` | system common |
| `clock()`, `start()`, `continue_()`, `stop()`, `realtime(byte)` | real-time |
| `sysex(data, bytes)` | a whole SysEx, F0 to F7 |
| `send(data, bytes, ports = 0)` | raw bytes: one or more whole messages, each with its status byte; `ports` 0 means the user's routing, or `ENAGA_MIDI_DIN` / `ENAGA_MIDI_USB` bits |

**Channels.** An app receives and sends on all 16 channels: Enaga filters nothing, `message.channel()` says
where a message came from, and every sending helper takes its channel. So one app can take several tracks from an
outside sequencer (channel 1 to the drums, 2 to the bass) or play several synths. `enaga::midi::channel()` is the
user's MIDI CH setting (0-15), only a default: the channel a single-voice app uses when it has no reason to choose.
An app with several tracks keeps their channels in its own settings (`<enaga/settings.hpp>`), as the original
firmware keeps a channel per track. MIDI THRU (a setting, OFF by default) copies what arrives at the MIDI IN jack to the MIDI OUT jack,
merged with the app's own messages without breaking either. SysEx is not copied, and USB is not involved.

## Clock and transport

One tempo clock for the whole unit, counted in ticks of `ENAGA_CLOCK_PPQN` (96) to the quarter note. In
`<enaga/clock.hpp>`, as `enaga::clock::`.

**Who drives it** is the user's CLOCK SRC setting:
- **INT:** the app.
- **MIDI:** MIDI clock and transport at MIDI IN.
- **SYNC:** pulses at SYNC IN, 2 to the quarter note.

**Controlling it (INT).** The app calls `start()` (from tick 0), `stop()`, `continue_()`, `locate(ticks)` and
`set_tempo(bpm)` (20-300; 120 to begin with). With an outside source these do nothing and return `false`. The
clock stops when the app stops.

**Following an outside clock.** The tempo is measured from the clock or pulses:
- **MIDI clock:** the mean of the last 24 intervals, kept while stopped, so a START runs at the right tempo from
  its first tick.
- **SYNC pulses:** the mean of the last 2 intervals.

The clock runs at that tempo but never passes the tick of the next clock or pulse. If one comes early and finds it
more than one clock or pulse behind, it catches up at once, every tick still given out (the original firmware's
way).
- **MIDI:** START, STOP, CONTINUE and Song Position Pointer move it.
- **SYNC:** the first pulse starts it. A gap of more than 2.5 intervals stops it (at least 100 ms; 2 s before
  the second pulse).

**Following it in the audio callback.** `ticks(out, max)` (audio context) lists the ticks that fall in the block
being computed. Each `Tick` has `.tick` (its number) and `.frame` (where in the block it falls), so a step can
start on the right sample. At ordinary tempos a block holds at most one or two. A catch-up gives several at frame
0, at most 32 a block, so ask for enough. Every call in a block returns that block's ticks, so several parts of an
app can each ask. A tick numbered 0 means the clock is starting from the top (a START, or a CONTINUE from position 0).
`state()` (main or audio context) returns a `State`:
- `.running`;
- `.source` (`ENAGA_CLOCK_INTERNAL`, `ENAGA_CLOCK_MIDI` or `ENAGA_CLOCK_SYNC`);
- `.tempo` in BPM;
- `.position` in whole ticks, and `.fraction`.

`running()`, `tempo()`, `position()` and `source()` read single fields.
`ppqn` (96) and `sixteenth_ticks` (24) are the units.

**Transport events.** `on_transport(what, position)` (main context) reports every change, whoever made it:
`ENAGA_TRANSPORT_START`, `ENAGA_TRANSPORT_STOP`, `ENAGA_TRANSPORT_CONTINUE` or `ENAGA_TRANSPORT_LOCATE`, at a
position in ticks.

**Out.** These follow the clock whatever its source, so the unit can also turn SYNC into MIDI clock:
- **CLOCK OUT on:** MIDI clock every 4 ticks (24 to the quarter note), START, STOP, and Song Position Pointer
  before CONTINUE or on a locate while stopped.
- **SYNC OUT on** (the default): a 15 ms pulse every 48 ticks, at least 60 ms apart.

**Polarity.** The user's POL IN and POL OUT settings (RISE or FALL, both RISE by default) choose the SYNC IN edge
that counts and which way SYNC OUT pulses, with the original firmware's meaning for each label. Apps never see them.

Both are sent from the audio interrupt: exact on average, and late by less than one block (1.33 ms). With CLOCK
SRC MIDI, CLOCK OUT and MIDI THRU both on would send the clock twice.

## Step sequencing

In `<enaga/sequencer.hpp>`, namespace `enaga::seq`, for the audio context. They do the timing; the pattern itself
is the app's.

**`StepClock`** turns the clock's ticks (`clock::ticks`) into steps.

| Member | Does |
|---|---|
| `set(ticks_per_step = clock::sixteenth_ticks, length = 16, swing = 0.5f)` | steps of that many ticks in a pattern of `length`; `swing` 0.5 (straight) to 0.75 is how far through its pair each odd step starts (the classic 66 % is 0.66) |
| `steps(ticks, n, out, max)` | the steps starting at any of those ticks, into `out`; how many |
| `step_at(tick)`, `tick_of(count)` | the step sounding at a tick (a playhead), and the tick a step starts on |
| `ticks_per_step()`, `length()` | its settings |

A `Step` has `index` (in the pattern), `count` (steps since tick 0), `pass` (times round the pattern), `tick` and
`frame` (where in the block it falls, to start a voice on the right sample). The steps follow from the tick numbers,
so locates and the clock's catch-ups come out right; swing moves a step to the nearest tick (96 to the quarter
note).

**`NoteOffs<N>`** holds up to N notes waiting for their note-off, so a note's length ends it, whatever the transport
does:

| Member | Does |
|---|---|
| `add(channel, note, now, length, off)` | note started at tick `now`, lasting `length` ticks. Call it *before* the note on: the same note still waiting is ended first, so the old note-off does not cut the new note. When all N wait, the one due soonest is ended |
| `due(tick, off)` | ends the notes whose length has run at `tick`, and any that started after it (time went back: a locate) |
| `all(off)` | ends every one: call it when the transport stops (`on_transport`) |
| `waiting()` | how many wait |
| `add_midi`, `due_midi`, `all_midi` | the same, sending MIDI note-offs (`midi::note_off`) |

`off` is called as `off(channel, note)`: end your own voice there, or send what you like.

**Probability and conditions:** `chance(probability, random)` is true with that probability (a `dsp::Random`);
`every(a, b, pass)` is true on the a-th of every b passes (`every(1, 2, step.pass)`: every other time round).

```cpp
enaga::clock::Tick ticks[32];
uint32_t n = enaga::clock::ticks(ticks, 32);
for (uint32_t i = 0; i < n; i++) offs_.due_midi(ticks[i].tick);
enaga::seq::Step due[32];
for (uint32_t i = 0, k = steps_.steps(ticks, n, due, 32); i < k; i++) {
    const MyStep &s = pattern_[due[i].index];
    if (s.on && enaga::seq::chance(s.probability, random_)) {
        offs_.add_midi(channel, s.note, due[i].tick, s.length);
        enaga::midi::note_on(channel, s.note, s.velocity);
    }
}
```

## Music helpers

In `<enaga/music.hpp>`, namespace `enaga::music`; plain functions for either context.

| Name | Does |
|---|---|
| `note_name(note, out, flats = false, middle_c_octave = 4)` | MIDI note 0-127 as text into `out` (5 chars): "C4", "F#2", "Bb-1". 60 is C4 (3 for the Yamaha convention) |
| `major`, `minor`, `harmonic_minor`, `melodic_minor`, `dorian`, `phrygian`, `lydian`, `mixolydian`, `locrian`, `major_pentatonic`, `minor_pentatonic`, `blues`, `whole_tone`, `chromatic` | scales as 12-bit masks: bit i set when the scale has the note i semitones above its root |
| `scales[]`, `scale_count`; `Scale` | the same with names (`name`, `mask`), for a menu |
| `scale_size(mask)` | notes in an octave |
| `in_scale(note, root, mask)` | whether `note` is in the scale on `root` (any octave of it) |
| `quantize(note, root, mask)` | the nearest note of the scale; between two equally near, the lower |
| `degree(index, root, mask)` | the index-th note of the scale from `root` (a note number), negative going down: lays a scale across pads or steps |
| `note_hz(note, a4 = 440)` | the frequency of a (fractional) MIDI note |
| `whole`, `half`, `quarter`, `eighth`, `sixteenth`, `thirty_second`; `dotted(beats)`, `triplet(beats)` | note lengths in beats |
| `seconds(bpm, beats)`, `milliseconds(...)`, `frames(bpm, beats, rate = 48000)`, `hz(bpm, beats)` | how long notes last at a tempo, and as a frequency (a synced LFO or delay: `hz(120, quarter)` is 2) |

## UI toolkit

`<enaga/ui.hpp>`, as `enaga::ui::`: a list and a grid, a page of parameters on the knobs, a confirmation dialog,
text entry, a map of the pads and a file browser, and around them the pieces every screen needs: text built without printf, a status line and key hints,
a message shown for a moment, bars and meters, and waveforms. They're drawn on the `Canvas` with Enaga's font, so apps look
alike, and are header-only, with nothing in the firmware. `examples/widgets` uses all of them.

**Driving them.** An app passes its own key and knob callbacks to the widget it is showing and draws it in `draw`.
Each `key(key, down)` and `encoder(encoder, delta)` returns an `Action`:
- `Action::none`: not for this widget, or nothing changed;
- `moved`, `changed`;
- `chosen` (OK on a list entry, or text accepted);
- `back` (CLR on a list);
- `yes` and `no` (a dialog answered);
- `taken`: an open dialog or text entry took the event and nothing changed, so the app gives it to nothing else.

The widgets keep pointers to the names, titles, parameters and values the app gives them, which must outlive them.
Text given to open a dialog, a text entry, a notice or a file browser (its folder and extension) is copied. Main
context only. The controls follow the original firmware's: knobs A-D for parameters, the selection buttons under
the screen for groups, UP / DOWN or VALUE in lists, OK and CLR to answer. F1 stays the app's.

```cpp
enaga::ui::List list;                                  // members of the app
void on_key(int key, bool down) override {
    if (list.key(key, down) == enaga::ui::Action::chosen) open(list.cursor());
}
void on_encoder(int encoder, int delta) override { list.encoder(encoder, delta); }
void draw(enaga::Canvas &canvas) override { canvas.clear(); list.draw(canvas); }
```

**`List`**: a scrolling list with a title.
- **Movement:** UP / DOWN or VALUE move the cursor, stopping at the ends. OK gives `chosen`, CLR `back`.
- **Entries:** `set_items(names, count)` for fixed strings, or `set_items(count, label, user)` with a `Label`
  function, `void (int index, char *out, int size, void *user)`, for entries that change. `set_count` changes
  how many there are and `set_title` sets the title.
- **Cursor:** `cursor()` and `select(index)`. `count()` and `name(index, out, size)` read the list back.
- **Drawing:** `draw(canvas, top, bottom)` shows the title and as many rows (`row_height`, 11 px) as fit, the
  cursor's on a dim bar, with marks at the right when there is more above or below.

**`ParamPage`**: the original firmware's way of editing.
- **Groups:** the page's parameters go in groups of four, in order, on knobs A-D. The selection buttons flip
  between groups (wrapping). Turning a knob changes its parameter, clamped; pushing it returns the parameter to its
  initial value.
- **Setting up:** construct it, or call `set(title, params, count, values)`, with an array of `Param` and the
  app's own `int` values, one per parameter. The page only changes those values.
- **Changes:** after `Action::changed`, `changed()` is the parameter. `set_value(param, value)` sets one from the
  app, clamped (`false` for a parameter the page hasn't). `value(param)` reads one (0 for one it hasn't). `set_values(values)` swaps in another array for the same parameters
  (another track's, say) and keeps the group on show; `set` starts again at the first group.
- **Speed:** one detent moves a parameter by its `step`. When a parameter has more than
  `ParamPage::wide_steps` (100) steps, turning it quickly moves it further: a detent within 60 ms of the last one
  the same way counts three, within 30 ms eight. `set_acceleration(false)` turns that off. The times and counts may
  be retuned in any release; `wide_steps` is the one fixed number.
- **Groups from the app:** `groups()`, `group()` and `show_group(n)`. `set_group_names(names)`, a name for each
  group, shows them as tabs on the title line, the current one lit, in place of "group/groups" (which stays when
  the names do not fit beside the title).
- **Columns:** `set_columns(true)` puts the four side by side, each with its letter, name, value and a bar, in
  place of rows. Names and values then show five characters each, so keep them short.
- **Drawing:** `draw(canvas, top)` shows the title and "group/groups". Then a row per knob: its letter, the name
  with a bar for the value's place in its range, and the value at the right, brighter when it is not the
  initial one.
- **A `Param`** has, in this order, `name` (12 characters show), `min`, `max` and `initial`, and how to show the
  value: `labels` (a name for every value from `min` to `max`), `format`, a
  `void (*)(int value, char *out, int size, void *user)` writing at most `size` bytes with the terminating 0 (`size`
  is at least 13; 12 characters show), or the number with an optional `unit`; then `step`, how far a detent moves
  it (1). Fill it by name: `{.name = "CUTOFF", .min = 0, .max = 127, .initial = 64, .format = hertz}`,
  `{.name = "DELAY", .min = 0, .max = 2000, .initial = 250, .unit = "MS", .step = 10}`. `user` is the page's
  `set_user(pointer)`, for the app's own state (nullptr until set). The page's `format(param, out, size)` gives the
  text shown.

**`Dialog`**: a question in a box over the screen.
- `open(message, yes = "YES", no = "NO")`. The message has up to three lines, split at `'\n'`, 19 characters each;
  `yes` and `no` (6 characters each) are the answers' words, shown as `OK:YES  CLR:NO` (`open("DELETE KICK?",
  "DELETE", "KEEP")` shows `OK:DELETE  CLR:KEEP`). It copies all three.
- While it is `active()`, it takes every key and knob. OK gives `yes`, CLR `no`, and both close it; anything else
  gives `taken`. `close()` closes it without an answer.
- `draw(canvas)` after the page, so it sits on top.

**`TextEntry`**: editing a short name.
- `open(title, initial, chars)` takes up to `max_chars` (16). Lower case in `initial` becomes upper case, and
  characters the font lacks become spaces.
- **Moving:** LEFT / RIGHT or knob A move the cursor.
- **Changing:** VALUE, knob B or UP / DOWN step the character under it through `characters`: space, A-Z, 0-9 and
  `- + . # !`. All are safe in file names.
- **Answering:** OK gives `chosen` and CLR `no`, both closing it. While it is `active()` it takes every key and knob:
  what changes nothing gives `taken`.
- **Reading:** `text()` is the text without trailing spaces, and `cursor()` the position.
- `draw(canvas, top)` shows the title, the text in boxes with the cursor's lit, and the controls.

**`Grid`**: cells in rows and columns, such as a bank of patterns or sound slots; a `List` in two dimensions.
- `set_items(names, count, columns)`, or `set_items(count, columns, label, user)` with a `Label` function as in
  `List`; `set_title`. Up to `Grid::max_cells` (64) cells.
- **Movement:** the arrow keys move the cursor, stopping at the edges; VALUE moves it through the cells in order.
  OK gives `chosen`, CLR `back`. `cursor()`, `select(cell)`, `count()`, `columns()`.
- **Lights:** `light(cell, on)` fills a cell (a slot that holds something, a pattern that is playing); `lit(cell)`
  and `clear_lights()`.
- `draw(canvas, top, bottom)`: the title, then as many rows of cells (`cell_height`, 12 px) as fit, scrolled to
  the cursor's row. Each cell is its share of the screen's width, and its label shows as many characters as fit
  (four in a quarter). The cursor's cell is framed.

**`PadMap`**: the fifteen pads as they lie on the panel, for a screen that says what each pad does. Two staggered
rows like a piano's keys: eight below (pads 0, 2, ... 14, left to right) and seven above (pads 1, 3, ... 13), each
upper pad over the gap between two lower ones.
- `label(pad, text)` (two characters show), `level(pad, grey)` (0 dark to 15), `select(pad)` to frame one (-1 for
  none) and `selected()`. The map takes no events: the app sets it, from `on_pad_press` and `on_pad_release`, say.
- `draw(canvas, top)` draws the upper row at `top` and the lower one under it, `PadMap::height` (28) pixels in all.
- `PadMap::x(pad)` and `PadMap::upper(pad)` give a pad's place, for drawing more over it; each pad is
  `cell_width` (16) by `cell_height` (14) pixels.

**`FileBrowser`**: choosing a file on the card.
- `open(folder, extension)` lists `folder` (`"/SAMPLES"`) in the background through the file service. With an
  extension (`".WAV"`, any case) only those files show. Folders always show, first, ending in `/`; then files,
  each sorted by name ignoring case. Names show as `Line::shown` makes them.
- **Keys:** UP / DOWN or VALUE move. OK or RIGHT on a folder goes into it (`moved`); OK on a file gives `chosen`,
  and `path()` is its full path. CLR goes back up, and in the folder `open` started from (or at the card's root, from
  anywhere else) gives `back`. LEFT goes up a folder past the one `open` started from, as far as the card's root, so
  a user can reach `/RECORD`, `/SAMPLES` or another app's folder (`/ENAGA/DATA/<FOLDER>`); apps may read anywhere.
  LEFT and RIGHT give `taken` when there is nowhere to go (from 1.1; an app built with 1.0 has the browser it was
  built with).
- **Reading:** `folder()`, `count()`, `cursor()`, `name(index)`, `is_folder(index)`; `loading()` while a listing
  runs, and `error()` (`ENAGA_FILE_OK` or the listing's error).
- `draw(canvas, top, bottom)`: the folder (its end, if long) and the entries; `LOADING`, `EMPTY` or the error's
  name instead when there is nothing to list.
- Up to `FileBrowser::max_entries` (128) entries a folder. Names of `name_bytes` (64) bytes or more are left out,
  as the browser could not give their path; paths are at most `path_bytes` (256). It holds about 9 KB: make it a member of the app, which also keeps it
  alive while a listing runs.

**`Line`**: a line of text built in place, with no printf. It holds at most `Line::capacity` characters (21, the
screen's line), and anything past that is cut off. Each call returns the line, so calls chain, and a `Line` passes
wherever a `const char *` goes:

```cpp
enaga::ui::Line line;
line.add("TEMPO ").fixed(1300, 1).add(" BPM");           // "TEMPO 130.0 BPM"
canvas.text(0, 20, line);
```

- `add(text)` or `add(c)`; `clear()` starts again; `Line(text)` starts with some.
- `number(value, width, pad)`: right-aligned in `width` characters filled with `pad`, so `number(7, 3, '0')` is
  `007`. A wider number is not cut to the width.
- `fixed(value, decimals)`: `value` in units of 10^-decimals, so `fixed(1300, 1)` is `130.0` and `fixed(-5, 2)`
  `-0.05`.
- `hex(value, digits)`, upper case.
- `note(note)`: a MIDI note's name with middle C (60) as `C4`; 61 is `C#4` and 0 `C-1`.
- `shown(text, max)`: text from outside the app (a file name, say) as the font can draw it: lower case raised and
  anything else the font lacks shown as `-`, at most `max` characters. `kick_01é.wav` becomes `KICK_01--.WAV` (é is
  two bytes).
- `add_if_fits(part)` adds all of `part` or none of it, and says which: for a status line made of optional
  pieces, most important first.
- `column(at)` pads with spaces up to character column `at`, to line values up.
- `text()`, `length()`, `room()` (characters left), and `copy_to(out, size)` for a buffer such as a `Param`'s
  `format` output.

`drawable(c)` says whether the font has a character (lower case letters count, drawn as upper case); it draws any
other as `?`.

**The screen's frame.** A status line at the top, key hints on the bottom line, and the widgets between them:
- `status_line(canvas, left, right)`: `left` bright, `right` (optional) dim at the right edge, and a rule under
  both.
- `hint_line(canvas, hints, row)`: key hints such as `"OK: LOAD  CLR: BACK"` on the bottom line, or `row` lines
  above it (10 pixels each).
- The rows: `status_y` (0), `body_top` (12), `body_bottom` (118) and `hint_y` (120). Pass `body_top` and
  `body_bottom` as a widget's `top` and `bottom`.

**`Notice`**: a message shown for a moment, such as "SAVED" or "NO CARD".
- `show(text, duration_ms)` copies the text; the default duration is `Notice::default_ms` (1.5 s).
- `draw(canvas, y)` puts it on a lit bar over the bottom line (`hint_y`) until the time is up. Draw it after the
  hints, and it covers them.
- `showing()`, `text()` (empty once the time is up) and `clear()`.

**Bars and meters.**
- `bar(canvas, x, y, w, h, value, min, max, grey = 9)`: a value's place in its range, a dim track `w` pixels long and
  `h` high (1 by default), lit from the left up to the value. `ParamPage` draws its bars with it.
- `bar_centred(...)`, with the same arguments, is lit from the middle of the range towards the value, with a mark
  at the middle: for values either side of a centre, such as pan or detune.
- `meter(canvas, x, y, w, h, level, peak)`: a level meter, upright (filling from the bottom) when taller than
  wide, otherwise across. `level` and `peak` are fractions of full scale, 0-1; a `peak` of 0 or more is a bright
  mark.
- `meter_db(amplitude, floor_db)` turns an amplitude (1.0 full scale) into a meter fraction on a decibel scale:
  `floor_db` (-48 by default) and below are 0, and 0 dB is 1. `examples/widgets` meters the input this way, with
  the block's peak passed from `audio` to `update` and a peak mark that holds for a second.

**`Waveform`**: a sample's waveform in a box, for trimming, looping and slicing. Each column shows the lowest and
highest value of the frames it covers (a stereo sample's two channels together). A long sample shows its shape;
zoomed in past one frame a column, it is a line through the frames.

```cpp
enaga::ui::Waveform wave_;
wave_.set(sample_);                                      // a dsp::Sample, or set(data, frames, channels)
wave_.zoom(1, start_);                                   // twice as close, start_ staying where it is
// in draw():
wave_.draw(canvas, 0, enaga::ui::body_top, 128, 64);
wave_.mark(canvas, start_);                              // and the end, loop points, the playhead ...
```

- `set(data, frames, channels)`, or `set(sample)` for anything with `data()`, `frames()` and `channels()`, shows
  all of it. The data must stay in place while shown.
- `show(first, count)` and `show_all()` choose the view, kept inside the sample.
- `zoom(steps, around)` zooms: each step closer halves the frames shown, and negative steps double them. Frame
  `around` stays at its place on screen. Zooming stops at all of the sample, and in at `Waveform::min_count` (4)
  frames.
- `scroll(columns)` moves the view by that many of the last draw's columns, back if negative, stopping at the
  ends.
- `first()`, `count()` and `frames()` describe the view and the sample.
- `draw(canvas, x, y, w, h, grey)` draws it, up to `Waveform::max_width` (128) wide, around a dim centre line.
- `mark(canvas, frame, grey)`, after `draw`, puts a line the box's height at a frame, if it is in view.
- `column(frame)` gives the column a frame is in (its first column, when zoomed in past a frame a column), or -1
  if it is out of view. `frame_at(column)` gives the frame at a column. Use them to draw more marks, or to set a
  point from a knob.
- `refresh()` reads again after the frames change. `refresh(frames)` is for a recording that grows: a view of all
  of it stays all of it, and a zoomed view stays where it is.

The frames are read when the view changes, or after `refresh`, and kept; draws only use what was kept. Reading all
of a minute of stereo takes a few tens of milliseconds, once. For a live recording, refresh a few times a second
rather than every frame.

`scope(canvas, x, y, w, h, samples, n, grey)` draws a trace of `n` samples across `w` columns, -1 at the bottom
and 1 at the top: an oscilloscope of the last block, an LFO's cycle, or a wavetable. It reads every sample each
time, so it suits short buffers.

**Layout helpers.** `screen_width` (128), `char_width` (6, the font's advance), `line_chars` (21 to a line), and
`text_right(canvas, y, text, grey, x_end)` for right-aligned text. The font is listed under "Display" above.

## DSP library

`<enaga/dsp.hpp>`, namespace `enaga::dsp`. Everything is float, at any sample rate. Each class wraps a plain C
state struct from `<enaga/dsp.h>` (its public `state_` member) and calls the C functions, so C code can work on
the same object.

**Conventions**

- **Process in blocks.** Methods that take a buffer and a count (`render_add`, `process`, `render`, `read`) are
  *block functions*, compiled by TI's cl6x (the SDK's prebuilt copy, or your own cl6x): several times faster
  than GCC's code, and the same samples either way. Per-sample `step()` calls are for code that needs them, such as feedback loops.
- **`_add` adds** into the output buffer; clear it first (`enaga_clear`) when starting a mix.
- **Coefficients at control rate.** Filter and envelope settings cost a reciprocal or an exponential; compute them
  when a parameter changes, or once per block, not per sample.
- **Nothing divides.** The C674x has no divide instruction, and a division stops cl6x from pipelining a loop. The
  library uses `reciprocal`; oscillators take both `dt` and `inv_dt` so the caller computes `1 / dt` once.
- **Buffers on the heap, in `init()`.** Delay lines, effects and FIR history allocate when initialised; never in
  `audio`.
- Unless stated, buffer arguments must not overlap; "out may be in" marks the ones that work in place.

### Math

Two kinds of float math:
- **Fast** math in `enaga::dsp` (C: `enaga_` and the same name, `<enaga/dsp/math.h>`), made for audio code. It is
  inline, has no branches (so cl6x can pipeline loops that use it), never divides, and its accuracy is stated per
  function.
- **The standard functions** of `<cmath>` and `<math.h>` (`std::sin`, `sinf`, ...; see below), within 1 ulp.

| Function | C | Gives | Accuracy |
|---|---|---|---|
| `exp2(x)` | `enaga_exp2` | 2^x, x clamped to ±126 | relative 3e-7 |
| `exp(x)` | `enaga_exp` | e^x | as `exp2` |
| `log2(x)` | `enaga_log2` | log₂ x, x > 0 | absolute 2e-7 for 0.5-2, else 2e-7 × \|log₂ x\| |
| `log(x)`, `log10(x)` | `enaga_log`, `enaga_log10` | natural and base-10 logarithms, x > 0 | as `log2` |
| `pow(x, y)` | `enaga_pow` | x^y for x > 0; 0 for x ≤ 0 | relative 3e-7 + 1.4e-7 × \|y log₂ x\| |
| `db_to_gain(db)`, `gain_to_db(g)` | `enaga_db_to_gain`, `enaga_gain_to_db` | decibels to an amplitude ratio and back (0 dB = 1); `gain_to_db` floors at -600 dB | as `exp2`, `log2` |
| `semitones(s)` | `enaga_semitones` | the frequency ratio of `s` semitones | as `exp2` |
| `sqrt(x)`, `rsqrt(x)` | `enaga_sqrt`, `enaga_rsqrt` | √x for x ≥ 0 (0 below), 1 / √x for 1e-37 < x < 1e37 | relative 3e-7 |
| `sin(x)`, `cos(x)` | `enaga_sin`, `enaga_cos` | in radians | absolute 4e-6 + 1e-7 × \|x\| |
| `tan(x)` | `enaga_tan` | in radians | relative 2e-5 for \|x\| ≤ 1.5 |
| `sin_turns(t)`, `cos_turns(t)` | `enaga_sin_turns`, `enaga_cos_turns` | sin and cos of 2π t, `t` in turns, any value | absolute 4e-6 |
| `tan_pi(x)` | `enaga_tan_pi` | tan(π x) for 0-0.49 (clamped): a filter's prewarped cutoff, x = cutoff / rate | relative 1e-4 |
| `atan(x)`, `atan2(y, x)` | `enaga_atan`, `enaga_atan2` | the angle in radians; `atan2` in (-π, π], 0 at the origin | absolute 5e-7 |
| | `enaga_atan_unit(t)` | atan t for 0 ≤ t ≤ 1 only, the polynomial under both | absolute 2e-7 |
| `asin(x)`, `acos(x)` | `enaga_asin`, `enaga_acos` | x clamped to [-1, 1] | absolute 1e-6; 4e-4 within 1e-6 of ±1 |
| `tanh(x)` | `enaga_tanh` | the smooth saturation curve, exactly ±1 from \|x\| = 9.1 | relative 6e-7 |
| `soft_clip(x)` | `enaga_soft_clip` | x for small x, smoothly to ±1 at \|x\| ≥ 1.5 (cheaper than `tanh`) | exact cubic |
| `reciprocal(x)` | `enaga_reciprocal` | 1 / x without a division, 1e-37 < \|x\| < 1e37 | relative 2e-7 |
| `abs(x)`, `copysign(x, s)` | `enaga_abs`, `enaga_copysign` | \|x\|; x with the sign of s | exact |
| `wrap(x)` | `enaga_wrap` | x - floor(x), in [0, 1) (\|x\| < 2^31): wraps a phase | exact |
| `clamp(x, lo, hi)`, `lerp(a, b, t)`, `floor_int(x)` | `enaga_clamp`, `enaga_lerp`, `enaga_floor_int` | the usual | |
| `pi` | `ENAGA_PI` | π | |

**The standard functions.** `#include <cmath>` (or `<math.h>` in C) gives the float functions of the C standard,
from `runtime/libm.c`. An app links only the ones it calls.
- **Trigonometric and hyperbolic:** `sin`, `cos`, `sincosf`, `tan`, `asin`, `acos`, `atan`, `atan2`, `sinh`,
  `cosh`, `tanh`.
- **Exponentials and logarithms:** `exp`, `exp2`, `expm1`, `log`, `log2`, `log10`, `log1p`, `pow`.
- **Roots and distances:** `sqrt`, `cbrt`, `hypot`.
- **Rounding and parts:** `floor`, `ceil`, `trunc`, `round`, `lround`, `rint`, `lrint`, `nearbyint`, `fmod`,
  `modf`, `frexp`, `ldexp`, `scalbn`.
- **The rest:** `fabs`, `copysign`, `fmin`, `fmax`, `fdim`; the classification macros (`isnan`, `isinf`,
  `isfinite`, `signbit`, `fpclassify`), `INFINITY`, `NAN`, and POSIX's `M_PI` and its kin.

C names end in `f` (`sinf`); in C++, `std::sin` takes a float. Every function is within 1 ulp of the exact result
over the whole float range, `sin` of 1e30 included. `tests/test_dsp.py` measures each against the host's libm, and
`tests/test_math.py` checks them on the emulated C674x. They work in double internally, which costs several times
more than the fast functions (on the emulator: `std::sin` about 300 cycles a call against `sin`'s 80, `std::pow`
830 against 195). So use them where accuracy or porting matters, and the fast ones in `audio`.

**Only float.** There are no double math functions: `std::sin(1.0)` is a compile error ("use of deleted
function"), as is `std::sqrt(2)` with an integer. In C, `sin(x)` is an undeclared function. Write `1.0f`, or use
float variables. A double constant such as `M_PI` makes a whole expression double, so write `(float)M_PI`, or
`enaga::dsp::pi`. Files built by cl6x (`*.ti.c`) get TI's own `<math.h>` instead, whose double functions are not
there to link; use the `enaga_` functions in them.

`Random(seed)`: xorshift32. `next()` (32 bits), `bipolar()` [-1, 1), `unipolar()` [0, 1),
`add_noise(out, n, level)` (adds white noise, a block function), `state()` (the state, for C code).

### Buffers

C functions from `<enaga/dsp.h>`, callable from C++ as they are. Block functions.

| Function | Does |
|---|---|
| `enaga_clear(buf, n)` | buf = 0 |
| `enaga_add(out, in, n)` | out += in |
| `enaga_mix(out, in, n, gain)` | out += gain × in |
| `enaga_scale(buf, n, gain)` | buf ×= gain |
| `enaga_multiply(buf, gain, n)` | buf ×= gain, sample by sample (a VCA from an envelope buffer) |
| `enaga_mix_product(out, a, b, n, gain)` | out += gain × a × b (ring modulation) |
| `enaga_soft_clip_buffer(buf, n, drive)` | buf = soft_clip(drive × buf) |
| `enaga_ramp_stereo_add(in, left, right, n, &gl, &gr, step_l, step_r)` | pans `in` into `left` / `right` with gains stepping by `step_l` / `step_r` each sample (click-free gain changes); `gl` and `gr` are left at their final values |
| `enaga_exp2_buffer(buf, n)`, `enaga_reciprocal_buffer(buf, n)`, `enaga_tan_pi_buffer(buf, n)` | the math function on every value |
| `enaga_sqrt_buffer(buf, n)` | buf = sqrt(buf) (cl6x: 8 cycles a value) |
| `enaga_tanh_buffer(buf, n, drive)` | buf = tanh(drive × buf), saturation (cl6x: 18 cycles a value) |
| `enaga_noise_add(&state, out, n, level)` | adds white noise (`Random::add_noise`) |

The math buffers are for control values too: gather every voice's pitch or cutoff into one array and convert them
in one call. cl6x's fast loops need 10 values or more, so pad a short array (16 values cost less than 8).

### Sample formats and rate conversion: `Resampler`

From a WAV's data (`<enaga/wav.hpp>` finds it) to float or int16, and from one sample rate to another. C functions
from `<enaga/dsp.h>`, block functions; `Resampler` (`<enaga/dsp/sample.hpp>`) wraps the rate conversion.

| Function | Does |
|---|---|
| `ENAGA_PCM_U8`, `ENAGA_PCM_S16`, `ENAGA_PCM_S24`, `ENAGA_PCM_S32`, `ENAGA_PCM_FLOAT` | the formats: the bits per sample, 33 for 32-bit float. 8-bit WAV is unsigned |
| `enaga_pcm_format(encoding, bits)` | the format of a `wav::Format`'s `encoding` and `bits`, or -1 |
| `enaga_pcm_bytes(format)` | bytes per sample |
| `enaga_pcm_to_float(src, format, stride, out, n)` | `n` samples from `src`, every `stride`-th, to float (±1 full scale). `src` may be at any address: it is read byte by byte. `stride` 1 keeps samples as they are (mono, or interleaved kept interleaved); the channel count, with `src` at a channel's first sample, takes that channel out of interleaved data |
| `enaga_pcm_to_int16(src, format, stride, out, n)` | the same to int16, half the memory of float: rounded to nearest, saturated |
| `enaga_int16_to_float(in, out, n, gain)` | out = gain × in / 32768, for playing int16 samples |
| `enaga_float_to_int16(in, out, n)` | out = in × 32768, rounded and saturated, for a 16-bit WAV |
| `enaga_float_to_pcm(in, dst, format, n)` | `n` floats to `format` at `dst` (any address, written byte by byte), in order: the reverse of `enaga_pcm_to_float`, × 2^(bits-1), rounded and saturated (8-bit unsigned; infinity and NaN write silence), so a sample read and written back is unchanged. `wav::Writer` uses it |

```cpp
// A stereo file's left channel, from data read off the card, as int16 (the right: src + bytes, the same stride).
int format = enaga_pcm_format(wav.encoding, wav.bits), bytes = enaga_pcm_bytes(format);
enaga_pcm_to_int16(data, format, wav.channels, left, frames);
```

**Rate conversion** is a 64-tap Kaiser-windowed sinc, mono and streaming: feed it input in blocks of any size and
it writes the outputs they make. From 44.1 kHz it is flat to 19 kHz (-0.6 dB at 20 kHz); going down, what would
alias below 0.86 of the new Nyquist is about 89 dB down. Each output costs about 128 multiply-adds, so convert a
sample when it is loaded, not per voice in `audio` (to play at a pitch, interpolate).

| Name | Does |
|---|---|
| `Resampler::init(in_rate, out_rate)` | a conversion from the start of a sound; makes its filter table (16.6 KB, from the heap: in `init()`) |
| `Resampler::init(other)` | another channel at the same rates, sharing `other`'s table |
| `process(in, n_in, out, max_out, used)` | converts up to `n_in` inputs into at most `max_out` outputs; returns the outputs written and sets `used` to the inputs taken. If it filled `out`, call again with the inputs not yet used (none, if all were): outputs may still be waiting |
| `reset()` | back to the start of a sound |
| C: `enaga_resample_table_size()`, `enaga_resample_table(table, in_rate, out_rate)`, `enaga_resampler_init(&r, table, in_rate, out_rate)`, `enaga_resample(&r, in, n_in, out, max_out, &used)`; `ENAGA_RESAMPLE_TAPS`, `ENAGA_RESAMPLE_PHASES`; the state `enaga_resampler` | the same; the table is the caller's |

Output 0 is input 0's instant, with no delay. Each output needs `ENAGA_RESAMPLE_TAPS / 2` (32) inputs after it, so
at the end of a sound feed that many zeros to get the last outputs. Rates are whole Hz, 1 to 1,000,000; the
ratio is exact (32.32 fixed point), so a long sound does not drift.

### Samples and their player: `Sample`, `SamplePlayer`

In `<enaga/dsp/sample.hpp>` (C: `enaga_sample`, `enaga_sample_player` in `<enaga/dsp.h>`).

**`Sample`** is a sound in memory: `frames` frames of float, or of int16 for half the memory, at `rate` Hz, one
channel or two interleaved (L R L R). It owns its frames and is not copyable. `wav::Loader` fills one from a file;
an app can also fill its own. `SamplePlayer` plays either; `ui::Waveform` shows float ones only.

| Member | Does |
|---|---|
| `allocate(frames, channels, rate, int16 = false)` | room for that many frames (channels 1 or 2), zeroed; `false`, leaving it empty, when the heap has no room (unlike `new`, which stops the app). Main context. `int16`: as int16, each frame x / 32768 |
| `release()` | frees the frames |
| `data()`, `frames()`, `channels()`, `rate()`, `empty()` | frame i is `data()[i]`, or `[2 i]` and `[2 i + 1]` (float samples; `nullptr` for int16) |
| `data16()`, `int16()` | the same frames of an int16 sample (`nullptr` for float); whether it is one |
| `set_frames(frames)` | shortens it (the memory stays) |
| `rate_for(semitones, out_rate = 48000)` | the player's `rate` for that pitch offset: 0 plays it as recorded, whatever its rate |
| `state_` | the C struct, for C code |

**`SamplePlayer`** plays one voice from a `Sample`, which must outlive the playing. The position is in 32.32 fixed
point, so the pitch does not drift, and is read by 4-point cubic (Catmull-Rom) interpolation. At rate 1 a sample
at the output rate plays exactly as stored. Frames outside the sample read as its first or last.

| Member | Does |
|---|---|
| `start(sample, reverse = false)`, `start(sample, start, end, reverse = false)` | from the start of the sample (or of frames `start` to `end`, end excluded; 0 or past the end means the end), or from the end backwards; no loop |
| `set_loop(mode, loop_start, loop_end)`, `set_loop(mode)` | `SamplePlayer::off`, `forward` or `ping_pong` between those frames, once the playing reaches them. `set_loop(off)` at a note's release lets it play out to its end |
| `render(left, right, n, rate)` | writes up to `n` raw frames, `rate` source frames per output frame (`rate_for`): a mono sample into `left` only (`right` may be `nullptr`), stereo into both; zeros after the end. Returns the frames played. For an app's own envelope and pan (`enaga_multiply`, `enaga_ramp_stereo_add`) |
| `render_add(left, right, n, rate, gain_l, gain_r)` | adds into `left` and `right` (a mono sample into both), with the gains moving in a straight line from the last block's to these, so changes do not click; the first block after `start` takes them at once |
| `active()`, `stop()`, `position()` | whether it is playing; stop; where, in frames |
| C: `enaga_sample_player_start`, `enaga_sample_player_render`, `enaga_sample_player_render_add`; `ENAGA_LOOP_OFF`, `ENAGA_LOOP_FORWARD`, `ENAGA_LOOP_PING_PONG` | the same |

```cpp
// A pad sampler voice: played at the pad's pitch, panned, looping while held.
voice.player.start(sample_);
voice.player.set_loop(enaga::dsp::SamplePlayer::forward, loop_start, loop_end);
// in audio():
voice.player.render_add(left, right, frames, sample_.rate_for(semitones), gain * pan_l, gain * pan_r);
```

**`StretchPlayer`** plays a `Sample` at a speed and a pitch of its own: slower without going lower, or higher
without getting shorter. It plays overlapping grains, each faded in and out, and starts each where the sample best
matches what the grain before it is playing (WSOLA), so sustained sounds stay smooth. Sharp attacks can sound
doubled, more so at slow speeds; a shorter grain helps.

| Member | Does |
|---|---|
| `start(sample, loop = false, grain_s = 0.04, out_rate = 48000)`, `start(sample, start, end, loop, grain_s = 0.04, out_rate = 48000)` | the whole sample, or frames `start` to `end`, looping between them if `loop` (the loop must join smoothly, as for `SamplePlayer`). Grains of 20-100 ms: 40 ms suits most material, longer for pads, shorter for drums |
| `render(left, right, n, speed, rate)` | writes `n` frames (a mono sample into `left` only). `speed` and `rate` are source frames per output frame, each up to 8: `sample.rate_for(0)` for both plays it as recorded; half that `speed` takes twice as long at the same pitch; `rate_for(12)` as the `rate` is an octave up at the same length. Speed 0 holds one moment. Zeros after the end; returns the frames played |
| `active()`, `stop()`, `position()` | whether it is playing; stop; where the playing is, in frames |
| C: `enaga_stretch_player` (`enaga_stretch_player_start`, `enaga_stretch_player_render`); `ENAGA_STRETCH_SEEK`, `ENAGA_STRETCH_POINTS` | the same |

It costs about 5,000 cycles a block for a mono sample, and about 32,500 in a block where a grain starts (one in 15
at 40 ms), when it searches for the best match. Its state is about 2.4 KB, most of it the search's buffers.

### Voices: `VoiceAllocator`, `NoteStack`

In `<enaga/dsp/voices.hpp>`: which of an app's voices plays each note. Plain C++ (no C state); the voices
themselves stay in the app's own array. Audio context.

**`VoiceAllocator<N>`** for N voices. A *key* (0 or above) is whoever plays a note (a pad, a MIDI note number, channel × 128 + note), so the
note off finds the voices it started.

| Member | Does |
|---|---|
| `allocate(sounding)` | the voice for a new note, where `sounding(v)` says whether voice v still makes sound (its envelope is active): a silent voice, else the oldest released, else the oldest held (stolen). Marks nothing |
| `start(v, key, retrigger = true)` | voice v is held by key, and the newest; `retrigger` false (legato) keeps its age |
| `release(key, f)`, `release_all(f)`, `release_voice(v)` | releases the voices key holds (or all), calling `f(v)` for each to start its release; the count |
| `each_held(key, f)` | `f(v)` for each voice key holds (pressure on that note) |
| `held(v)`, `key(v)`, `age(v)`, `reset()` | voice v's state; `size` is N, `no_key` -1 |

```cpp
int v = voices_.allocate([&](int i) { return voice_[i].amp.active(); });
voices_.start(v, key);
voice_[v].start(note, velocity);
...
voices_.release(key, [&](int i) { voice_[i].amp.gate_off(); });
```

One key may hold several voices (unison: allocate and start one per voice). **`NoteStack<N>`** keeps the keys held
for monophonic playing, newest on top: `push(key, note, velocity)` (a key played again moves to the top; when full
the oldest goes), `remove(key)` (`true` if it was there), `top()`, `empty()`, `size()`, `[i]` (0 the oldest),
`clear()`; a `Note` has `key`, `note`, `velocity`. On a release, `top()` is the note to go back to (last-note
priority). `examples/synth` uses both, and `enaga::Queue` for its note events.

### Oscillators: `Oscillator`, `Wave`

Saw and pulse are PolyBLEP band-limited; triangle, sine and square are plain. `dt` is the frequency in cycles per
sample (frequency / rate), in [0, 0.5), and `inv_dt` its reciprocal; `dt` 0 holds the phase, so the wave stays at
its value (`inv_dt` is then unused), and `reset(phase)` pins it. The phase is a 32-bit fraction of a turn and wraps by
itself.

| Member | Does |
|---|---|
| `render_add(out, n, wave, dt, inv_dt, level, width = 0.5)` | adds `level` × the wave; `wave` is `Wave::saw`, `pulse`, `triangle`, `sine` or `square`; pulse and square `width` 0.05-0.95. `Wave::square` is plain, +1 then -1 with no band-limiting and no DC removed: for sub-oscillators, LFO-like uses and deliberately aliased sounds (`sync_add` plays it as the pulse) |
| `sync_add(out, n, master, master_dt, master_inv_dt, carry, wave, dt, inv_dt, level, width = 0.5)` | hard sync: this oscillator's phase restarts whenever `master`'s wraps, band-limited. Call it **before** rendering the master's own block (it reads the master without moving it). `carry` is a float the caller keeps per voice, zeroed at the note's start |
| `advance(n, dt)` | moves the phase on silently, as `render_add` would (a muted sync master) |
| `table_add(out, n, table, bits, dt, level)` | a wavetable the app fills: 2^`bits` samples of one cycle (bits 1-24) plus a guard sample equal to the first; linear interpolation; `dt` in (-0.5, 0.5), negative runs backwards. Band-limiting is the table's job |
| `morph_add(out, n, a, b, bits, morph, dt, level)` | two tables of one size crossfaded, (1 - morph) × a + morph × b |
| `phase()`, `reset(phase = 0)` | the phase in turns [0, 1) |

### Filters

**`Svf`, `SvfCoefficients`**: the topology-preserving (trapezoidal) state-variable filter, stable under fast
modulation, with low-, band- and high-pass at once.

| Member | Does |
|---|---|
| `SvfCoefficients::make(cutoff, resonance, rate)` | cutoff in Hz, resonance 0 (none) to 1 (just short of self-oscillation) |
| `SvfCoefficients::from_q(cutoff, q, rate)` | from Q instead, as filter designs give it: 0.5 none, 0.707 Butterworth, up to 50 (`make`'s resonance 1) |
| `SvfCoefficients::from_g(g, k)` | from g = tan(π cutoff / rate) and k = 1 / Q (2 for none, towards 0) |
| `Svf::process(in, out, n, c, output = low_pass)` | a block of one output, an `Svf::Output`: `Svf::low_pass`, `band_pass` or `high_pass` (out may be in) |
| `Svf::cascade(a, ca, b, cb, in, out, n, output = low_pass)` | two in series (a 24 dB filter from two 12 dB ones), about twice as fast as two `process` calls |
| `Svf::step(x, c)` | one sample: an `Svf::Out` with `low`, `band`, `high`; `low(x, c)` the low-pass alone |
| `Svf::reset()` | clears the state |

For many filters at once, `enaga_svf_coefficients_buffer(g, k, c, n)` computes `n` sets from arrays of g and k
(`SvfCoefficients` has the C struct's layout, so an array of either works).

**`OnePole`**: y += a (x - y), for smoothing and damping. `OnePole::coefficient(cutoff, rate)` gives
a = 1 - exp(-2π cutoff / rate); `step(x, a)`, `process(in, out, n, a)` (out may be in), `value()`,
`reset(y = 0)`.

**`DcBlocker`**: a high-pass a few hertz up that takes out any offset, y = x - x1 + r y1. Put one after a
waveshaper, an asymmetric distortion or a resonant filter, and on recordings. `DcBlocker(cutoff = 10, rate)` and
`set(cutoff, rate)` (10 Hz is -3 dB there and 0.1 dB down at 50 Hz); `step(x)`, `process(in, out, n)` (out may be
in), `reset()`. C: `enaga_dc_blocker`, `enaga_dc_blocker_coefficient(cutoff, rate)`, `enaga_dc_blocker_step`,
`enaga_dc_blocker_process`.

**`Biquad`, `BiquadCoefficients`**: Audio EQ Cookbook shapes, direct form I.
`BiquadCoefficients::make(type, frequency, q, rate, gain_db = 0)` with `type` one of `low_pass`, `high_pass`,
`band_pass` (0 dB at the centre), `notch`, `all_pass`, `peak`, `low_shelf`, `high_shelf`; frequency in Hz (clamped
to 0.0001-0.49 of the rate); q > 0, 0.7071 Butterworth (and the steepest shelf without overshoot); `gain_db` for
peak and the shelves. `Biquad::process(in, out, n, c)` (out may be in), `Biquad::cascade(a, ca, b, cb, in, out,
n)` (fourth order, faster than two calls), `step(x, c)`, `reset()`.

**`Eq`**: a stereo four-band EQ, a low shelf, two peaks (parametric) and a high shelf, each a cookbook biquad,
run as two cascades a channel (about 2,900 cycles a block, emulator). It starts flat with the bands at 100 Hz,
500 Hz, 2.5 kHz and 8 kHz; a band at 0 dB passes the signal unchanged.

| Member | Does |
|---|---|
| `Eq(rate = 48000)` | flat |
| `set_low(hz, gain_db)`, `set_high(hz, gain_db)` | the shelves' corner and gain (±24 dB), at the steepest slope without overshoot |
| `set_mid(Eq::mid1 or Eq::mid2, hz, q, gain_db)` | a peak's centre, width (q 0.3 wide to 10 narrow) and gain (±24 dB) |
| `process(in_l, in_r, out_l, out_r, n)` | both channels; out may be in |
| `coefficients(band)`, `reset()` | a band's `BiquadCoefficients` (for drawing the curve); the filters' history cleared |

Set it between blocks. A large jump in a setting can click, so glide a knob's value (`Smoothed`) into it.

**`Fir`**: out[i] = Σ taps[k] × in[i - k] on taps the app keeps (they must outlive the filter).
`init(taps, length)` allocates the history on the heap (call it in `init()`); `process(in, out, n)` (out may be
in). Sums in the order k = 0, 1, ... as the plain loop would.

### Envelopes and LFOs

Both run at whatever rate the caller steps them: per sample for an amplitude envelope, once per block for
modulation. Their settings are computed for that rate.

**`Envelope`, `EnvelopeShape`**: ADSR from one-pole segments; the attack aims past full level
(`kAttackTarget`, 1.3) and stops at 1, a curve like an analogue envelope's.

| Member | Does |
|---|---|
| `EnvelopeShape::make(attack_s, decay_s, sustain, release_s, step_rate)` | times in seconds (attack to full, decay and release to within 1 % of their target, not time constants), sustain 0-1, `step_rate` the rate it is stepped at; an attack under one step (0) is at full level from the first step |
| `EnvelopeShape::make(attack_s, hold_s, decay_s, sustain, release_s, step_rate)` | the same with a hold at full level between attack and decay (AHDSR); the shape's `hold` is in steps |
| `EnvelopeShape::from_tau(attack_tau, decay_tau, sustain, release_tau, step_rate)` | from time constants (63 % of the way in one tau, 99 % in 4.6), as analogue designs give them |
| `gate_on(retrigger_from_zero = false)` | starts the attack, from the current level unless told to restart from 0 |
| `gate_off()` | starts the release |
| `kill()` | silent and idle at once |
| `render(out, n, shape)` | `n` steps into `out` (a block function): the stages `step` would give, the levels to within about 1e-5 of its (computed eight steps at a time, closer to the exact curve) |
| `step(shape)` | one step; returns the level |
| `stage()`, `active()`, `level()` | the `Envelope::Stage`: `Envelope::idle`, `attack`, `hold`, `decay`, `sustain`, `release`; whether not idle; the level. Compare stages with `==`, not `<`: `hold` was added after the others and its number is the highest |

The shape's constants `kAttackSpan` and `kSpan` are what `make` uses to turn times into coefficients.

**Sustain 0** makes a percussive envelope: once the decay settles (within 1e-4 of 0) the level is 0 and the envelope
is idle, though the gate is still on, so `active()` tells a voice it can be reused. A sustain turned down to 0 while
held ends the same way.

**`Lfo`, `LfoShape`**: bipolar, -1 to 1. `step(shape, dt, random)` with `dt` = rate in Hz / step rate and a
`Random` for sample-and-hold; `value(shape)` without stepping; `phase()`, `reset(phase = 0)`. Shapes:
`LfoShape::sine`, `triangle`, `saw`, `square`, `sample_hold`.

**`Smoothed`, `enaga_smoother`**: a parameter that glides to each new value, so knob moves do not click or zipper
(one-pole, within 1 % of a new target in the time set).

| Member | Does |
|---|---|
| `init(seconds, rate, value = 0, block = 64)` | the glide time at `rate` steps a second, starting at `value` |
| `set(target)`, `jump(value)` | glide to a target; or go there at once (a new note, a preset) |
| `next()`, `render(out, n)` | one step, or `n` steps into `out` (a block function) |
| `advance()` | a whole block of `block` steps at once, for settings recomputed per block (a filter's coefficients) |
| `value()`, `target()`, `settled(tolerance = 1e-5)` | where it is |
| C: `enaga_smoother_coefficient(seconds, rate)`, `enaga_smoother_step`, `enaga_smoother_render` | the same |

### Delays and effects

Construct or `init` these in `init()`: their buffers come from the heap.

**Adding or replacing.** An effect whose `process` takes a last `wet` argument (the delay, chorus, reverb,
flanger, phaser and pitch shifter) *adds* `wet` × its sound to `out`, a send level: `out` keeps what it held, so
in place (`out` = `in`, where allowed) gives the dry signal plus the effect. One without it (tremolo, saturator, auto-wah, tape,
EQ) *replaces* `out` with the processed signal, and a `mix` in its `set` crossfades dry and wet.

**Their state.** Each class's `state()` hands C functions (in a `*.ti.c` file, say) its C struct. The fields of
the effect and dynamics structs, and of the stretch player and resampler, are not part of the interface: they may
change in any release. Those of the filters, oscillators, envelopes, smoothers, delay lines and samples are.

**`DelayLine`**: a ring of a power-of-two size.

| Member | Does |
|---|---|
| `DelayLine(max_samples)`, `allocate(max_samples)` | room for delays up to `max_samples` |
| `capacity()` | the longest delay it holds |
| `write(x)`, `tap(delay)`, `tap_linear(delay)` | per sample: write one, read the one `delay` writes ago (0 = the last), or a fractional delay interpolated |
| `read(delay, out, n)`, `write(in, n)` | blocks: read a block's taps first, then write the block. Sample i sees what `tap(delay)` would, provided delay ≥ n - 1 |
| `read_linear(delay, out, n)` | a modulated read (chorus, flanger, vibrato): out[i] = `tap_linear(delay[i])`, each delay[i] ≥ i |

**`StereoDelay`**: echoes with feedback through a low-pass, optional ping-pong; the time glides to new settings
(bending the pitch like tape, not clicking). `init(max_seconds, rate)`; `set(seconds, feedback, tone, ping_pong)`
(feedback 0-0.95, tone 0 dark to 1 bright); `process(in_l, in_r, out_l, out_r, n, wet)` adds `wet` × the echoes
(out must be other buffers than in).

**`Chorus`**: each channel through an 8 ms delay swept by a sine, the two a quarter turn apart, so mono comes out
wide. `init(rate)`; `set(sweep_hz, depth)` (depth 0-1, up to ±5 ms); `process(in_l, in_r, out_l, out_r, n, wet)`
adds `wet` × the chorus (out may be in). While it is off, `feed(in_l, in_r, n)` keeps its memory current for the
cost of a copy, so turning it up plays nothing stale.

**`Reverb`**: four Schroeder all-passes into an eight-line (`kLines`) feedback delay network. `init(rate)`;
`set(decay_s, damping)` (time to fall 60 dB, 0.2-30 s; damping 0 bright to 1 dark);
`process(in_l, in_r, out_l, out_r, n, wet)` adds `wet` × the reverb of in_l + in_r (out must be other buffers than in).

**`Flanger`**: each channel through a short delay swept by a sine, fed back, the channels a quarter turn apart.
`init(rate)`; `set(sweep_hz, delay_s, depth, feedback)`: sweep 0-20 Hz, the delay it centres on 0.0005-0.01 s,
depth 0-1 (how far it swings; the delay stays over 0.4 ms), feedback -0.95 to 0.95 (negative sounds hollower);
`process(in_l, in_r, out_l, out_r, n, wet)` adds `wet` × the flanged signal. With out holding the dry signal (or
in place), wet 1 gives the deepest notches.

**`Phaser`**: 2-12 first-order all-passes swept together by a sine, with feedback, the channels a quarter turn
apart; each pair of stages makes a notch. `Phaser(rate = 48000)`; `set(sweep_hz, low_hz, high_hz, feedback,
stages = 4)`: sweep 0-20 Hz, between `low_hz` and `high_hz` (an exponential sweep), feedback -0.9 to 0.9, stages
even; `process(in_l, in_r, out_l, out_r, n, wet)` adds `wet` × the all-passed signal, as the flanger. Needs no heap.

**`Tremolo`**: the level swept by a sine, the right channel `spread` of a turn behind the left: spread 0 is a
tremolo, 0.5 an auto-pan (the two channels' gains then add up to the same at every moment). `Tremolo(rate =
48000)`; `set(rate_hz, depth, shape = 0, spread = 0)`: 0-40 Hz, depth 0-1 (1 reaches silence), shape 0 (a sine)
to 1 (nearly square); `process(in_l, in_r, out_l, out_r, n)` (out may be in). Needs no heap.

**`Saturator`**: tanh with drive into it and a bias for asymmetry, which adds even harmonics as a valve or tape
does. The DC the bias makes is taken out, the level is kept (a full-scale input comes out at full scale) and the
dry signal can be mixed back. `Saturator(rate = 48000)`; `set(drive_db, bias = 0, mix = 1)`: drive 0-40 dB, bias
0-1, mix 0 (dry) to 1; `process(in_l, in_r, out_l, out_r, n)` (out may be in). Needs no heap. It doesn't
oversample: at high drive, the harmonics of high notes alias. Put a low-pass before it to soften that.

**`AutoWah`**: a resonant filter whose cutoff follows the playing's level (a peak follower on the louder channel):
a wah when it's a band-pass, an envelope filter when it's a low-pass. `AutoWah(rate = 48000)`; `set(sensitivity,
low_hz, high_hz, q = 4, attack_tau = 0.005, release_tau = 0.1, output = AutoWah::band, mix = 1)` (the times are
the follower's time constants in seconds): sensitivity 0-1 is
0 to 40 dB of gain on the level, so quieter playing still opens it fully; it sweeps from `low_hz` when quiet to
`high_hz` when loud; q 0.5-20; `AutoWah::low` for the low-pass. The band-pass peaks at 0 dB whatever q, and the
low-pass rises by q at its cutoff. `process(in_l, in_r, out_l, out_r, n)` (out may be in); `envelope()` is the
follower's level, for a meter or to drive something else. Needs no heap.

**`Tape`**: saturation, wow and flutter, a high cut and hiss. `init(rate)`; `set(drive_db, wow, flutter,
cutoff_hz = 12000, hiss_db = -120)`: drive 0-24 dB into a tanh (a full-scale input comes out at full scale, so
quiet sounds come up by the drive); wow and flutter 0-1, the pitch wandering slowly (0.6 Hz, up to about 20 cents)
and quickly (6.3 Hz, up to about 15), both channels together as on one tape; the high cut 1-20 kHz; hiss -120 dB
(none) to -30. `process(in_l, in_r, out_l, out_r, n)` (out may be in). The sound comes out about 5 ms late.

**`PitchShifter`**: shifts live sound up to two octaves either way: two taps slide along a delay line at the new
pitch, and each fades out as it jumps back and the other fades in. `init(rate)`; `set(semitones, window_s =
0.05)`: semitones -24 to 24, fractions too; the window 0.02-0.1 s, longer for smoother low notes and chords,
shorter for tighter drums. `process(in_l, in_r, out_l, out_r, n, wet)` adds `wet` × the shifted signal: in place, a harmony
over the dry sound; into cleared buffers, the shifted sound alone. Its delay is between half the window and the
whole of it. It suits leads, harmonies and effects; for a sample, `StretchPlayer` sounds cleaner.

C: `enaga_flanger` (`enaga_flanger_memory`, `enaga_flanger_init`, `enaga_flanger_set`, `enaga_flanger_process`),
`enaga_phaser` (`enaga_phaser_init`, `enaga_phaser_set`, `enaga_phaser_process`; `ENAGA_PHASER_STAGES`, 12, the
most stages), `enaga_tremolo` (`enaga_tremolo_init`, `enaga_tremolo_set`, `enaga_tremolo_process`) and
`enaga_saturator` (`enaga_saturator_init`, `enaga_saturator_set`, `enaga_saturator_process`), `enaga_autowah`
(`enaga_autowah_init`, `enaga_autowah_set`, `enaga_autowah_process`; `ENAGA_SVF_BAND` or `ENAGA_SVF_LOW`),
`enaga_tape` (`enaga_tape_memory`, `enaga_tape_init`, `enaga_tape_set`, `enaga_tape_process`) and
`enaga_pitch_shifter` (`enaga_pitch_shifter_memory`, `enaga_pitch_shifter_init`, `enaga_pitch_shifter_set`,
`enaga_pitch_shifter_process`). The EQ's C form is
four `enaga_biquad_design` calls and two `enaga_biquad_cascade` calls a channel.

Each of these keeps its lines in one heap block; several delays or effects working together are staggered across
the caches by the heap ([The caches](#the-caches)).

**`Memory`**: the zeroed heap block behind these classes, freed with its owner; `allocate(floats)`. Use it for C
state of your own (an `enaga_delay_line` in a `*.ti.c` loop, say).

### Dynamics and the bitcrusher

`<enaga/dsp/dynamics.hpp>`. Each works in place on a left and a right buffer; pass `nullptr` for the right to work
in mono.

**`Compressor`**: feed-forward, with the channels linked (both get the same gain), peak detection and a soft knee.
The gain reduction moves in decibels, rising at the attack's rate and falling at the release's.

| Member | Does |
|---|---|
| `Compressor(rate = 48000)`, `init(rate)` | starts at -12 dB, 4:1, 5 ms attack, 100 ms release, a 6 dB knee, no makeup gain |
| `set(threshold_db, ratio, attack_tau, release_tau, knee_db = 6, makeup_db = 0)` | ratio 1 or more (20 or more is limiting); attack and release are time constants in seconds (63 % of the way; an envelope's times are to 99 %); `knee_db` is the knee's width around the threshold (0 hard); makeup gain is applied after |
| `process(left, right, n, key_l = nullptr, key_r = nullptr)` | in place; `right` and the key, when given, are buffers of their own (not `left`). Compresses by the signal's own level, or by a side chain `key_l` / `key_r` (`key_r` nullptr for a mono key): duck a pad under the kick by passing the kick as the key |
| `reduction_db()` | the gain reduction now, 0 or more, for a meter |
| `reset()` | no reduction |

**`Limiter`**: a look-ahead limiter. Each sample's peak sets the gain it needs, and that gain is reached smoothly
over the look-ahead before the peak gets there. No sample leaves above the ceiling, the gain moves without
clicking, and below the ceiling the signal passes exactly. It recovers with the release. The signal comes out
`latency()` samples late, so put it last, on the whole mix.

| Member | Does |
|---|---|
| `init(lookahead_s, rate)` | in `init()`, since its buffers come from the heap. A look-ahead of 1-5 ms is usual (longer is smoother and later), from 16 to 4096 samples. It starts at a 0 dB ceiling and a 0.1 s release |
| `set(ceiling_db, release_tau)` | the ceiling (-0.3 dB leaves room for later conversion) and the release's time constant in seconds |
| `process(left, right, n)` | limits a block in place; `right`, when given, is a buffer of its own |
| `latency()` | the delay in samples: the look-ahead, less one |
| `reduction_db()` | the most gain reduction in the last `process` call, 0 or more, for a meter |

**`MultibandCompressor`**: three bands split by fourth-order Linkwitz-Riley crossovers, each with its own
compressor (stereo linked), added back. With every band at ratio 1 the output has the input's level at every
frequency: the bands sum to an all-pass.

| Member | Does |
|---|---|
| `MultibandCompressor(rate = 48000)` | crossovers at 200 Hz and 2 kHz, each band's compressor as `Compressor`'s defaults |
| `set_crossovers(low_hz, high_hz)` | 20 Hz up to 0.4 of the rate, high above low |
| `set_band(band, threshold_db, ratio, attack_tau, release_tau, knee_db = 6, makeup_db = 0)` | `MultibandCompressor::low`, `mid` or `high`, as `Compressor::set` |
| `process(left, right, n)` | in place; `right` may be `nullptr` (mono) |
| `reduction_db(band)` | a band's gain reduction now, for a meter |

**`Bitcrusher`**: fewer bits and a lower sample rate, with no filtering, so it aliases; that is the sound.
`Bitcrusher(rate = 48000)`; `set(bits, rate_hz)` takes `bits` from 1 to 24 (2^bits levels across -1 to 1; fractions of a bit
sweep smoothly; 24 is as good as untouched) and `rate_hz` up to the sample rate (each sample taken is held until
the next). `process(left, right, n)` crushes a block.

C: `enaga_compressor` (`enaga_compressor_init`, `enaga_compressor_set`, `enaga_compressor_process`),
`enaga_multiband` (`enaga_multiband_init`, `enaga_multiband_set_crossovers`, `enaga_multiband_process`; its
`band[3]` are `enaga_compressor`s),
`enaga_limiter` (`enaga_limiter_memory`, `enaga_limiter_init`, `enaga_limiter_set`, `enaga_limiter_latency`,
`enaga_limiter_process`) and `enaga_crusher` (`enaga_crusher_init`, `enaga_crusher_set`,
`enaga_crusher_process`).

### FFT: `Fft`

`<enaga/dsp/fft.hpp>`. A real FFT of a power-of-two size from 16 to 4096, and its inverse: for a spectrum
analyser, a tuner, or work in the frequency domain. Bin k is k × rate / size Hz.

| Member | Does |
|---|---|
| `init(size)` | in `init()`, since its tables come from the heap; `false` if the size isn't a power of two from 16 to 4096 |
| `forward(in, out)` | `size` samples to their spectrum, unscaled. `out[0]` is bin 0 (DC) and `out[1]` bin size / 2, both real; then `out[2k]` and `out[2k + 1]` are bin k's real and imaginary parts, k from 1 to size / 2 - 1. Out may be in |
| `inverse(in, out)` | a spectrum laid out the same way back to samples: `inverse(forward(x))` gives `x`. Out may be in |
| `Fft::magnitudes(spectrum, out, size)` | the size / 2 + 1 magnitudes, bins 0 to size / 2. A sine of amplitude a gives a × size / 2 at its bin, a × size / 4 through a Hann window |
| `Fft::hann(w, n)` | a periodic Hann window, w[i] = sin²(π i / n); frames overlapped by half add to 1 |
| `size()` | the size |
| C: `enaga_fft` (`enaga_fft_memory`, `enaga_fft_init`, `enaga_fft_forward`, `enaga_fft_inverse`, `enaga_fft_magnitudes`), `enaga_hann_window`; `ENAGA_FFT_MIN`, `ENAGA_FFT_MAX` | the same |

```cpp
// A spectrum of the last 1024 samples, for a display: windowed, transformed, its magnitudes.
for (int i = 0; i < 1024; i++) frame_[i] = window_[i] * recent_[i];   // window_ from Fft::hann, once
fft_.forward(frame_, spectrum_);
enaga::dsp::Fft::magnitudes(spectrum_, levels_, 1024);                // levels_[k]: k x 46.9 Hz
```

A 1024-point transform takes about 21,000 cycles, 4 % of a block: run it once every few blocks rather than in every
one, or in `update` for a display.

### What fits in a block

A block is 64 frames, 1.33 ms: **496,000 cycles** at 372 MHz. `enaga::audio_load()` gives the share an app's
`audio` took, and Enaga itself takes about 3 %. The figures below were measured on a unit (benchmark B1 and B3,
`docs/benchmark-plan.md`, unit sessions 20 and 21, Enaga 0.6.0; the second set of effects and `Fft` in session 28).

**Library functions,** cycles a call for one 64-frame block, the code and data already in the cache. In a real
app the caches are colder and effects that walk delay lines cost more (the reverb took 18,451 in the workload
below). The last column is what the same loop costs built by GCC, which is what your own loops in `.cpp` files
get:

| Block function | cl6x (the library) | Of the block | The same loop built by GCC |
|---|---:|---:|---:|
| `enaga_mix` (64 samples) | 161 | under 0.1 % | 386 |
| `Biquad::process`, one channel | 640 | 0.1 % | 1,507 |
| two biquads in series (`enaga_biquad_cascade`) | 674 | 0.1 % | 2,629 |
| `Svf::process`, one channel | 1,394 | 0.3 % | 1,443 |
| `OnePole::process` | 810 | 0.2 % | 859 |
| `Fir`, 16 taps / 128 taps | 1,090 / 6,467 |  | 2,911 / 17,500 |
| `Oscillator` saw / sine / wavetable, added | 488 / 658 / 292 |  | 2,247 / 5,036 / 1,191 |
| `Envelope::render` | 326 | under 0.1 % | 343 |
| `SamplePlayer::render_add`, a stereo sample at a pitch (a voice) | 2,019 | 0.4 % | 7,274 |
| `DelayLine::read` with linear interpolation | 361 | under 0.1 % | 1,210 |
| `StereoDelay` | 4,433 | 0.9 % | 7,903 |
| `Chorus`, stereo | 4,628 | 0.9 % | 15,088 |
| `Reverb`, stereo | 14,455 | 2.9 % | 31,927 |
| `Compressor`, stereo | 3,913 | 0.8 % | 17,699 |
| `Eq`, stereo (four bands) | 2,906 | 0.6 % | 10,809 |
| `Flanger`, stereo | 5,217 | 1.1 % | 15,735 |
| `Phaser`, stereo, 4 / 8 stages | 5,734 / 7,682 | 1.2 % / 1.5 % | 9,552 / 16,332 |
| `Tremolo`, stereo | 1,422 | 0.3 % | 14,431 |
| `Saturator`, stereo | 4,285 | 0.9 % | 23,737 |
| `AutoWah`, stereo | 3,711 | 0.7 % | 7,647 |
| `Tape`, stereo | 7,961 | 1.6 % | 39,369 |
| `PitchShifter`, stereo | 6,983 | 1.4 % | 16,949 |
| `MultibandCompressor`, stereo | 19,007 | 3.8 % | 78,177 |
| `Fft`, 256 / 1024 points forward | 5,423 / 20,893 | 1.1 % / 4.2 % | 20,300 / 92,761 |
| `StretchPlayer`, mono, a block / a block that starts a grain | 5,095 / 32,626 | 1.0 % / 6.6 % | 22,738 / 119,267 |
| `Limiter`, stereo | 6,331 | 1.3 % | 16,138 |
| `Bitcrusher`, stereo | 567 | 0.1 % | 5,891 |
| `enaga_tanh_buffer` (saturation) | 1,788 | 0.4 % | 11,380 |
| `Resampler`, 64 outputs of one channel | 12,818 | 2.6 % | 32,917 |
| `enaga_float_to_int16` | 305 | under 0.1 % | 2,570 |

- **The library is always cl6x's build**, whether or not you have cl6x installed. Its block functions are the
  fast path for every app.
- **Your own loops built by GCC run 2 to 10 times slower** than the same loop built by cl6x. GCC 13 pipelines no
  loop that multiplies floats. For an app's own heavy DSP, either build it from library block functions, or write it
  in a `*.ti.c` file and install cl6x ("Writing inner loops for cl6x"). Without cl6x, `*.ti.c` files build with GCC
  and work, at GCC's speed.
- **The `Resampler` is for converting a sample when it's loaded.** Each output takes 128 multiply-adds, so a stereo
  44.1 kHz stream through it in `audio` costs about 26,000 cycles a block (5 %). To play a sample at another rate
  in `audio`, use `SamplePlayer`'s interpolation: about 1,500 cycles a block in stereo. For a long file from the
  card, `wav::StreamPlayer` does the same on the frames as they come: about 0.8 % of the block for stereo,
  reading and converting included.

**Per-sample calls in a GCC loop,** cycles for 64 of them: `enaga_sin` 4,929, `enaga_tanh` 12,039,
`enaga_biquad_step` 871, `enaga_envelope_step` 1,368, a float division 1,330. The C library's `std::sin`,
`std::exp` and `std::pow` take 14,033, 17,545 and 48,527: use Enaga's math functions ("Math").

**A whole app the size of the stock SmplTrek engine,** built from the library (`tests/apps/capacity`):
- tracks of looping int16 stereo sample voices;
- a peaking EQ on each channel of every track and of 5 more stereo channels;
- a chorus insert on one track, and a reverb send;
- a compressor and a limiter on the master;
- a 44.1 kHz stereo file through two `Resampler`s;
- the mix converted to int16 for recording.

| Tracks x voices a track | Cycles a block | Of the block |
|---|---:|---:|
| 4 x 4 | 152,247 | 31 % |
| 10 x 0 | 129,958 | 26 % |
| 10 x 4 | 239,005 | 48 % |
| 10 x 8 | 345,000 | 70 % |
| 16 x 4 | 327,167 | 66 % |
| 10 x 12 | 446,945 | 90 % |
| 16 x 8 | over the budget | |

- **A voice costs about 2,500 cycles** in the app, so 10 tracks of 4 voices leaves half the block for an app's own
  sound.
- **The same app with every part built by GCC** (no prebuilt library) takes 79 % at 4 x 4.
- **At 10 x 4, by part:** voices 108,387, the file player 51,778 (mostly the resampler), the EQ 24,611, the reverb
  18,451, mixing 15,012, the master 12,679, the chorus 5,754, recording 2,332.

**Around the audio:**
- **Card streams:** 16 playing at once; 8 playing beside 8 16-bit or 4 24-bit stereo recordings; fewer when
  `audio` takes most of the block ("Streams").
- **USB audio:** Multitrack recording on a computer adds about 3 % of the block; four pads held, about 0.2 %.

### The caches

The processor reads DDR through two data caches, and an app's buffers decide how well they work:

| Cache | Size | Ways | Line | Notes |
|---|---|---|---|---|
| L1D | 32 KiB | 2 | 64 bytes | allocates on a read only: a write that misses goes on to L2 through a write buffer |
| L2 | 256 KiB | 4 | 128 bytes | allocates on a read or a write; one way is 64 KiB |
| L1P (code) | 32 KiB | 1 | 32 bytes | |

**The rule: buffers worked on together must not sit a multiple of 64 KiB apart.** Two addresses 64 KiB apart (or
128, 192, ...) fall in the same L2 set, which holds only four lines. A reverb that writes eight delay lines on every
sample, each 64 KiB from the next, evicts a line with every write: one app's reverb cost about 40 points of load on
a unit this way, against 4 to 5 on the emulator, until its lines were moved 1,056 frames further on each. The same
goes for L1D at 16 KiB (one way of it), at a lower price.

- **The heap staggers large blocks for you.** Each allocation of 16 KiB or more (`new`, `malloc`, the DSP
  library's buffers) starts 1,920 bytes (15 L2 lines) further on than it would, so blocks allocated one after
  another start in different sets. The gap stays free for smaller allocations.
- **Within one block it's up to you.** Rings carved out of one allocation at power-of-two offsets line up again:
  allocate each on its own, or offset each by an odd number of 128-byte lines (1,056 floats is 33 lines).
- **Code has a cache too (L1P).** Code run in sequence costs nothing extra, even past 32 KiB. A call into a function
  L1P no longer holds costs about 17 cycles, and about 310 if L2 doesn't hold it either (unit sessions 24 to 26).
  So keep an audio path's code together: a few larger functions called in turn, rather than calls spread over a lot
  of code each block.
- Enaga's `Reverb` and `StereoDelay` stay well inside the budget below (measured with the synth example: about
  0.1 L2 misses an audio frame each).

**Counting the misses.** The emulator's cache model counts the misses the unit would have, by function, without
a unit: `tools/emulate.py my-app --cache 1000000000` starts counting at a billion cycles (after start-up) and
prints, per audio frame, the L2 and L1D misses of the functions with the most (also in `build/emulate/cache.txt`;
in Python, `Emulation.cache_start()` and `cache_counts()`). As a budget, keep the whole firmware and app under
**2 L2 misses an audio frame**; Enaga with the synth example is at about 0.45. The emulator charges no cycles for a
miss (the unit's costs aren't measured), so its load figures don't change: read the counts, not the load. Many L1D
store misses are normal (L1D doesn't allocate on a write); L1D load misses and L2 misses are the ones to watch.

### Writing inner loops for cl6x

Files named `*.ti.c` in an app's folder are built by TI's cl6x when it is installed (GCC otherwise, which must also
compile them). They are C and export plain C functions, since C++ objects don't mix between the compilers; they
can include `<enaga/dsp.h>` and work on a class's `state_`. cl6x pipelines only loops without branches inside:
write `cond ? a : b` rather than `if`, and use the library's math, which never divides.

Don't compare floats by their bits through `memcpy` in a `*.ti.c` loop: cl6x 8.5.0 at `-O3` has been seen to reuse
one pass's temporary for the next, so a loop counting `bits(a[i]) != bits(b[i])` counted half of 1,024 equal pairs
as different.

`build_app.py --loops` reports, for each loop of the `*.ti.c` files, whether cl6x software-pipelined it, at what
initiation interval (cycles between iterations: lower is faster) and how many iterations overlap, or why not:

```
dsp/mix.ti.c:7: pipelined, ii 1 (10 iterations at once)
dsp/mix.ti.c:11: not pipelined: Loop contains a call; Loop contains non-pipelinable instructions
```

The assembly with cl6x's full notes stays in the build folder's `asm/`.

### When GCC crashes

GCC 13.3 for tic6x can stop with an internal compiler error on a large function with many loops, at the `-O2
-funroll-loops` apps are built with: "in priority, at haifa-sched.cc:1597", or, after small edits,
"in reorg_emit_nops" or "in emit_nop_after". It is a bug in GCC's C6x scheduling, not in the code. Build that one
function at `-O1`, which leaves the rest of the file as it was:

```cpp
__attribute__((optimize("O1")))       // tic6x GCC 13.3 crashes on this function at -O2 -funroll-loops
void build_factory_patterns(Project &project) { ... }
```

`optimize("no-unroll-loops")` is enough for some functions but not all, and `optimize("no-schedule-insns2")` has
no effect as an attribute. Keep it to code outside the audio path, such as set-up or loading, where the slower
code costs nothing.

## Testing on a PC

An app's sound code can be tested on a PC, quickly and with a debugger, before it goes near a unit.
`tools/host_test.py` builds each `tests/*.cpp` in an app's folder as a program of its own, with its own `main`,
using the PC's g++ and gcc. Each is built together with the app's sources, the DSP library and a stand-in for
Enaga's host table (`runtime/host/host.cpp`), and then run. `<enaga/testing.hpp>`, as `enaga::testing::`, has what
tests need. `examples/sampler/tests/engine.cpp` is a worked example.

```
python3 -B tools/host_test.py ~/my-app               # every tests/*.cpp; output in ~/my-app/build/host-test/
python3 -B tools/host_test.py ~/my-app engine        # only tests/engine.cpp
python3 -B tools/host_test.py ~/my-app --sanitize    # with AddressSanitizer and UBSan
```

```cpp
#include <enaga/testing.hpp>
#include "../engine.hpp"
using namespace enaga::testing;

int main() {
    Checks t;
    Engine engine;
    Buffer out = render(frames(1.0), [&](float *left, float *right, int n) { engine.render(left, right, n); });
    t.below("never clips", peak(out), 1.0);
    t.near("plays at 440 Hz", frequency(channel(out, 0)), 440, 1);
    write_wav(output("engine.wav"), out);                // to listen to
    return t.finish();
}
```

**Building and running.**
- Every `*.cpp` and `*.c` in the app's folder is compiled in, `*.ti.c` included (by gcc), so tests can call any of
  the app's code. Its `ENAGA_APP` entry is there too, but nothing calls it.
- Keep the sound apart from the screen and controls (an engine with a `render`, as the synth and the sampler
  have) and the tests can drive it directly.
- Each test runs in the build folder.
- The tool's exit status is 0 if every test passed, 1 if any failed (non-zero from `main`, as `finish()` returns
  it, or a crash), and 2 if one did not build. A crash is reported with its signal; `--sanitize` usually says
  where.
- `CC` and `CXX` choose other compilers (clang, say).

**Same samples.** The DSP library and the fast math in `enaga::dsp` give the same samples on the PC as on Enaga.
`<cmath>`'s functions are the PC's own, and can differ from Enaga's libm in the last bits. A PC also differs from
the C674x elsewhere: pointers are 64-bit, and a misaligned access works. The emulator (see the README) runs the
real thing.

**Signals.** All are `Buffer` (`std::vector<float>`) at `rate` (48 kHz). Mono unless stated; stereo is interleaved.
- `silence(frames)`.
- `sine(hz, frames, amplitude, phase)`.
- `impulse(frames, at, height)`.
- `noise(frames, amplitude, seed)`: white, the same for the same seed.
- `frames(seconds)` converts seconds to frames.

**Running code in blocks, as `audio()` does.**
- `render(frames, f, block = 64)` calls `f(left, right, n)` a block at a time, clearing the buffers before each,
  and returns interleaved stereo. Use it for an engine's render or `render_add`.
- `process(in, f, block = 64)` runs `f(buffer, n)` on a copy of `in` in place, a block at a time, for a mono
  effect.
- `channel(stereo, 0 or 1)` takes one channel out, and `interleave(left, right)` puts two together.
- `slice(buffer, from, to)` gives frames `from` to `to`, `to` excluded.

**Measurements.**
- `peak` and `rms`.
- `mean`, which is the DC offset.
- `db(ratio)` turns an amplitude ratio into decibels.
- `frequency(mono)`: a steady tone's frequency, from its zero crossings.
- `first_above(buffer, threshold)`: the first frame at or above the threshold, or -1. Use it for when a sound
  starts or an echo arrives.
- `gain_at(hz, f)`: a mono process's gain at a frequency (a sine through `process`, compared by RMS), for a
  filter's response.

**`Checks`.** Each failure prints a line as it happens. `finish()` prints the count and returns the exit status,
so return it from `main`. Each check returns whether it passed.
- `check(what, ok)`.
- `near(what, got, want, tolerance)`.
- `below(what, got, limit)` and `above(what, got, limit)`.
- `same(what, a, b)`: bit for bit (blocks of any size, a C loop against the class, a refactor).
- `failed()` counts the failures.

**Files.**
- `input(name)` is a file in the app's `tests/` folder (a WAV to feed in). `output(name)` is one in the build
  folder. The tool passes the two folders as `ENAGA_TEST_INPUT` and `ENAGA_TEST_OUTPUT`; without them, both are
  the current folder.
- `write_wav(path, samples, channels = 2, rate)` writes 32-bit float.
- `read_wav(path, samples, channels, rate)` reads any format Enaga reads, as float, interleaved if stereo.

**The stand-in host.** What `enaga::host()` reaches in a test:
- `enaga::log` prints the line and keeps it: `logged()`.
- MIDI sent is kept: `midi_sent()`, each message's bytes.
- **USB outputs.** None at first, as when no computer records Multitrack: `enaga::usb::outputs()` is 0 and sends
  are dropped. `set_usb_outputs(ENAGA_USB_OUTPUTS)` is a computer recording it: `outputs()` answers 8, and what the
  app sends is kept. `usb_sent(out)` gives Out `out` (1-8) as interleaved stereo, the block under way included.
  - As on Enaga, the sends to an Out in one block add up and an Out nothing is sent to is silent, so the host needs
    to know where each block ends. `render()` tells it after each block. A test that calls the app's `audio()`
    itself calls `end_usb_block()` after each call.
  - Each block ended adds its frames to every Out, silence where nothing was sent, so the Outs line up with each
    other and with what `render()` returns.
  - Not clipped, where Enaga clips at ±1.0, so `peak()` shows what would clip.
- `clear_host()` forgets the log, the MIDI and the USB Outs.
- `set_ms(ms)` sets what `enaga::ms()` returns.
- `run_clock(bpm, from_tick)` runs the clock, and each `enaga::clock::ticks` call takes the next block's ticks (call
  it once per block, as `audio()` does). `stop_clock()` stops it. The app's own `enaga::clock::start`, `stop`,
  `continue_`, `locate` and `set_tempo` work as with the INTERNAL source. `place_tick(tick, frame)` puts a tick at
  frame 0-63 of the next block instead: the next `ticks` call returns the ticks placed since the last.
- `enaga::fatal` prints the reason and ends the test with exit status 3.
- **The card.** None at first: the file and stream services answer `ENAGA_FILE_NO_CARD`. `insert_card()` puts in an
  empty one, in memory, and `card_file(path, bytes)` puts a file on it (inserting it). The app's calls then work as
  on Enaga: names without regard to case, writes only in the data folder (`/ENAGA/DATA/TEST`), `/SAMPLES` and
  `/RECORD`, `ENAGA_FILES_OPEN` handles. `card_contents(path)` gives what is there (`std::nullopt` when nothing),
  `card_paths()` every file. `remove_card()` takes it out (open handles die; the files come back with
  `insert_card()`), `erase_card()` empties it.
- **Asynchronous requests** (`read`, `write`, `load`, `list`, so also `wav::Loader`) wait until the test says:
  `run_files(max)` completes up to `max` in the order made, calling their callbacks (requests those make run too),
  and returns how many ran; `pending_files()` counts the waiting. A handle closed first gives
  `ENAGA_FILE_CANCELLED`. So a test can check what the app does while a load is under way, and after.
- **Failures:** `fail_card(error)` makes every call and request fail with that error (`ENAGA_FILE_CARD_ERROR`,
  `ENAGA_FILE_FULL`, ...), and streams report it as their state, until `fail_card(0)`. Streams move bytes at once;
  `starve_streams(true)` makes every read and write move nothing and count an underrun, as a ring run dry or full.
- **Space:** `files::space` gives a 32 GiB card less its files (each rounded up to a KiB), 0 free while
  `fail_card(ENAGA_FILE_FULL)`; `card_size(total_kib)` and `card_free(free_kib)` set it (`card_free(-1)` goes back to
  counting the files), and `card_counting(true)` makes it answer `ENAGA_FILE_BUSY`.
- The lights, speaker, input and menu do nothing.
- Text draws nothing, though `draw()` can run and its other pixels can be read.

## The C interface

`<enaga/abi.h>` is the boundary under the C++ layer: plain C, since C++ ABIs are not stable across compilers. A C
app defines `const enaga_app_t *enaga_app_main(void)` (what `ENAGA_APP` writes) returning its callback table; the
runtime calls it after the static constructors.

Its types: the enums `enaga_key`, `enaga_led`, `enaga_device`, `enaga_input_source`, `enaga_input_level`,
`enaga_midi_port`, `enaga_sysex_flags` (`ENAGA_SYSEX_START`, `ENAGA_SYSEX_END`, `ENAGA_SYSEX_CUT`), `enaga_clock_source`,
`enaga_clock_command` (`ENAGA_CLOCK_START`, `ENAGA_CLOCK_STOP`, `ENAGA_CLOCK_CONTINUE`, `ENAGA_CLOCK_LOCATE`,
`ENAGA_CLOCK_TEMPO`: BPM x 100), `enaga_transport`, the structs `enaga_clock_state_t` and `enaga_clock_tick_t`
(tags `enaga_clock_state`, `enaga_clock_tick`),
`enaga_event_type`, `enaga_file_error`,
`enaga_file_mode` and `enaga_stream_state`, and the structs `enaga_app_t`, `enaga_host_t`, `enaga_event_t`,
`enaga_package_header_t`, `enaga_file_info_t` and `enaga_stream_status_t` (also by their tags, `struct
enaga_app`, `enaga_host`, `enaga_event`, `enaga_package_header`, `enaga_file_info`, `enaga_stream_status`).

**`enaga_app_t`** (the app's table): `abi_version` (`ENAGA_ABI_VERSION`), `size` (`sizeof(enaga_app_t)`), `name`,
`context` (passed to every callback), then `init` (0 on success), `update`, `draw` (the canvas as
`uint8_t *`), `stop`, `event`, `audio` and `midi_sysex` (port, data, bytes, `enaga_sysex_flags`; called only if
`size` covers it); any may be 0.

**`enaga_event_t`** (to `event`): `type`, `id`, `value`, `ms` (when it happened: as `enaga::event_ms()` says).

| `type` | `id` | `value` |
|---|---|---|
| `ENAGA_EVENT_KEY` | `enaga_key` | 1 down, 0 up |
| `ENAGA_EVENT_ENCODER` | 0-3 A-D, 4 VALUE | signed detents |
| `ENAGA_EVENT_PAD` | pad 0-14 | raw reading, 0-16383 |
| `ENAGA_EVENT_PAD_PRESS` | pad | velocity 1-127 |
| `ENAGA_EVENT_PAD_RELEASE` | pad | 0 |
| `ENAGA_EVENT_CARD` | 0 | 1 inserted and mounted, 0 removed, or a negative `enaga_file_error` |
| `ENAGA_EVENT_PAD_PRESSURE` | pad | pressure 0-127 |
| `ENAGA_EVENT_MIDI` | `enaga_midi_port` | status \| data1 << 8 \| data2 << 16 |
| `ENAGA_EVENT_TRANSPORT` | `enaga_transport` | the position in ticks |

**`enaga_host_t`** (Enaga's table, `enaga::host()` in C++; valid until the app is unloaded): `abi_version`,
`size`, `heap` and `heap_size` (the app's heap region, which the runtime manages), `sample_rate`, `block_frames`,
and the functions the C++ layer wraps:

| Host function | C++ |
|---|---|
| `log`, `ms`, `fatal`, `audio_load`, `audio_load_peak` | `enaga::log`, `ms`, `fatal`, `audio_load`, `audio_load_peak` |
| `audio_load_average`, `audio_load_max`, `audio_overruns` | `enaga::audio_load_average`, `audio_load_max`, `audio_overruns` |
| `text(canvas, x, y, text, grey)`, `text_scaled(canvas, x, y, text, grey, scale)` | `Canvas::text` |
| `led(led, red, green, blue)` | `pad_led`, `step_led`, `button_led`, `vol_led`, `mic_led`, `value_led` |
| `file_open`, `file_close`, `file_size`, `file_seek`, `file_read`, `file_write` | `files::File` |
| `file_info`, `file_remove`, `file_rename`, `file_make_folder`, `file_read_all`, `file_save`, `file_data_folder` | `files::info`, `remove`, `rename`, `make_folder`, `read_all`, `save`, `data_folder` |
| `card_space(free_kib, total_kib)` (Enaga 1.1) | `files::space` |
| `file_load`, `file_list` | `files::load`, `list` |
| `stream_open`, `stream_create`, `stream_read`, `stream_write`, `stream_status`, `stream_close`, `stream_seek` (Enaga 1.1) | `files::Stream` |
| `open_menu`, `set_busy`, `speaker`, `headphones`, `device`, `input`, `input_gain(half_db)`, `frame_rate(fps)`, `battery` | `enaga::system::` the same names |
| `midi_send(ports, data, bytes)` (0 queued, -1 no room), `midi_channel` | `enaga::midi::send` and the helpers, `channel` |
| `clock_control(command, value)`, `clock_state`, `clock_ticks(ticks, max)` | `enaga::clock::` control, `state`, `ticks` |
| `usb_send(out, stereo, frames)`, `usb_outputs` | `enaga::usb::send`, `outputs` |
| `worker_start(job, user)` (0, or -1 while a job runs), `worker_yield`, `worker_running` | `enaga::worker::start`, `yield`, `running` |
| `copy_start(dst, src, bytes)` (a copy number, -1 refused, -2 `ENAGA_COPIES` waiting), `copy_done(copy)` | `enaga::copy::start`, `done` |

**The package** on the card is an `enaga_package_header_t` (64 bytes: `magic` `ENAGA_PACKAGE_MAGIC`,
`header_size`, `abi_version`, `load_address`, `load_size`, `bss_size`, `entry_offset`, `crc32`, `app_version`,
`flags`, `name[ENAGA_NAME_BYTES]`) followed by the image, linked at `ENAGA_APP_BASE`; `tools/build_app.py` writes
it. With `ENAGA_PACKAGE_ICON` in `flags`, `ENAGA_ICON_BYTES` (128) of icon follow the image: `ENAGA_ICON_SIZE` x `ENAGA_ICON_SIZE` (16 x 16) greys, row by
row, two pixels a byte with the left one in the high nibble. The entry point is an `enaga_entry_t`, `const enaga_app_t *(const enaga_host_t *)`, in the runtime.

**Memory**: the app's image starts at `ENAGA_APP_BASE` (0xC0400000) and its heap runs from the end of the image to
`ENAGA_APP_LIMIT` (0xC8000000), about 124 MiB in all.

**The DSP library in C** (`<enaga/dsp.h>`): each class above is a state struct and functions named after it.

| C++ | C state | C functions |
|---|---|---|
| `Oscillator` | `enaga_oscillator` | `enaga_oscillator_add`, `enaga_oscillator_sync_add`, `enaga_oscillator_advance`, `enaga_oscillator_phase`, `enaga_oscillator_reset`, `enaga_wavetable_add`, `enaga_wavetable_morph_add`; waves `ENAGA_WAVE_SAW`, `ENAGA_WAVE_PULSE`, `ENAGA_WAVE_TRIANGLE`, `ENAGA_WAVE_SINE`, `ENAGA_WAVE_SQUARE` |
| `Svf` | `enaga_svf`, `enaga_svf_coefficients` | `enaga_svf_step`, `enaga_svf_process`, `enaga_svf_cascade`, `enaga_svf_coefficients_buffer`; outputs `ENAGA_SVF_LOW`, `ENAGA_SVF_BAND`, `ENAGA_SVF_HIGH` |
| `OnePole` | `enaga_one_pole` | `enaga_one_pole_coefficient`, `enaga_one_pole_step`, `enaga_one_pole_process` |
| `Biquad` | `enaga_biquad`, `enaga_biquad_coefficients` | `enaga_biquad_design`, `enaga_biquad_step`, `enaga_biquad_process`, `enaga_biquad_cascade`; types `ENAGA_BIQUAD_LOW_PASS`, `ENAGA_BIQUAD_HIGH_PASS`, `ENAGA_BIQUAD_BAND_PASS`, `ENAGA_BIQUAD_NOTCH`, `ENAGA_BIQUAD_ALL_PASS`, `ENAGA_BIQUAD_PEAK`, `ENAGA_BIQUAD_LOW_SHELF`, `ENAGA_BIQUAD_HIGH_SHELF` |
| `Fir` | `enaga_fir` | `enaga_fir_init`, `enaga_fir_memory` (history floats), `enaga_fir_process`; `ENAGA_FIR_CHUNK` |
| `DelayLine` | `enaga_delay_line` | `enaga_delay_size`, `enaga_delay_init`, `enaga_delay_capacity`, `enaga_delay_write`, `enaga_delay_tap`, `enaga_delay_tap_linear`, `enaga_delay_read`, `enaga_delay_write_block`, `enaga_delay_read_linear` |
| `StereoDelay` | `enaga_stereo_delay` | `enaga_stereo_delay_memory`, `enaga_stereo_delay_init`, `enaga_stereo_delay_set`, `enaga_stereo_delay_process` |
| `Chorus` | `enaga_chorus` | `enaga_chorus_memory`, `enaga_chorus_init`, `enaga_chorus_set`, `enaga_chorus_process`, `enaga_chorus_feed` |
| `Reverb` | `enaga_reverb` | `enaga_reverb_memory`, `enaga_reverb_init`, `enaga_reverb_set`, `enaga_reverb_process`; `ENAGA_REVERB_LINES`, `ENAGA_REVERB_DIFFUSERS` |
| `Envelope` | `enaga_envelope`, `enaga_envelope_shape` | `enaga_envelope_step`, `enaga_envelope_render`; stages `ENAGA_ENV_IDLE`, `ENAGA_ENV_ATTACK`, `ENAGA_ENV_HOLD`, `ENAGA_ENV_DECAY`, `ENAGA_ENV_SUSTAIN`, `ENAGA_ENV_RELEASE`; `ENAGA_ENV_ATTACK_TARGET` |
| `Random` | a `uint32_t` | `enaga_xorshift`, `enaga_bipolar`, `enaga_unipolar`, `enaga_noise_add` |

The `_memory` functions give the floats of zeroed memory the `_init` functions need; the caller provides it.
`math.h` also has `enaga_float_bits` and `enaga_bits_float` (a float's bits and back).

## Language and runtime

- **C++20** with `-fno-exceptions -fno-rtti`, and C11. The freestanding standard library: `<array>`,
  `<algorithm>`, `<span>`, `<optional>`, `<variant>`, `<type_traits>`, `<bit>`, `<atomic>`, `<numbers>`,
  `<cstdint>` and the like. No allocating containers (`std::vector`, `std::string`), no iostreams.
- **`<atomic>`: up to 32 bits.** `fetch_add` and the other read-modify-writes, `exchange` and `compare_exchange`
  work on 8-, 16- and 32-bit types (and the older `__sync_*` built-ins), atomic against the audio interrupt: GCC
  puts a 32-bit load, change and store in branch delay slots, where the C674x takes no interrupt, and the runtime
  does the narrower ones as a 32-bit compare-exchange of the word holding them. Loads and stores work at any size.
  64-bit read-modify-write still fails to link (`__atomic_fetch_add_8`, ...). The toolchains of v0.4.0 and
  earlier miscompiled `compare_exchange` (a loop around it could spin forever), and the runtime had no 8- or 16-bit
  read-modify-write: rebuild with the new toolchain and SDK.
- **Memory:** `new`, `delete`, `malloc` and `free` work on the app's heap (everything above the image, about
  124 MiB). Running out in `new` calls `fatal("out of memory")`; `new (std::nothrow)` (from `<new>`) and `malloc`
  return `nullptr` instead.
- **Strings:** there is no C library and no `<string.h>`. `<enaga/string.h>` declares what the runtime provides:
  `memcpy`, `memmove`, `memset`, `memcmp`, `strlen`, `strcmp`, `strncmp`, `strchr` and `strrchr`. The rest of
  libc is not there (a call to it fails at link time as an undefined reference). `enaga::ui::Line` formats numbers
  without printf.
- **64-bit integers** work, division included: the C674x divides in software, and the runtime has its own
  64-bit division (`__c6xabi_divlli` and the like) because libgcc's would pull in the C++ unwinder, which an app
  cannot link. If a link fails with `undefined reference to __exidx_start`, some other libgcc helper has done
  the same; report it.
- **Math:** `<cmath>` and `<math.h>` give the standard float functions, within 1 ulp; no double functions
  ("Math" under the DSP library). The DSP library's own math is faster, for audio code.
- **Stack:** a function's frame is limited to 16 KiB, and VLAs and `alloca` are refused at build time (Enaga's
  interrupt entry uses the 16 KiB below the stack pointer). Put large arrays in statics or on the heap.
- **Static constructors** run before the app object is made; **destructors never run**.
- **Alignment:** a misaligned 32-bit access does not fault; it silently uses the aligned address below, and a
  misaligned store overwrites the word below. Read and write packed data (file formats, SysEx) with
  `<enaga/bytes.hpp>`, which goes byte by byte: `load_le16`, `load_le32`, `load_be16`, `load_be32`, `store_le16`,
  `store_le32`, `store_be16`, `store_be32` in `enaga::bytes`, each taking any address (`le` little-endian, the
  processor's and WAV's order; `be` big-endian, as in standard MIDI files).
- **Null pointers:** reading address 0 does not fault; it returns garbage. Writes to wild pointers can corrupt
  Enaga: there is no memory protection (the C6748 has no MMU), only recovery by the watchdog and the exception
  handler.
- **Pointer checks:** `build_app.py --checks` builds the app's own `.cpp` and `.c` files (not `*.ti.c` under
  cl6x, the runtime or the DSP library) with a check before every pointer they dereference
  (`-fsanitize=null,alignment`). A null pointer, or one misaligned for its type, stops the app as `fatal` does,
  the reason naming the line: `NULL POINTER synth.cpp:120`, `MISALIGNED wav.cpp:88`. The code is larger and
  slower, so it is for finding a fault, not for release.

## Compatibility

From Enaga 1.0, `ENAGA_ABI_VERSION` stays 1 for every 1.x release, and Enaga only adds to what an app can use.
`docs/migrating-to-1.0.md` lists what changed for apps written for 0.6.

- **Apps keep running.** An app built with any 1.x SDK runs on that release of Enaga and every later 1.x. One built
  with a newer SDK than the unit's Enaga refuses to start with `NEEDS NEWER ENAGA` rather than misbehave.
- **Code keeps building.** Within 1.x no public name in `include/enaga/` is removed, renamed or given a different
  meaning. Anything that has to go is marked as going first, in the headers and the release notes, and stays
  until 2.0.
- **Structures may grow at their end.** A later release may add fields after the last one of a public structure
  (`enaga_envelope_shape`, `enaga_sample`, `ui::Param`...). Fill structures by field name, `{.attack = 0.01f}`,
  or with their `make()` functions, never by position: when a structure inside another grows, the values after it
  in a positional list land on the wrong fields.
- **Fixed for all of 1.x:** 48 kHz, blocks of 64 frames, the 128 x 128 screen of 16 greys, and the app's load
  address (`ENAGA_APP_BASE`).
- **Limits only go up:** `ENAGA_FILES_OPEN` (16), `ENAGA_STREAMS` (16), `ENAGA_COPIES` (8), `ENAGA_SYSEX_CHUNK`
  (256), `Settings`' 64 keys and 63-byte values, and the toolkit's sizes (`TextEntry::max_chars`,
  `Grid::max_cells`, `FileBrowser::max_entries` and `name_bytes`). An app that stays within today's will always
  fit; one that sizes its own buffers by these constants, by name, follows them. `PadMap::pads`, `line_chars` and
  `Line::capacity` follow the panel and screen, so they are fixed.
- **Sound may improve.** A library function may become faster or more accurate in a later release (as the envelope's
  render did in 0.6.0); its parameters keep their meaning, but its output is not promised bit for bit.

