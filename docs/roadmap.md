# Roadmap: from 0.6.0 to apps as good as the unit's own firmware

Written 2026-12-07, after 0.6.0. The question: do developers have everything they need to make an app at least as
good as the firmware Sonicware ships for the SmplTrek, Lofi-12 XT and CyDrums, are we getting all we can out of the
hardware, and is everything as clear and easy as it can be for users? The short answer is **not yet**. The
foundations are in place; what's missing is in three places: how much DSP a developer can really run, a few
services a full product needs, and stability for users. The largest unknown is that nobody has measured how much
of the hardware an Enaga app can use compared with the stock firmware, so the first step is to measure it
([benchmark-plan.md](benchmark-plan.md)).

This page is the plan; design.md keeps the decisions and the log. Items marked **(decision)** are the project
owner's to make before work starts.

## Where things stand

**What a developer has today:**
- **Memory:** 124 MiB for the app's image and heap. The stock SmplTrek firmware's image and static buffers take
  about 21 MiB, and its default heap is 64 MiB.
- **Audio:** float stereo in 64-frame blocks (1.33 ms), half the stock firmware's 128. The budget is 496,000
  cycles a block at 372 MHz, and Enaga takes about 3 % of it.
- **Services:**
  - a background job;
  - files, streams and WAV;
  - per-app settings;
  - MIDI on DIN and USB;
  - clock, transport and SYNC;
  - step-sequencing helpers;
  - USB audio, including 18 channels to a computer;
  - data files installed with an app.
- **UI toolkit:** lists, grids, parameter pages, file browser, dialogs, text entry, pad map, meters and waveforms.
- **DSP library:**
  - oscillators, SVF, one-pole, biquad and FIR filters;
  - envelopes and LFOs, smoothing;
  - delay, stereo delay, chorus and reverb;
  - compressor, limiter and bitcrusher;
  - samples, their player and the resampler;
  - voice allocation.

  It ships pre-built with TI's compiler (cl6x).
- **Tools:**
  - the `enaga` command and the SDK;
  - the emulator, tests on a PC, and the profiler and cache-miss counts;
  - the debug port, the screen in a browser, and installs from the website.

**Measured so far:**
- **Voices:** a computed voice costs about 1,870 cycles a block and one reading a sample from DDR about 2,600-2,700
  (unit). The emulator fits about 177 voices.
- **The synth example:** 8 % idle and 24 % with eight notes on the unit. Its worst case is 30 % with the library
  built by cl6x and 65 % with GCC alone (emulator).
- **The card:** reads at 7,600 KiB/s and writes at about 2,000 KiB/s in multi-block transfers (unit). A stereo
  16-bit stream is 188 KiB/s.

**What the stock SmplTrek engine does in a block** (smpltrek-re `docs/06-audio-engine.md`):
- Up to 13 tracks: project tracks, USB and the external input.
- A stereo EQ on each track, 30 biquads in all.
- Three effect racks: an insert effect on one track (20 types), a send effect (11 types, with a sidechain
  compressor) and a master effect (5 types).
- A file player through a resampler, recording from the input or the mix, a metronome, and meters.

How many cycles that takes is not known yet. It is benchmark B7.

## The gaps

### 1. DSP headroom

This is the largest gap.
- **GCC 13 pipelines no loop with a float multiply.** A developer's own DSP built with GCC runs at a fraction of
  what the chip can do (the synth: 65 % against 30 %). cl6x is free, but it's a separate download under TI's licence,
  and only `*.ti.c` files use it.
- **The library is the developer's fast path, and it is thin next to the stock engine.**
  - **Missing effects:** no parametric or shelving EQ as a ready block (only the biquad), no phaser, flanger or
    auto-wah, no saturation, tape or amp models, no multiband compressor, no pitch shifter or time-stretch, and no
    FFT.
  - **What stock has:** about 36 effects across its racks.

### 2. Card throughput

- How many streams can play and record at once while the audio runs is not measured.
- A multitrack sampler or looper needs several at once.
- Two items that would raise the limit were deferred: the SD card on EDMA with high-speed mode (E15), and a streamed
  long-file player in the library.

### 3. Hardware the chip has and apps can't use

