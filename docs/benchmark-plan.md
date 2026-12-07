# Capacity benchmark: plan

Draft, 2026-12-07. Step 1 of [roadmap.md](roadmap.md). The goal is to know, with numbers, how much an app can do
on a unit: how much DSP fits in a block, how many card streams run at once, and what Enaga's own services take.
Each is set against what the stock SmplTrek engine does. The results decide the order of the roadmap's step 3 and
become a table for developers in docs/api.md.

## What a block allows

64 frames at 48 kHz is 1.333 ms, which is **496,000 cycles** at 372 MHz. A block that runs past it is an overrun,
heard as a click. Enaga takes about 13,000 cycles (3 %) with nothing else running, more while USB audio streams
(about 3 % for Main, 5 % for Multitrack, 7 % for both). A product app should plan to stay under about 70 % so that
the user's heaviest moments (every track playing, effects on, USB recording) still fit.

## What exists already

| Tool | Measures | Where |
|---|---|---|
| `tools/bench.py` with `tests/apps/bench` | the cycles each library block function takes, cl6x against GCC | emulator only (no cache or bus costs) |
| CHECK's LOAD page | SYNTH, SAMPLE and GRAIN voices up to the 90 % cap | unit (session 1: 1,868 / 2,592 / 2,690 cycles a voice; 230 / 170 / 166 voices at 90 %) |
| `enaga::audio_load()`, `audio_load_average()`, `audio_load_max()`, `audio_overruns()` | any app's load | unit and emulator |
| `enaga unit profile` | where the time goes, by function | unit |
| `tools/emulate.py --cache` | L2 and L1D misses by function | emulator |
| CHECK's CARD page | card read and write speed, one file at a time | unit (7,600 KiB/s reading, about 2,000 writing) |

What's missing:
- the library on the unit;
- a full workload rather than one kind of voice;
- several card streams at once;
- the stock engine's figure.

## What to build

**`tests/apps/capacity`:** one app, run on the emulator and on a unit. Pages chosen with the step keys, each
logging its results as `name value` lines (as the bench app does) and showing them on screen, so a unit session
needs only the debug port's log:
- **LIB:** each library block on the unit (B1).
- **MIX:** the composite workload, with a knob to scale it (B3).
- **STREAMS:** N playback and K recording streams (B4).
- **SERVICES:** the composite with USB audio and MIDI running (B5).

**`tools/capacity.py`:** runs the app on the emulator, collects the lines, and writes a JSON file and a table. A
later run can then be compared with an earlier one, as `tools/bench.py --json` does.

**Unit session brief:** the usual card, brief and findings (docs/hardware.md "Checks on a unit", a new step).

## The measurements

### B1. Library costs on the unit

Every block function in the bench app, on the unit, with the library built by cl6x, then the same with an app built
for GCC only. Each one gets a 64-frame block, with state and buffers in DDR as a real app would have them.

**Result:** cycles a block on the unit beside the emulator's (bench.py), for each function and compiler. The ratio
says how far the emulator's figures can be trusted for the rest.

### B2. Voices

