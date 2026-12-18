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
- **Through `wav::StreamPlayer`** (added 2026-12-08): 8 files at 44.1 kHz played at 48 kHz, alone, beside 4 24-bit
  recordings, and with the callback at 80 %: the player's cost in the load, and its underruns.
- **Input lag** (added 2026-12-12): each run's `B4 LAG` line, how long the panel's raw pad readings waited between
  arriving and reaching the app (`event_ms()` to `on_pad`): the lateness a busy card adds to a pad hit.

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

### B12. Seeks (Enaga 1.1)

tests/apps/seekbench, tests/unit/benchmark/b12_seek.py. Nine 6 MB files of its own (written the first time, then
kept), then 40 moves to scattered places in one, each timed from the call to `ready()` (64 KiB ring):
- **SEEK:** by `Stream::seek`;
- **REOPEN:** by closing the stream and opening it at the place, as apps did before 1.1; a line of its own, `OPEN`,
  gives the time spent inside `open`, which holds the main loop;
- **BUSY:** by `seek` while eight more streams play, and their underruns;
- **SAVE:** a 4 MiB `files::save` while the eight play, and their underruns (streams are topped up between its
  pieces from 1.1).

Each line has GAP, the longest wait between two `update` calls meanwhile.

**Result:** what a seek costs on a real card, how much of the old way's wait was the main loop's, and whether
playing streams survive seeks and saves. Unit session 36: a seek 6.8 ms to `ready()` (9 at most), a reopen 12.3
(`open` 0.9 of it), a seek among eight streams 7.7 (19 at most) without an underrun; the save 1,707 ms, no
underrun (docs/design.md "Unit session 36").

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

## Results so far (emulator, 2026-12-07)

B3 runs as `tests/apps/capacity` with `tools/capacity.py`. Two differences from the table above: the file player
reads its 44.1 kHz file from memory rather than streaming it from the card (the card's share is B4's), and there is
no metronome (a click is a few cycles). Figures are cycles a 64-frame block, core work only (no cache costs).

**Default build** (library by cl6x, app by GCC), as the SDK ships:

| Size (tracks x voices) | voices | eq | insert | mix | send | master | player | record | total | of 496,000 |
|---|---|---|---|---|---|---|---|---|---|---|
| 10 x 0 | 2,008 | 42,459 | 3,051 | 12,386 | 6,238 | 7,735 | 43,579 | 1,407 | 118,863 | 24 % |
| 10 x 2 | 42,576 | 42,459 | 3,051 | 12,764 | 6,238 | 7,735 | 43,608 | 1,381 | 159,812 | 32 % |
| **10 x 4** | 82,608 | 42,487 | 3,051 | 12,768 | 6,238 | 7,735 | 43,579 | 1,381 | **199,847** | **40 %** |
| 10 x 8 | 163,267 | 42,459 | 3,051 | 12,771 | 6,238 | 7,735 | 43,579 | 1,381 | 280,483 | 57 % |
| 10 x 16 | 324,494 | 42,487 | 3,051 | 12,781 | 6,238 | 7,735 | 43,578 | 1,381 | 441,746 | 89 % |
| 4 x 4 | 33,058 | 21,252 | 3,051 | 5,325 | 6,238 | 7,735 | 43,608 | 1,381 | 121,650 | 25 % |
| 16 x 4 | 132,227 | 63,666 | 3,051 | 20,211 | 6,238 | 7,735 | 43,579 | 1,381 | 278,088 | 56 % |
| 16 x 16 | 519,111 | 63,674 | 3,051 | 20,226 | 6,238 | 7,735 | 43,584 | 1,381 | 665,002 | 134 % |

**GCC only** (an SDK set up without the prebuilt library):

| Size | voices | eq | insert | mix | send | master | player | record | total | of 496,000 |
|---|---|---|---|---|---|---|---|---|---|---|
| 10 x 0 | 2,268 | 51,849 | 13,864 | 21,396 | 21,579 | 30,982 | 109,225 | 5,935 | 257,099 | 52 % |
| 10 x 2 | 155,261 | 51,849 | 13,544 | 21,816 | 21,579 | 30,955 | 109,255 | 5,935 | 410,196 | 83 % |
| 10 x 4 | 307,700 | 51,853 | 13,547 | 21,823 | 21,580 | 30,956 | 109,240 | 5,935 | 562,638 | 113 % |
| 4 x 4 | 123,100 | 31,434 | 13,544 | 8,977 | 21,579 | 30,954 | 109,225 | 5,935 | 344,750 | 70 % |

