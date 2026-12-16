# Before the 1.0 freeze: what two apps found

Two apps built on Enaga by developers, an eight-track groovebox and an eight-track glitch sampler, keep notes on
what they found missing, awkward, slow or undocumented. This page sorts those notes (read 2026-12-15, at main
662f676) for the freeze. The groovebox is pinned to 0.6.0, the sampler to 0.6.0 with some later main; several of
their notes are fixed since, listed at the end.

The freeze fixes what exists: the binary interface (`abi.h`) and, if promised, the C++ SDK's names and meanings.
Anything new can still be added in 1.x. So the question for each finding is whether it needs an existing thing to
change. Very few do.

## Decided (2026-12-15)

- The interface stays number 1; nothing in it changes layout.
- 1.0 promises both the binary interface and the C++ SDK: nothing removed, renamed or changed in meaning within
  1.x without being marked as going first (api.md, "Compatibility").
- Structures may grow at their end; apps fill them by field name or `make()`.
- Settings values up to 63 bytes (done).
- A plain `new` that finds no room stops the app; `new (std::nothrow)` is in the first rules (done).
- Fixed for 1.x: 48 kHz, 64-frame blocks, the 128 x 128 screen, the app's load address. Limits only go up.

Done on this branch besides: `Canvas::clear` and `rect` by memset; `make_folder` on the three write areas
themselves; `.gitattributes`; a warning when an app's `*.ti.c` is built by GCC; `emulate.py .`; the docs items in
section 4 that weren't there. Still to do before 1.0: a pass over the C++ headers for names to regret.

## 1. Decide before 1.0

Each changes the meaning of something that already exists, or a constant apps compile in.

1. **Adding a field to a public structure breaks brace initialisers.** 0.6.0 added `hold` to
   `enaga_envelope_shape`, `held` to `enaga_envelope` and `data16` to `enaga_sample`, and apps that filled them with
   `{...}` failed to build. If 1.0 promises source compatibility, it has to say whether structures may grow.
   Proposal: they may grow at the end; apps fill them with designated initialisers (`{.attack = ...}`) or the
   `make()` functions, never by position. The docs say so, and the examples do it.
2. **Settings values are at most 31 bytes.** The groovebox's project names are capped by it. `value_bytes` is
   compiled into each app's `Settings`. Proposal: raise it to 63 before the freeze, or keep 31 and say it's final.
3. **Plain `new` stops the app when the heap is full.** Both apps had to learn to use `new (std::nothrow)`. It is
   documented (api.md, "Memory"). Proposal: keep it, and put it in the guide's first pages, not only the reference.

## 2. Kernel and SDK fixes, no interface change (any time, some before 1.0)

- **`Canvas::clear` and `rect` store a byte at a time**, reloading the pointer each store: about six cycles a pixel,
  a third of one of the groovebox's screens. The groovebox wrote its own. Word stores fix it.
- **The key scan spins `delay_us(20)` on each of six rows** (about 2 % of the CPU), and a changed LED blocks for about
  65 us of UART. The groovebox measured both on a unit.
- **Streams read forward only, and FatFs is built without fast seek**, so opening at an offset walks the cluster
  chain. The groovebox can't stream samples with START, slices or reverse because of it. `FF_USE_FASTSEEK` and a
  stream opened at an offset cost nothing in the interface.
- **A project load or save makes about three audio overruns (clicks) on the unit.** Cause unknown; may be the card's
  EDMA on TC0 beside the audio, as with the copies (sessions 30-32). For a unit session.
- **A large `files::save` holds the main loop** (5.76 MiB: about 3 s), and streams are refilled only between file
  slices, so they run dry. The groovebox saves in 32 KiB pieces from the worker. A note in the docs at least.
- **Tools:** `emulate.py .` gives an empty app name (boots to NO APPS); `*.ti.c` falls back to GCC without a word
  when cl6x is missing; no `.gitattributes`, so a Windows checkout breaks the shell scripts; `firmware/build.py`
  fails printing paths when `ENAGA_BUILD` is outside the tree; `build_app.py` compiles one flat folder, serially,
  from scratch each time (both apps built their own caches); the PC host runs a worker job to its end inside
  `start()`, hiding interleavings; `tools/profile.py` still says the unit takes 1.33 times the emulator's cycles.