Already measured (CHECK's LOAD page, session 1). Repeat once on 0.6.0 for a current figure. Also add one voice kind
CHECK doesn't have: a sample voice through the resampler at a non-unity rate, because a pitched sampler does that.

### B3. A stock-like full workload

The stock SmplTrek engine's block (roadmap "Where things stand"), rebuilt from Enaga's library at the same size:

| Part | Stand-in |
|---|---|
| 10 project tracks | each a `SamplePlayer` with 4 voices from DDR, through the `Resampler` on half of them |
| Track EQ | 2 biquads (L, R) a track, plus 10 more for the USB and input tracks: 30 in all |
| Insert effect on one track | `Chorus`, then the heaviest new effect when the library has it |
| Send effect | `Reverb` on a send bus fed by every track |
| Master effect | `Compressor` then `Limiter` on the mix |
| File player | one stereo stream from the card through the `Resampler` |
| Recording | the mix to a 24-bit WAV `Writer` |
| Metronome and meters | a click and a peak meter per track |

**What to measure:**
- **On the emulator:**
  - the load with app code built by GCC only;
  - with the library by cl6x (the default);
  - with the app's own per-sample code in `*.ti.c` files (cl6x everywhere).
- **On the unit:** the default build, with the knob scaling the voices a track and the number of tracks to find
  where it reaches 70 % and 90 %.

**Result:** the full stock-like workload as a fraction of the block, and how much of it is left for an app's own
ideas. If it doesn't fit under 70 % with the default build, DSP headroom (roadmap gap 1) comes first in step 3.

### B4. Card streams

On the unit only: the emulator's card has no real timing.
- **Playback:** N stereo 16-bit 48 kHz WAV files streamed at once, N = 1, 2, 4, 8, 12, 16, rings of 64 KiB, for
  60 s each. Count underruns. Then the largest N with none, with 256 KiB rings.
- **Recording while playing:** the largest N with K = 1, 2, 4 recordings of 16-bit and 24-bit stereo running.
- **Starting and seeking:** time from `open` to `ready()` for one file while N others play (the delay a user hears
  between pressing a pad and a long sample starting).
- **A fragmented card:** the same on a card filled and partly cleared, so the files aren't contiguous.

**Result:**
- the number of streams the docs can promise, with ring sizes;
- whether E15 (SD on EDMA, high speed) or the streamed long-file player comes first in step 3.

### B5. Enaga's services under load

B3's workload at 70 % with:
- USB audio Main, then Multitrack, then both;
- MIDI clock in at 300 BPM;
- the display changing every frame;
- pads held.

**Result:** what each service adds to the block, so the docs can say what to leave for them.

### B6. Memory and DMA

- **Copies:** `memcpy` and an EDMA copy (TC1, unused today) from DDR to DDR, in sizes from 1 KiB to 1 MiB, in
  cycles and MiB/s.
- **Cache misses:** what one L2 miss and one L1D miss cost, by timed loops. This is item 2 of the emulator agent's
  wanted readings, so the emulator's cache model can charge cycles for misses.

**Result:** whether moving big buffers on EDMA is worth an API (roadmap step 3.3), and real miss costs for the
emulator.

### B7. The stock engine's cost (the target)

The stock SmplTrek 3.2.174 engine, run in smpltrek-re's emulator with a heavy project:
- every track playing;
- the track EQs set;
- the insert, send and master effects on;
- the file player running.

Count the cycles of `audio_render_main` for each 128-frame block, and halve them for a 64-frame figure. Repeat
with each rack's heaviest effect.

This is work in smpltrek-re, which Enaga's side doesn't change: **it goes to the emulator agent as a request**,
with the project set-up described.

The emulator counts the core's work without cache costs, so compare its figure with B3 run on the emulator: like
with like.

**Result:** a target. B3's load against the stock engine's says whether an Enaga app can do what the stock
firmware does in the same time.

## Order and effort

1. **Emulator, no unit:**
   - the capacity app's LIB and MIX pages, `tools/capacity.py`;
   - B3 on the emulator with the three builds;
   - the B7 request to the emulator agent.
2. **One unit session:** B1, B2 (repeat), B3, B4, B5 and B6, scripted over the debug port as far as possible. The
   person is needed for the card set-up in B4 (files copied over USB DRIVE into a session folder) and for USB audio
   in B5.
3. **Write-up:**
   - a "What fits in a block" table in docs/api.md (voices, effects, streams, services);
   - the B3 against B7 comparison in design.md;
   - the order of roadmap step 3.

Only the B4 files touch the card, in a folder of their own, as every session brief requires.

## What the results decide

| Finding | Then |
|---|---|
| B3 doesn't fit under 70 % with the default build | the library (wider, cl6x-built blocks) before anything else; GCC's float pipelining becomes a real candidate (roadmap step 6) |
| B3 fits only with `*.ti.c` app code | make cl6x the expected set-up (roadmap step 3.4) and document the path |
| B4 gives fewer streams than a multitrack app needs (8 playing and 2 recording as a floor) | E15 and the streamed player first |
| B5 shows a service taking more than a few percent | look at that service before adding others |
| B6 shows EDMA copies much cheaper than `memcpy` for large buffers | an EDMA copy API in step 3 |
| B1's unit-to-emulator ratio is far from B2's | revisit the emulator's cache costs before trusting its loads |