smpltrek-re `docs/19-unused-chip-features.md` lists what the stock firmware never touches.
- **DMA:** the first EDMA controller's second transfer channel (TC1) and the whole second controller (EDMA3_1) are
  idle. They could copy memory or move card data in the background.
- **PRUs:** the two PRUs are free while an app runs. Today only the switch to stock firmware uses them.
- **Memory protection:** MPU2 and the megamodule's protection could keep an app from overwriting Enaga, so that every
  app fault could be recovered.
- **USB host:** a USB keyboard or controller would go past what the stock firmware does. But the port
  gives no power as a host (unit session 27), so it would take a powered hub.
- **L2 as RAM:** measured at 1-4 % faster than DDR through the cache, so it is low priority.

### 4. Hardware not yet checked on a unit

- **Not checked:** DIN MIDI, the clock and SYNC, and the battery thresholds.
- **Unconfirmed:** three input routes, pad velocity and calibration, the LED brightness steps, and the channels'
  timing.

A product app relies on all of them.

### 5. Services a full product needs

- **Resume:** an app restarts when the user switches to another app and back.
- **Shared card layout:** decided (2026-12-08): it stays as 0.6.0 has it (below, step 5).
- **Help:** decided (2026-12-08): a documentation link on the Apps page (below, step 5).

### 6. Users

- **Each ABI change breaks every installed app.** 0.6.0 did: `APP ABI MISMATCH` until each developer publishes a new
  build.
- **No update notice:** the Apps page doesn't tell users when an installed app has a newer build.
- **Developer-facing messages:** some are written for developers, for example a refusal that doesn't name the app.

## Steps, in order

Each step has an exit: what is true when it's done.

### Step 1: measure (benchmark-plan.md)

A capacity benchmark on the emulator and in one unit session:
- each library block's cost with cl6x and GCC;
- voices and a stock-like full workload within one block;
- how many card streams play and record at once;
- Enaga's own services under load;
- the stock engine's cycles for comparison.

**Exit:** a "What fits in a block" table in docs/api.md for developers, and a ranked list of the limits behind the
next steps.

**Done** (2026-12-07, unit sessions 20 to 25): docs/api.md, "What fits in a block"; every figure in
docs/benchmark-plan.md. A stock-sized app fits with the library as shipped: 10 tracks of 4 voices with every effect
takes 48 % of the block, 10 of 12 takes 90 %. smpltrek-re estimates the stock engine's heavy project at 78 to 80 %
of its block.

**The limits, ranked:**
1. **Developers' own DSP built by GCC** runs 2 to 10 times slower than cl6x's build. The library is always cl6x's,
   so this hits only an app's own loops. Developers are told the cost and how to avoid it (api.md).
2. **Card recording beside playback:** 16 files play at once, but 8 playing with 8 recording loses frames; 8 with
   4 24-bit recordings works (about 1.5 MB/s written beside 1.5 MB/s read fails). Step 3.1.
3. **The library is thin** next to the stock engine's 36 or so effects. Step 3.2.
4. **No cheap streaming rate conversion.** The `Resampler` is for load time (5 % of the block for a stereo stream);
   a streamed long-file player needs a cheaper one. Step 3.1.
5. **Large copies are slow:** 4.3 cycles a byte DDR to DDR. Step 3.3.
6. **Memory-bound effects** cost more on the unit than their arithmetic suggests (the reverb 2.3 times its
   emulator figure warm, 3 times in the workload). Code spread over more than L1P costs 23 cycles a call. Both
   are in api.md's advice.

### Step 2: a stable app interface (1.0)

Freeze the ABI with a compatibility promise. Apps built for 1.0 keep running on every later 1.x, and Enaga adds to
the interface without changing what's there. This is phase E6's API review, done before the larger features below
so that they add to a frozen interface.
- **(decided 2026-12-07)** Freeze after step 3's card and library work, so that they add to the interface before
  it's frozen. So step 3 comes before this step.
- **(decided 2026-12-07)** No shims for older ABIs before 1.0; whether to carry any is decided after 1.0. The 1.x
  promise (only additions) keeps 1.0 apps running without them.

**Exit:** `ENAGA_ABI_VERSION` 1.0, and a policy written in docs/api.md and on the website.