- **The emulator's `audio_load` charges no cache misses**, so it reads 1.6 to 2.4 times low on these apps. Both
  built their own unit estimates; the cache model (`emulate.py --cache`) plus the session figures matches within a
  few percent. The docs should say to budget with that, not with `audio_load`.

## 3. Additions for 1.x (library, toolkit, interface)

What both apps built for themselves, roughly by how much it cost them:

- **Effects with more character and lower unit cost.** Both replaced the reverb: its float lines miss the cache
  (18,500 cycles on a unit against 6,200 on the emulator); they use 16-bit lines, line strides that don't share a
  cache set, size, freeze. Both replaced or copied the stereo delay: feedback capped at 0.95, darker each pass, no
  freeze, no high-pass in the feedback, float lines (twice the memory). The groovebox wrote an ensemble chorus.
- **Oscillator:** hold or pin the phase, a custom waveshaper; a table sine for FM chains (`sin_turns` made an FM
  voice 3.5 times a VA voice).
- **A stereo biquad cascade** (both sides' recurrences overlapped, half the cycles).
- **Drawing:** lines between pixels, arcs, a small font (3 x 5), dither, rounded boxes; the font's missing `*`, `,`
  and `_`. Both apps wrote these.
- **Knobs and pages:** a coarse step on F1 + turn; a short name per `Param` for the columns; a context pointer for
  `format`; `ParamPage` able to say its parameters; `TextEntry` with lower case and a plainer look.
- **A benchmark harness for apps:** both built BENCH (every block's load into a histogram on the unit), the second
  copying the first, because only the unit's load is true.
- **`wav::Loader` options:** keep int16 at the file's rate, and load the start of a file too long instead of failing.
- **Timing:** a frame (not millisecond) arrival stamp on events, and input read from `audio()` (see the input timing
  note in design.md); a way to apply a change at a tick from the main context.
- **The app setting CLOCK SRC, SYNC polarity, MIDI CH** (today the user's settings only), and a song position
  pointer while running.
- **Code placement:** the app's functions are linked file by file, so the 150 an audio block runs are spread over
  2.4 MB and evict each other; the groovebox places them by simulated annealing. A `hot` section in `app.ld` would
  give everyone most of that.
- **Cache control:** Enaga owns the caches; an app writing `L2CFG` stopped the audio until a power cycle. Nothing to
  add unless a measured gain asks for it.

## 4. Docs only

- `EnvelopeShape::make` takes the time to 1 %, not a time constant (4.6 times apart); `from_tau` exists since 0.6.0.
- `SvfCoefficients::make` takes resonance 0-1, not Q; `from_q` exists since 0.6.0.
- An attack under one step is a true zero-length attack.
- `enaga_reciprocal` is good to about 2e-7: not for loop bounds.
- An out-of-range read doesn't fault on this chip; it returns whatever is there.
- `clock::ticks()` returns the block's ticks on every call in that block (one app believed it gives them once and
  keeps a copy).
- Tick 0 in a block means the transport started from the top (continue skips it).
- Pads in rows: even pads are the lower row (hardware.md); give them names.
- Writes go strictly inside `/RECORD`: making `/RECORD` itself is refused. And what `save` does when the parent
  folder is missing.
- A cache guide drawn from both apps: power-of-two strides sharing a set; drawing in the main loop evicting the
  audio's lines; 64-bit divides; the unit's miss costs.
- The API names are hard to guess (both apps keep a verified cheat sheet); a one-page index of the common calls.

## 5. Fixed since their notes

On main or in 0.6.0: envelope hold and sustain-0 ending, `from_tau`, `from_q`, `Wave::square`, int16 samples,
`audio_load_max(reset)`, the fast envelope render, filters in place as fast as out of place (main, after 0.6.0),
`files::rename`, 16 files and 16 streams, 64 settings keys, `wav::Writer` frames to 128 bytes, `event_ms()`,
`delay_tap_linear` and the resampler, `int16_to_float`, `frame_rate(fps)`, canvas lines, circles and scaled text,
the PC host's USB Outs hook, `Fft`, `Eq` and the dynamics.

## What both say works

The clock (ticks with their frames, external sync owned by Enaga), MIDI, SYNC, input selection, pad pressure, the
worker, crash-safe saves, the load figures, the cl6x-built library, `wav` parsing and `Writer`, USB Outs, packaging
and release tools, and a header-only API over one table that tests on a PC without `#ifdef`. The sampler's move from
0.5.0 to 0.6.0 needed no source change.
