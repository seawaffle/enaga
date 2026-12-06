Draft notes for the release after 0.5.0, kept as changes land (docs/design.md, "Release notes for app authors").
At the release, rename this file to the tag (`v0.x.y.md`), which `release.yml` publishes, write its opening, and start
a new `next.md`. Also at the release: switch the site's developer guides (website/docs/developers/) to `enaga ...`
commands, as docs/getting-started.md already is; until then they describe the 0.5.0 SDK, which has no `enaga`.

**What has been tested on a unit.** Nothing in this list yet: all of it was tested on the emulator and in the test
suite. docs/hardware.md steps 42 and 43 are the unit checks.

## For users

- **Longer battery life while idle (to be measured):** when Enaga has nothing to do, the processor's core now stops
  until the next interrupt instead of spinning.
- **The STATUS page's LOAD line** shows the average load beside the peak and the overruns.
- **Apps with data files:** an app on the Apps page can come with samples or starter projects, which Install writes
  to its folder. Files already there are kept.

## For app developers

- **The `enaga` command** at the top of the SDK runs its tools: `enaga new`, `build`, `test`, `install`, `send`,
  `unit log` and the rest; `enaga` alone lists them with the script each runs, and `enaga doctor` checks the set-up.
  The scripts still work as before.

- **The app interface is now version 1** (`ENAGA_ABI_VERSION`): apps built for 0.5.0 must be rebuilt, and Enaga
  says `APP ABI MISMATCH` for an old one. The pushes are numbered to match the knobs (`ENAGA_KEY_PUSH_A` is 0),
  and the limits are higher: 16 open files, 16 streams, 64 settings, 128-byte WAV frames.
- **A background job:** `enaga::worker::start`, `yield` and `running` for work too long for one `update()`
  (loading a project, bouncing). docs/api.md, "Background work".
- **Load figures:** `enaga::audio_load_average()` (smoothed over 0.34 s), `audio_load_max(reset)` and
  `audio_overruns()`.
- **The caches:** the heap now places blocks of 16 KiB and up so they don't fight over the same cache lines, and
  `tools/emulate.py --cache CYCLE` counts cache misses by function. docs/api.md, "The caches", has the rule for
  buffers you carve out yourself.
- **Building:** a second build with nothing changed compiles nothing; sources can sit in subfolders; extra flags
  per file go in `enaga-app.json` (`"build"`); `build_app.py --loops` says which loops cl6x software-pipelined.
- **DSP library:** an envelope hold stage (`EnvelopeShape::make` with `hold_s`); with sustain 0 the envelope now ends
  (idle) once the decay settles; `EnvelopeShape::from_tau` and `SvfCoefficients::from_q`; a plain square wave
  (`Wave::square`), and dt 0 holds an oscillator's phase; int16 samples (`Sample::allocate(..., true)`,
  `wav::Loader::load(..., int16)`) at half the memory. **Code that initialises `enaga_envelope_shape`,
  `enaga_envelope` or `enaga_sample` with braces needs the new last field** (0 or `nullptr`).
- **Faster envelopes:** `Envelope::render` (`enaga_envelope_render`) takes about a quarter of the time it did (324
  cycles for 64 samples in attack, against 1,239). **Its output changes slightly**: the levels are computed eight
  steps at a time, within about 1e-5 of `step`'s and closer to the exact curve; the stages change where they did. A
  test that compared `render` with `step`, or two block sizes, sample for sample needs a tolerance (`near`).
- **Tests on a PC:** the stand-in host has a card in memory (`card_file`, `card_contents`), requests that complete
  when the test says (`run_files`), card failures (`fail_card`, `remove_card`, `starve_streams`) and clock ticks
  placed on a frame (`place_tick`).
- **The emulator:** inputs timed in audio blocks (`--key 32@b2300`, `Emulation.key_at_block`), so builds of
  different speeds get them in the same block, and the report says the block each input reached the app for.
- **Data files with your app:** list them in `enaga-app.json` (`"files"`), attached to the release; the Apps page
  writes those missing at install (debug protocol 8, `usb_debug.py push`). Publishing guide, `files`.
- **Profiling on the unit:** `usb_debug.py profile --app build/app.elf` samples where the CPU spends its time
  (debug protocol 8).
- **Compiler notes** in docs/api.md: a cl6x `-O3` miscompile of float comparisons through `memcpy`, and what to do
  when GCC stops with an internal compiler error.
- **Faster `memcpy`** in the app runtime and Enaga: several times faster on aligned copies (512 bytes in under 1,000 cycles, from 3,156).

## Known issues

- Carried over from 0.5.0 unless fixed by then, except "apps that need data files can't be installed from the
  browser", which this release fixes.