10 x 8, 10 x 16, 16 x 4 and 16 x 16 ran so far over that Enaga dropped the app (`APP NOT RESPONDING`).

**What they say so far:**
- **With the library as shipped, the stock-sized workload takes 40 % of the block's core work**, which leaves room for
  an app's own sound. Voices are the scaling cost: about 2,065 cycles each (int16 stereo, cubic interpolation), so
  about 160 voices fit beside the rest at 90 %. The unit adds the cache and DDR costs: in session 1 a sample voice
  cost 2,592 cycles on the unit against about 2,500 on the emulator.
- **Without cl6x the same workload doesn't fit** (113 %): a voice costs about 7,700 cycles. The prebuilt library is
  what makes a product-sized app possible, so it must stay in the SDK, and developers whose own code does the
  heavy work need cl6x (roadmap step 3.4).
- **The track EQ costs three times what it should.** An in-place biquad (`out` the same buffer as `in`, which the
  docs allow) takes 1,764 cycles a block against 627 out of place (`tools/bench.py`, `biquad_in_place`): cl6x
  keeps a fast loop for buffers it can't prove apart, and in place isn't it. Other functions marked "out may be in"
  (`Svf`, `OnePole`, `Chorus`) probably do the same. A fix in the library (a chunk copied aside, then the fast
  loop) would make in place as fast as out of place for everyone. **Done** (below).
- **One file through the resampler costs 22 % of the workload** (43,600 cycles for two channels, against 11,466 for
  64 outputs of one channel in `bench.py`). Part of it is the stand-in feeding 32 inputs at a time, so several
  `process` calls a block; how a player should feed it, and whether the resampler itself can go faster, are to
  look at.