**Done (1.0.0, 2026-12-15).** Frozen before the rest of step 3, once two outside apps had shown what the interface
lacked (docs/freeze-review.md): what step 3 still adds (fast seek, the card's work off the main loop) is additions,
which 1.x allows. `ENAGA_ABI_VERSION` stays 1; the promise is api.md's "Compatibility" and the publishing guide's
"Which releases of Enaga it runs on"; the last breaking changes are in docs/migrating-to-1.0.md.

### Step 3: remove the limits the benchmark finds

In this order (card first: decided 2026-12-07):
1. **Card throughput:** the SD card on EDMA and high-speed mode (E15), and a streamed long-file player in the
   library.
   **Built and measured on a unit** (2026-12-09, session 26): the card by EDMA at 46.5 MHz (`firmware/hal/mmcsd.c`),
   and `wav::StreamPlayer` (about 0.8 % of the block for a stereo file converted to 48 kHz). 8 stereo files play beside
   8 recordings. With the callback at 80 % of the block, 8 play; 16, or 8 beside 2 recordings, don't.
   Bigger reads (session 27) halved those underruns but didn't end them: 16 play at 50 %, and 8 beside 2 recordings at 65 %.
2. **A wider library** first: EQ blocks, saturation and tape, phaser, flanger, auto-wah, tremolo, pan, multiband
   compression, pitch-shift and time-stretch, and an FFT. Each built with cl6x and measured with the benchmark.
   **First set built** (2026-12-08): EQ, flanger, phaser, tremolo and auto-pan, saturator (measured on
   the unit in session 26). **Second set built** (2026-12-11): tape, auto-wah, multiband compression, a pitch
   shifter, a stretch player (time-stretch) and an FFT, measured on the emulator; the unit's figures are next.
3. **Background copies on EDMA for apps:** TC1 or EDMA3_1 for memory-to-memory and card-to-memory moves.
   **Built** (2026-12-14): `enaga::copy::start` and `done`, memory to memory on TC1 (api.md, "Background copies").
   The card already moves its data by EDMA, so card-to-memory needs nothing more. A unit check is next.
4. **(decided 2026-12-07)** cl6x stays optional. GCC alone is a supported set-up, and the docs state its cost
   plainly (api.md, "What fits in a block").

**Exit:** the benchmark's composite workload fits with headroom with app code built by GCC, and a stated number
of streams works on a unit.

### Step 4: finish the hardware

- One or two unit sessions with the equipment: DIN MIDI, clock and SYNC, battery, input routes, pad calibration,
  LEDs and channel timing.
- Input gain in the API: built and heard on a unit (2026-12-11).

**Exit:** hardware.md's open checks are closed, and every input and output the panel has is in docs/api.md.

### Step 5: services for products and users

- **Shared card layout (decided 2026-12-08, nothing to build):** it stays as 0.6.0 has it. An app's own files,
  projects included, go in `/ENAGA/DATA/<NAME>`; `/SAMPLES` and `/RECORD` are shared by every app. No shared folders
  with the stock firmware: a user who wants a sample in Enaga copies it into `/SAMPLES`.
- **App help (built 2026-12-08):** an optional `documentation` link in the manifest, shown on the app's card on
  the Apps page. Nothing on the unit: an app that needs to explain itself does so on its own screens.
- **Update notices:** the Apps page flags installed apps that have newer builds.
- **Clearer messages for users:** a refusal names the app and says what to do, for example
  "TONE needs an update".

**Exit:** a user can install, update, learn and move audio between apps without reading developer docs.

### Step 6: larger projects, each decided on its own

- **(decision)** Patch GCC to pipeline float loops. This fixes the cause of gap 1 for everyone, but it's a
  compiler project.
- **(decision)** USB host: MIDI keyboards and controllers, and maybe USB storage, all with their own power.
- **(decision)** Memory protection: Enaga protected from apps.
- **(decision)** Resume: keep a paused app in memory across a switch.
- **(decision)** PRUs for apps: an interface to run small real-time programs, if a use appears.

## What this doesn't change

- Enaga stays a platform: the apps are developers' own. The examples teach and aren't products.
- Nothing writes the unit's SPI flash. Restoring the stock firmware stays one update.
- Results from the emulator and from a unit stay labelled as such.