**Still to do:** B1 on a unit (the bench app now replays its figures as `B1 name cycles` lines, one every 20 ms,
for the debug port's log); B3 on a unit; B4 to B6 in the unit session; B7 from the emulator agent
(`~/smpltrek-debug/emulator-tasks/TASKS-2026-12-07.md`).

**The in-place fix (2026-12-07).** `runtime/dsp/filter.c` now runs each recurrence over `restrict` pointers and, in
place, copies a chunk of up to 64 samples aside first. `bench.py` measured every function the API lets work in
place, in place and not (cl6x, cycles a 64-frame block):

| Function | Before: out of place / in place | After: out of place / in place |
|---|---|---|
| `biquad_process` | 627 / 1,764 | 640 / 743 |
| `biquad_cascade` | 660 / 3,052 | 673 / 778 |
| `one_pole` | 799 / 1,180 | 810 / 913 |
| `dc_blocker` | 545 / 927 | 556 / 659 |
| `svf_cascade` | 1,410 / 1,989 | 1,420 / 1,524 |
| `svf_process`, `fir`, `chorus` | already the same | unchanged |

B3's EQ went from 42,487 to 22,169 cycles, and the 10 x 4 workload from 40.3 % to 36.2 % of the block.

**The unit session (staged 2026-12-07, session 20).** `tools/benchmark_card.py` builds BENCH / BENCHG, CAPACITY /
CAPACG (cl6x / GCC library), CARDCAP and MEMCOST, sent from RAM, with the scripts in `tests/unit/benchmark` for
`unit_test.py` (b1_library, b3_workload, b4_card, b6_memory), all passing on the emulator (`--emulator`). B2 is
left out: B3's voices give the same figure. B5 is manual: the workload at 10 x 8 with USB audio and pads. B6 also
takes smpltrek-re's unit reading 1 (the cycle counter across idle sleeps, MEGPD set and clear); its EDMA half
(copies on TC1, transfer durations) waits for a test that programs a free channel safely.

## Results on a unit (session 20, 2026-12-07)

`~/smpltrek-debug/session-20/FINDINGS-session-20.md` has every figure; Enaga 0.6.0 `23dbde7`, the apps from the
`roadmap` branch with the in-place fix.

**B3, the stock-sized workload, unit against emulator** (library by cl6x; cycles a block):

| Size | Unit total | % of block | Emulator total | Unit / emulator |
|---|---|---|---|---|
| 4 x 4 | 152,247 | 31 % | 113,584 | 1.34 |
| 10 x 0 | 129,958 | 26 % | 98,504 | 1.32 |
| **10 x 4** | **239,005** | **48 %** | 179,588 | 1.33 |
| 10 x 8 | 345,000 | 70 % | 260,210 | 1.33 |
| 16 x 4 | 327,167 | 66 % | 245,562 | 1.33 |
| 10 x 12 | 446,945 | 90 % | 340,732 | 1.31 |
| 16 x 8 | dropped (over the budget) | | 374,620 | |
| GCC only, 4 x 4 | 392,040 | 79 % (3 overruns at its start) | 342,543 | 1.14 |
| GCC only, 10 x 2 | 467,364 | 94 % | 407,826 | 1.15 |

By part at 10 x 4 (unit / emulator): voices 108,387 / 82,608 (about 2,500 cycles a voice on the unit, 1.31);
EQ 24,611 / 22,169 (1.11); insert (chorus) 5,754 / 3,051 (1.9); send (reverb) 18,451 / 6,238 (**3.0**); master
12,679 / 7,735 (1.6); player 51,778 / 43,579 (1.19); record 2,332 / 1,381.

**B1:** with a warm cache (the least of four calls) the small kernels take on the unit what they take on the
emulator (biquad 640, SVF 1,394, envelope 326: the same); the ones that walk memory take more: reverb 14,455
against 6,224, chorus 4,628 against 3,033, resample64 12,818 against 11,466. GCC against cl6x on the unit: 2 to 10
times slower for most blocks (the crusher 10.4, float_to_int16 8.4, oscillators 4 to 7.7).

**Profiler at 10 x 4:** `(idle)` 39.7 %, `enaga_resample` 10.3 %, `player_run_stereo16` 9.7 %,
`enaga_sample_player_render_add` 6.1 %, `biquad_run` 3.9 %, `reverb_chunk` 3.6 %, the app's own `audio` 2.7 %.

**B4, card streams:** 16 files playing at once with no underruns (64 KiB or 256 KiB rings); ready in about 11 ms
a stream (64 KiB), 41 ms (256 KiB). One file written alone, 64 KiB at a time: 2.45 MB/s. **Recordings are the
limit:** 8 playing with 1 or 2 16-bit recordings lost nothing; 8 playing with 4 16-bit, 8 with 2 24-bit, 4 with
4 24-bit all lost frames and underran; 4 24-bit recordings alone (1,150 KiB/s) lost 2.7 M of 3.8 M frames. The
audio never overran. Likely cause, not yet tested: the file service drains each recording 8 KiB at a time
(`FILES_CHUNK`), taking turns across the files, so the card sees small writes scattered over several files and
the FAT updates for each new cluster, which SD cards do slowly; one file in 64 KiB pieces doesn't.

**B5, services at 10 x 8 (load 718 quiet):** Multitrack USB recording adds about 15,500 cycles a block (3.1 %); a
second listener on Main, nothing measurable (Main was already streaming); four pads held, about 1,100 (0.2 %).
**USB recordings had gaps under this load:** 2 runs of 35 zero samples in 15 s of Main, 10 in 15 s of Multitrack;
the unit's `USB_AUDIO_IN ... UNDERRUNS` rose by 12, the same count. Earlier sessions recorded without gaps under
light loads.

**B6:**

| Reading | Unit |
|---|---|
| A dependent load hitting L1D | 5.1 cycles |
| "L1D miss served by L2" | 5.1: **the test didn't evict the chain from L1D**; to redo |
| A dependent load missing L2 (from DDR) | 152.5 cycles |
| The same with each eviction writing back a dirty line | 210.3 (a writeback adds about 58) |
| A store to a line not cached (one every 128 bytes) | 160.9 cycles each (an L2 store miss; first reported as 16.1, a slip of one place) |
| `memcpy` DDR to DDR, source not cached | about 4,400 cycles a KiB (4.3 cycles a byte, about 85 MB/s), at every size from 1 KiB to 1 MiB |
| TSCL over 5 s, idle power-down on (MEMCOST running) | 435,358 thousand: 23.4 % of 372 MHz. **TSCL stops while asleep** |
| TSCL over 5 s, power-down off | 1,860,078 thousand: 100.0 % |
| TIMER64P0 PRD12 | 239,999 |

**What the results say:**
- **A SmplTrek-class app fits on the unit with the library as shipped:** the stock-sized workload takes 48 % of the
  block, and 10 tracks of 12 voices with every effect 90 %. About 2,500 cycles a sample voice.
- **The emulator's loads are about 1.33 times low** for this kind of workload (no cache or DDR costs). Until it
  charges misses, multiply its figures by about 1.35 for library-heavy apps, more for delay-line effects (the
  reverb is 3 times).
- **With GCC alone a product-sized app doesn't fit** (4 x 4 at 79 %), so the prebuilt library stays essential.
- **To fix first:** concurrent recording (well below the card's speed), USB audio gaps under load, then the
  resampler (one file through it is 10 % of the processor) and the reverb's memory traffic.
- **Large copies are slow** (4.3 cycles a byte from DDR): an EDMA copy in the background is worth having.

## Session 21 (2026-12-07): after the recording fix

Build `1c22868` (recordings in pieces of up to 32 KiB ending on sector boundaries).
`~/smpltrek-debug/session-21/FINDINGS-session-21.md` has every figure.

**B4:** every run that lost frames in session 20 lost none:
- 8 playing with 4 16-bit recordings;
- 8 playing with 2 24-bit;
- 4 playing with 4 24-bit;
- 4 24-bit alone (2.7 M frames lost before).

Of the three new runs:

| Run | Result |
|---|---|
| 8 playing with 4 24-bit recordings | nothing lost |
| 8 16-bit recordings alone | nothing lost |
| 8 playing with 8 16-bit recordings | 19,539 underruns and 1.16 M frames lost: about 1.5 MB/s written beside 1.5 MB/s read |

The audio never overran. Playing alone reads as before. **The limit for the docs:** 8 playing with 4 24-bit
recordings, or 8 recordings alone. Moving the card to EDMA (E15) is the next lever, if more is wanted.

**B3:** every total within 0.8 % of session 20's: the fix cost the workload nothing.

**B6:**

| Reading | Result |
|---|---|
| L1D miss served by L2 | 18.0 cycles (`chase_l2` 180; session 17: 18.0) |
| Loads from L2 with no dependence | 8.1 cycles each: misses overlap about two at a time |
| A word store to lines L2 holds and L1D doesn't, 8,192 in a row | 6.3 cycles each: the fitted 5.5 of smpltrek-re's reply, close |
| Loads from DDR with no dependence | 153.0 cycles each, the same as dependent ones: L2 misses don't overlap |

`sleep_tim12` and `awake_tim12` are TIMER64P0's count within its 10 ms period at the moment read, not a duration.
They differ between sessions for that reason.

## Session 24 (2026-12-07): the program cache

Build `1b5b26b`, memory app as at `9c97b7e`. `~/smpltrek-debug/session-24/FINDINGS-session-24.md` has every figure.
Cycles a step:

| Reading | Unit | Emulator |
|---|---|---|
| `code_compact` (a loop, after `code_large`) | 5.1 (session 23: 5.9) | 5.1 |
| `code_compact_warm` (the second of two calls) | 5.1 | 5.1 |
| `code_compact_1k` (1,024 steps) | 5.2 | 5.2 |
| `code_large` (48 KiB of straight-line code) | 5.0 | 5.0 |
| `branch_packed` (512 calls of 64 functions, all within 8 KB) | 7.5 | 7.5 |
| `branch_spread` (the same, each function on its own 1 KiB over 64 KiB) | **10.4** | 7.5 |

- **Loops and straight-line code cost nothing in the program cache.** Session 23's 5.9 for `code_compact` didn't
  repeat. The loop's code and address are the same in both builds (`c040c294`), so that reading was the session,
  not the layout.
- **Calls into code that L1P no longer holds cost about 23 cycles each:** 2.9 cycles a step over 512 calls. Each
  function is 120 bytes, 4 fetch packets, so about 6 cycles a fetch packet fetched from L2. The emulator doesn't
  charge it.
- **For the workload:** an audio path that calls through more than 32 KiB of code each block pays this on every
  call whose code was pushed out. It may be part of the 5 to 6 % of CAPACITY the emulator's cache estimate leaves.
  smpltrek-re can count it, with a program-cache counter in its model.

The other figures are within the earlier sessions' scatter (`copy_1k` 4,958 against 4,517).


## Session 25 (2026-12-07): what a call into uncached code costs

(Sessions 20 to 25 were timed with USB audio open on the computer, whose interrupts raised the long measurements. The
corrected costs, 2026-12-10: L2 load miss 138, a call into code L1P lacks 17, missing L2 too 297 more.)

Build `1b5b26b`, memory app as at `498f01a`. `~/smpltrek-debug/session-25/FINDINGS-session-25.md` has every figure.
Cycles a call, one run:

| Functions called (512 calls of 64) | Emulator | Unit | Unit above the emulator |
|---|---:|---:|---:|
| 2 fetch packets, packed / 1 KiB apart | 35.3 / 35.3 | 35.5 / 51.7 | 0.2 / 16.4 |
| 4 fetch packets, packed / 1 KiB apart (session 24's `branch_*`) | 60.0 / 60.0 | 60.0 / 83.2 | 0 / 23.2 |
| 8 fetch packets, packed / 1 KiB apart | 115.3 / 115.3 | 121.3 / 138.5 | 6.0 / 23.2 |
| 16 copies of a 4-packet function, 4 KiB apart (L2 holds them) | 60.3 | 83.6 | 23.3 |
| the same, 64 KiB apart (L2 misses them too) | 60.3 | 394.4 | 334.1 |

- **A call into code L1P doesn't hold costs about 16 to 23 cycles, whatever the function's size.** It's a cost a
  call, not a fetch packet's.
- **A call into code L2 doesn't hold either costs about 311 cycles more:** twice a data load from DDR (147 to 155).
- **For developers:** keep an audio path's code together, and call through as little code each block as the work
  needs. A block that calls into many functions L2 has dropped pays about 330 cycles for each, which an
  inlined or grouped loop doesn't.


## Session 28 (2026-12-11): code fetch in sequence, the stream peaks, EDMA copies

Build `7fe647e`, USB audio closed throughout. `~/smpltrek-debug/session-28/FINDINGS-session-28.md` has every figure.

**B6, straight-line code,** 1,536 fetch packets, 1 to 8 instructions in parallel; cycles a fetch packet:

| | 1 wide | 2 | 4 | 8 |
|---|---:|---:|---:|---:|
| L1P holds it | 8.0 | 4.0 | 2.0 | 1.1 |
| L1P empty, L2 holds it | 8.0 | 6.0 | 6.0 | 6.0 |
| L2 empty too (DDR) | 40.8 | 40.7 | 40.8 | 40.8 |

- **Code fetched in sequence from L2 takes at least 6 cycles a fetch packet,** as the manual's L2 figure and the
  emulator's prediction (80, 60, 60, 60 in tenths, exactly). Wide code gains nothing over 2-wide until it is in L1P.
- **From DDR: about 163 cycles a 128-byte line,** 4 packets; a data load's miss is 138.

**B8, the peaks above the setting** (B4's runs that spin `audio` to a set load, twice): the peak is the app's own
callback (its longest call is within 10 to 20 per mille of the peak in every run), and the extra is the work after
the spin, in the longest call: about 6 per mille a playback stream read, 20 for two 16-bit recordings, 19 a `wav::StreamPlayer`. Nothing
outside the app; no peak above 94 %. The reads are dear because `files_stream_read` copies with an unpipelined loop
(6 cycles a word, or a byte when the app's buffer isn't word-aligned, as B4's `uint8_t` scratch buffer wasn't): with
16 streams and no spin, the longest call took 103 per mille.

- **The PC sampler aliased:** at 2,500 µs (15/8 of a block) and at 1,500 (9/8, the large app's profile) it only
  ever sampled 8 places in the block, so its shares are those places, not time. In B4 every callback sample was in
  the spin. An interval that isn't a simple fraction of 1,333.3 µs avoids that: 1,511, or the tool's default, 1,013.

**B10, EDMA against `memcpy`,** DDR to DDR, cycles a KiB:

| | 1 KiB | 16 KiB | 128 KiB | 1 MiB |
|---|---:|---:|---:|---:|
| `memcpy` | 5,557 | 4,143 | 4,227 | 4,254 |
| EDMA on TC1, trigger to completion | 2,856 | 1,687 | 1,631 | 1,626 |
| writing back the source (L2WBAR) | 1,759 | 1,481 | 1,449 | 524 |
| invalidating the destination (L2IBAR) | 372 | 224 | 214 | 214 |

- **EDMA copies at about 229 MB/s against `memcpy`'s 87,** and costs the CPU only the cache work: 738 cycles a KiB at
  1 MiB, a sixth of `memcpy`'s.
- **But it slows the CPU's own DDR use while it runs:** a load missing the caches 1,433 tenths alone, 7,000 with TC1
  copying; `memcpy` 4,222 cycles a KiB alone, 14,188 meanwhile.
- **On TC1 it leaves the audio alone:** 1 KiB to 1 MiB transfers, 400 ms each, no missed event, underrun or overrun,
  the longest gap between callbacks 1,343 µs against 1,333.
- **On TC0, the audio's controller, 4 KiB transfers stopped the audio** (1 KiB was clean): one transmit underrun, no
  missed event, and no more audio blocks until the unit was switched off and on. The same twice.
- Registers: QUETCMAP `0x10` (queue 0 to TC0, 1 to TC1), each TC's REVID `0x40008B00` and TCCFG `0x212`; TCSTAT idle
  `0x1900` (`0x1100` and `0x0100` once, 4 s after power-on).

## Session 29 (2026-12-13): memcpy and memset, input lag, the large app's peaks, the stopped audio

A session build (`6cceeaa`: main with the faster `memset` and `memcpy` and the input times, plus test pieces), USB
audio closed throughout. `~/smpltrek-debug/session-29/FINDINGS-session-29.md` has every figure.

- **`memcpy` and `memset`:** see design.md, "Faster `memset` and `memcpy`". B6's new figures (512 bytes, cycles):
  `mc512_a8` 422, `mc512_a4` 494, `mc512_mis` 3,100, `ms512` 414; the emulator gives 193, 269, 1,079 and 123, as it
  doesn't charge a store that misses L1D. B1 unchanged (within 2 %, `stretch_worst` 5 % less with GCC).
- **B8:** each run's longest call 10 to 18 per mille less than in session 28, peaks 10 to 40 less, the overloaded
  runs (4 recordings of 24 bits beside 8 streams) losing about a fifth fewer frames. The longest gap between
  `update()` calls in the runs that record was about 400 ms, twice session 28's: not explained (the recordings were new
  files this time). Two passes next time would say.
- **Input lag** (`B4 LAG`): runs 1 to 5 good, run 6 on wrong by a ring (design.md, "Input events carry their arrival
  time"); fixed since, not measured again yet.
- **The large app's BENCH,** with every block's cost counted in steps of 2,048 cycles and the 20 slowest kept
  (`ceremony-blocks.json`): mean 19.5, 21.4, 30.5 % (session 28: 19.3, 21.1, 30.6). STRES's peaks are many blocks,
  about 60 of 12,746 over 37.6 %, and 15 of its 16 slowest fall on a 50 ms grid, the screen's rate: perhaps the
  screen's EDMA transfer slowing the CPU's DDR loads, as B10's copies do (not tested). DEFLT's and FX's slowest blocks
  come as a case changes, outside BENCH's measured bars.
- **B10:** as session 28 (EDMA 1,624 cycles a KiB at 1 MiB, `memcpy` 3,402 now). TC1's TCSTAT steps once a transfer
  (`0x1900`, `0x100`, `0x900`, `0x1100`, `0x1900`), as the emulator has it. When 4 KiB transfers on TC0 stopped the
  audio, EDMA held no audio event and had missed none (ER and EMR bits 0 and 1 clear). Receiving went on (its PaRAM
  set still moved); the transmitter had stopped asking (XSTAT `0x50`, XDATA clear; its PaRAM set still) after one
  underrun, and the audio interrupt comes from the transmit completion. Recovering would mean restarting the McASP's
  transmitter when blocks stop; `audio.c` doesn't.
