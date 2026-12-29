# Enaga design

Enaga is replacement firmware for the Sonicware SmplTrek. Its job is to run **apps**: whole instruments
written by outside developers in C++, on top of a library that hides the hardware. This document records
what has been decided, how the system is meant to work, and the plan to 1.0. Items marked **proposal** are
starting points open to change; **open** items need evidence or a decision.

The hardware facts Enaga relies on (memory map, peripherals, pins, the update format) are in
[hardware.md](hardware.md).

## Decisions

Made by the project owner on 2026-11-15.

1. **An app is a whole instrument.** One app runs at a time and owns the musical experience. It must be
   possible, in principle, to write something of the scale of the SmplTrek's own firmware or a
   Lofi-12-class sampler as an Enaga app. That requirement drives the memory, I/O and CPU budgets below.
2. **No app picker at power-on.** Enaga loads the last app that ran; if none is recorded and exactly one app
   is installed, that one; otherwise it opens the Enaga menu. Apps are switched from the Enaga menu while
   the unit is on, without a reboot.
3. **The Enaga menu is F1 + POWER.** While running, pressing POWER while F1 is held opens it. Holding
   F1 while powering on boots straight into it without loading an app (the escape from an app that
   crashes at start-up). The power key is never delivered to apps.
4. **Apps are written in C++** (C also works). The boundary between Enaga and an app is a C ABI; the SDK
   provides a header-only C++ layer over it.
5. **Outside developers are the audience.** A feature-complete 1.0 is to be released publicly, with a
   stable ABI, documentation, examples and tools.

## Execution model

Enaga owns time and hardware; an app owns musical logic. There is no RTOS and an app has no threads.
Two contexts run app code:

| Context | Driven by | App code | Rules |
|---|---|---|---|
| Audio | the EDMA block-complete interrupt of the McASP ring | `audio(in, out, frames)` | Hard deadline. No file I/O, drawing, allocation or blocking. Talks to the main context only through lock-free queues or atomics. |
| Main | Enaga's event loop | event callbacks, `update`, `draw`, completion callbacks | May be slow. Never blocks on I/O: long operations are asynchronous. |

Work an app might otherwise put in a thread is an Enaga service instead: SD streaming, asynchronous file
reads and writes, display DMA, MIDI transport. Blocks are 64 frames at 48 kHz (1.33 ms); **proposal:** 32
or 128 selectable at app start. Samples are float32 (the C674x has hardware floating point; the codec's
fixed-point slots are hidden).

## Boot and app switching

Built 2026-11-18 and 2026-11-19 (E3; see the log): the menu (`kernel/menu.c`), F1 + POWER, F1 at power-on, the boot
policy with the start-up record, switching without a reboot (with the fade and the `stop()` limit), `open_menu`,
and the SETTINGS page ("Settings" below). Where the build differs from the plan below it says so.

Power-on sequence (proposal):

1. The bootloader hands over (it is never modified; F4 + POWER still reaches its BOOT MODE, the recovery
   path, see hardware.md "Installing and recovery").
2. Enaga takes the power hold, starts the display and the key matrix, and samples F1 while the power key
   is still held (the original firmware checks F1 at about 0.58 s for its factory test mode). The
   bootloader only tests F4, so F1 at power-on is Enaga's to use.
3. F1 held: Enaga menu. Otherwise the boot policy in decision 2. (Built: F1 is read when start-up ends, about
   0.7 s after power-on, as "held through start-up"; the keys are not scanned earlier.)
4. A last app that faults or trips the watchdog during start-up is not auto-loaded on the next boot. (Built:
   `/ENAGA/LAST.TXT` holds the last app's folder and STARTING until it has run 2 s, then RUNNING; a boot that
   finds STARTING opens the menu with "<NAME> DID NOT START", every boot until an app chosen there settles. A
   record of an app no longer installed is ignored.)

Switching apps while on:

1. Fade audio to silence, stop the audio callback.
2. Call the app's `stop()` so it can save state (with a bounded time budget).
3. Cancel everything the app holds: pending file operations, timers, MIDI routes, streaming voices.
4. Discard the app's memory region and heap in one step.
5. Load the new package, run its static constructors, call `init()`.

F1 + POWER rules: the menu opens on the POWER press edge while F1 is down (no wait for release);
POWER first and then F1 does nothing; while the menu was opened by the chord, keeping POWER held does
not start the one-second power-off. When the menu opens the app receives an F1 release (or an
input-cancel event) and is paused. A plain short POWER press is reserved for Enaga and unused for now.
POWER held one second with F1 up switches off.

As built: the paused app's audio goes on and it gets no events, `update` or `draw`; it is told of the release of
every key and pad press it was given when the menu opens, and of none it was not. An app can open the menu itself
(`open_menu`, `enaga::system::open_menu()`); it opens once the app's callback returns. The menu lists the apps
under `/ENAGA/APPS` by the display name in each package's header (the folder name if the header cannot be read),
then SETTINGS, USB DRIVE (E5) and STATUS (Enaga's status page); UP / DOWN or VALUE move, OK chooses (the running app resumes,
another replaces it through steps 1-5 above), CLR or F1 + POWER resume. With no app running (a crash, a failed
load, a card without apps) Enaga shows the status page, and OK there opens the menu.

Steps 1 and 2 as built: the output fades to silence over 8 blocks (11 ms) while the app's callback still runs, then
the callback is removed and `stop()` called; a new app's output fades in the same way. `stop()` has 3 s
(`APPS_STOP_MS`, checked by the watchdog tick whether or not the main loop is fed, since saving to the card feeds
it); a `stop()` that overruns, hangs or calls `fatal` drops the app as any failure does, and the switch then goes
on to the chosen app (or the power-off goes on, if it was switching off). App icons came in E4 ("App icons in the
menu", E4 step 6, in the log).

## Settings

Built 2026-11-19. Enaga's own settings live in `/ENAGA/SETTINGS.TXT` on the card, one `NAME=VALUE` line each
(`kernel/settings.c`). The plan named the SPI flash; the card is used instead because the flash holds the original
firmware's sound content, which Enaga promises never to write, and a text file can be read, edited or deleted on a
computer. A missing file, line or value leaves that setting at its default. The menu's SETTINGS page shows them:
UP / DOWN choose, LEFT / RIGHT or VALUE change (applied at once), OK or CLR go back and write the file if anything
changed.

| Setting | Values (default) | Effect |
|---|---|---|
| VOLUME | 0-10 (10) | output gain in the audio engine, 3 dB a step, 0 silent; ramps like the fade |
| BRIGHTNESS | 1-10 (10) | the display controller's contrast command (0x81), 30 to 255 |
| PADS | LOW, MEDIUM, HIGH (MEDIUM) | pad sensitivity: a press from 1,600 / 1,000 / 600, released below 3/4 of that |
| AUTO OFF | OFF, 5, 10, 30, 60 MIN (OFF) | switch off (stopping the app normally) after that long with no key, knob, pad press or POWER, unless the app has called `set_busy` |
| SPEAKER | ON, OFF (ON) | the built-in speaker's mute, GP2[8], as the original firmware's SPEAKER MUTE |
| MIDI CH | 1-16 (1) | the channel apps listen and send on by default (`enaga::midi::channel`) |
| MIDI THRU | OFF, ON (OFF) | MIDI IN copied to MIDI OUT (SysEx excepted), merged with the app's own messages |
| MIDI IN | DIN, USB, BOTH (BOTH) | which ports' messages reach apps, and whose MIDI clock the clock follows |
| MIDI OUT | DIN, USB, BOTH (BOTH) | where apps' messages (unless an app picks a port) and MIDI clock out go |
| CLOCK SRC | INT, MIDI, SYNC (INT) | who drives the tempo clock: the app, MIDI clock at MIDI IN, or SYNC IN pulses |
| CLOCK OUT | OFF, ON (OFF) | MIDI clock and transport at MIDI OUT, following the clock |
| SYNC OUT | ON, OFF (ON) | pulses at SYNC OUT, 2 to the quarter note |
| POL IN | RISE, FALL (RISE) | the SYNC IN edge that counts, with the original firmware's meaning of each label |
| POL OUT | RISE, FALL (RISE) | SYNC OUT's pulse: RISE idles low and pulses high, FALL the other way round |
| USB SPEED | FULL, HIGH (HIGH) | HIGH lets a high-speed port run the unit at high speed (USB audio there as UAC2); FULL for computers without a UAC2 driver (Windows before 10 1703); a change reconnects |

The SETTINGS page shows nine rows and scrolls to keep the cursor on screen.

The speaker, as in the original firmware: it plays unless the user has switched it off, the app has muted it
(`speaker(false)`, e.g. while monitoring the built-in microphone, where the original firmware mutes it against
feedback), or headphones are plugged in, which cuts it in hardware (a switched jack: smpltrek-re HW-15, confirmed on
the unit in session 3). Switching it fades the output around the change. Apps can read whether headphones are plugged in
(`headphones()`, GP3[8]: 1 with a plug in PHONES, unaffected by the other jacks, confirmed on the unit); the
status page shows it as `H`.

MIDI IN and MIDI OUT are the stock MIDI CONFIG page's IN FROM / OUT TO. An app's own settings are separate: `<enaga/settings.hpp>` gives it a key/value
store in its data folder (`SETTINGS.TXT`, the same text format), built on the file API, with nothing new in Enaga.

## Memory

DDR is 128 MiB at `0xC0000000`-`0xC7FFFFFF` (hardware.md "Memory").

| Region | Size | Owner |
|---|---|---|
| Enaga code, data, stacks, DMA rings | 4 MiB at `0xC0000000`; 0.1.0 uses about 190 KB plus a 256 KB stack | Enaga |
| App image (code, data, bss) | from `ENAGA_APP_BASE` = `0xC0400000`, as large as the app | app |
| App heap | from the end of the image, rounded up to 4 KiB, to the end of DDR (`ENAGA_APP_LIMIT` = `0xC8000000`) | app (`new`, `malloc`, samples) |
| L1P, L1D, L2 | all cache since E1 (Enaga sets it at start-up); L2 as RAM for apps measured and set aside (log, 2026-11-24) | measured on the unit |

So an app has the whole 124 MiB above Enaga for its image plus heap. For comparison, the original firmware's
image and static buffers take about 21 MiB and its default heap is 64 MiB. App assets live on the card in the
app's directory. Enaga never writes the original sound content in the unit's SPI flash, so restoring the
original firmware stays a single system update.

The bootloader runs from `0xC7020000`-`0xC70B0000` only while it loads Enaga; apps are loaded by Enaga after
the hand-over, so that range is ordinary app heap afterwards. Enaga reads it once at start-up, before any app,
to tell which device it runs on (`kernel/device.c`; the log, "Update files for the Lofi-12 XT and CyDrums").

## What a developer gets (the 1.0 API surface)

Proposal, grouped by service. Names are illustrative until each service exists.

- **App lifecycle:** `init`, `stop`, `update` (main-loop tick), `draw`, `audio`. A manifest with name,
  icon, version, minimum API level, memory and block-size needs.
- **Audio:** block callback (float32, stereo in/out); sample-accurate event scheduling into the callback;
  a CPU-load meter (cycles per block against the budget, shown in the Enaga menu and the log).
- **DSP library:** oscillators, biquad/SVF filters, envelopes, delay lines, interpolating sample players,
  mixers, saturation, resamplers; tuned for the C674x so app authors need not know about SPLOOP or cache
  placement. Placement attributes for hot code and data when L2 RAM is available.
- **Input as events:** pads (press/release with velocity, pressure/aftertouch from the 14-bit panel
  readings, system-owned thresholds and calibration); keys (down, up, long press, F1-shift combinations);
  encoders (delta with acceleration). Keys and LEDs by logical name (`F5`, `pad_led(3)`), never by
  switch-word bit or panel MCU address.
- **Display:** 128 x 128, 4-bit grey, a row-major canvas; Enaga converts to the panel order and sends it by
  DMA. Primitives (lines, rectangles, bitmaps, two or three fonts) and a UI toolkit (menus, parameter
  pages, file browser, dialogs, waveform view) so apps share a look and feel.
- **Storage:** an asynchronous file API with completion callbacks; long file names; directory listing; a
  per-app data directory; WAV load/save; streaming sample playback and streaming recording to WAV; a
  per-app key/value settings store. System settings are Enaga's; apps never see raw flash.
- **Time and music:** tempo clock and transport, MIDI in/out with clock sync, on the DIN jacks and over USB
  (both in E4), and the SYNC jacks.
- **Runtime:** `new`/`delete`/`malloc` on the app heap, `printf` to the log, fast float math, a freestanding
  C++ standard library subset, `enaga::system::open_menu()`.
- **System:** battery and power source, auto-off control (apps report "busy"), the crash screen.

## Enaga itself

- **Drivers:** McASP/EDMA, the codec over I2C, the OLED over SPI with frame DMA, key matrix, encoders, the
  panel MCU link (UART), MMCSD, timers, power; USB0 later. (Settings went to the card, not the SPI flash.)
- **Services:** audio engine, event queue, asynchronous I/O, streaming, settings, launcher/menu, watchdog,
  exception handling (crash screen, return to menu).
- **Enaga menu:** app list (name, icon), switch app, system settings (volume, pad sensitivity, MIDI channel,
  brightness, auto-off, speaker; built in E3 but for icons and MIDI channel), Diagnostics (keys, encoders, pads, LEDs, audio routing, card), CPU load, versions.
- **No isolation guarantee:** the C6748 has no MMU. Apps are native code with full machine access; the goal
  is clean recovery (watchdog, exception handler, crash-loop protection), not sandboxing. Users are told so.

## ABI and packaging

- The boundary is a versioned C function table passed to the app entry, append-only within 1.x; the app
  returns a C callback table. C++ ABIs are not stable across compiler versions; a C boundary is. The
  current table (`include/enaga/abi.h`, version 0) is provisional until 1.0.
- Apps link at a fixed base (no relocation) and are flat images inside a package:
  `/ENAGA/APPS/<NAME>/APP.ENA`, plus (proposal) an optional `ICON` and data. The package header carries
  magic, header size, ABI version, load address and sizes, the entry offset, CRC-32, app version and name.
- C++ is compiled `-fno-exceptions -fno-rtti`. The app runtime (`runtime/runtime.cpp`) provides
  `operator new/delete` over the app heap, `__cxa_pure_virtual`, `__cxa_guard_*` (one context),
  `__cxa_atexit` (a no-op: apps are torn down by discarding memory), and runs the static constructors. This
  GCC emits them in `.ctors`; `.init_array` is handled too.

## Tooling and release

- Toolchain: GCC 13.3 `tic6x-elf` with C and C++ and a freestanding libstdc++ (`tools/build_tic6x_*.sh`).
  Prebuilt for Linux x86-64 with each release from E4 (`tools/package_toolchain.py`, with its source); macOS
  and a Docker image are still to come.
- A project template and build tool, example apps (synth, sampler, step sequencer), an API reference (started:
  docs/api.md, kept complete by `tests/test_api_docs.py`).
- Testing at three levels: a host-native app lab for fast UI work (planned), the SmplTrek emulator running
  Enaga and the app with exact audio, frame and card output, and hardware. Every Enaga service gets
  emulator coverage when it is added; scripted scenarios (press keys, assert samples and frames) gate
  changes. The emulator is a separate open-source project (README.md, "Testing without a unit"). GitHub runs the
  whole suite on pull requests, on main and before a release publishes (`.github/workflows/test.yml`, the
  emulator at a pinned commit; `release.yml` calls it and builds only if it passes).
- Release hygiene: Enaga installs as a normal system update and never writes the bootloader; the original
  firmware can always be restored through BOOT MODE, documented prominently. No Sonicware code or branding.
  Licence: MIT (decided 2026-11-20; FatFs's BSD-style licence fits it).

## Files (E2 design, 2026-11-18)

What E2's file service looks like to an app, and how Enaga runs it. The owner decided the write area, blocking
calls and exFAT on 2026-11-18 (marked **decided**); the rest is the proposal they accepted.

### What existed before E2

FatFs (R0.15a, read-write, 8.3 names only, no exFAT, no clock) over `hal/mmcsd.c`: polled, one 512-byte block per
command, 4-bit bus at 23 MHz, the CPU copying every word. Only the app loader uses it, in 32 KiB `f_read` calls
with the watchdog fed between them. The card's real throughput on a unit is not measured.

### How it runs: one queue, worked in slices in the main loop

There are no threads, so "asynchronous" means Enaga does the work in the main loop between the app's
callbacks. A request (open, read, write, list a folder, ...) goes into a queue; each main-loop pass Enaga works
on the queue for up to a time budget (**proposal:** 2 ms, in chunks of at most 8 KiB per FatFs call), then
returns to inputs, `update` and `draw`. A finished request's completion callback runs in the main context, like
any other event. The audio context never waits for the card: it is interrupt-driven and keeps running whatever
the main loop is doing.

So a 1 MiB sample loads in the background while the screen and controls stay live; the cost is that a load
takes longer than the card alone would (the budget per pass). Later the SD driver can move to EDMA with a
completion interrupt, freeing the CPU during transfers; the API does not change.

### What an app sees

C functions in the host table, wrapped by C++ classes. As built (`include/enaga/files.hpp`): `files::read_all` and
`files::save` are the blocking calls below, `files::load`, `files::list` and `files::File` the asynchronous ones,
and `files::Stream` the streams; there is no `Folder` class. The plan as written:

- **Handles, not FatFs objects.** Enaga keeps the open files in its own memory (an app cannot corrupt them),
  at most 8 at a time per app (**proposal**); everything still open is closed, and every pending request is
  cancelled with no callback, when the app stops (the switching sequence's step 3).
- **Asynchronous calls:** `read(handle, buffer, bytes, callback)`, `write(...)`, `list(path, callback)` (one
  entry per callback, then an end marker), `load(path, buffer, max, callback)` (open, read whole, close: the
  common case). The buffer belongs to Enaga until the callback; the callback gets the byte count or an error.
- **Blocking calls for small files:** `read_file(path, buffer, max)` and `write_file(path, data, bytes)`, which
  stall the main loop (not audio) until done and feed the watchdog. Meant for settings and patches, a few KiB:
  milliseconds. They are what `init()` and `stop()` use, since a request still pending when `stop()` returns is
  cancelled. (**decided:** both blocking and asynchronous calls.)
- **Safe saves:** `write_file` writes `name.TMP`, syncs, then renames over `name`, so a card pulled or power
  lost mid-save leaves the old file or the new one, never half of each.
- **Errors** as small negative codes: no card, not found, exists, full, denied (outside the app's area),
  too many open, card error, cancelled.

### Where an app may read and write

**Proposal:** an app reads anywhere on the card and writes only in its own folder, `/ENAGA/DATA/<NAME>/`
(created on first use; `<NAME>` is the package name, so it survives reinstalling the app), plus the shared
user folders `/SAMPLES/` and `/RECORD/`. Paths are absolute card paths; Enaga refuses a write elsewhere and
`..` anywhere. (**decided**)

### Names and card formats

Long file names: FatFs's LFN support on (`FF_USE_LFN`; a few KiB of code and a 512-byte name buffer), ASCII
and Latin-1 shown as is. Cards: FAT12/16/32 as now. Cards over 32 GB come formatted exFAT; FatFs supports it
(`FF_FS_EXFAT`), and the format's specification has been public since 2019. (**decided:** exFAT from the
start.) No real-time clock is known on the board, so files get a fixed date.

### Card removal

The card-detect pin (GP4[0]) is read every pass. When the card goes, every request fails with "no card", the
open handles become dead (calls on them fail), and the app gets an event; when a card comes back Enaga mounts
it and sends another. An app that was saving keeps its data and can save again.

### Streaming (step 4, built 2026-11-18)

A stream is a file played into the audio context, or recorded from it, through a ring buffer the app gives (a
power of two, 4 KiB or more, from its own heap): `stream_open(path, offset, ring, bytes)` for playback,
`stream_create(path, reserve, ring, bytes)` for a recording that starts with `reserve` zero bytes, then in
`audio()` `stream_read` / `stream_write`, which never wait (a dry or full ring moves what it can and counts an
underrun). `stream_status` gives the state (filling, running, ended, or the error), position, bytes buffered and
underruns; `stream_close(stream, header, bytes)` writes a recording out to the end, then the header over its first
bytes, so a WAV header with the final size goes in the reserved space. Up to 8 streams an app, besides its 8 files.

The ring is single-producer, single-consumer with free-running counters, so the audio side never locks. In the
main loop's file slice, each step of the request queue follows a step of the neediest stream (a playback ring's
free share, a recording ring's full share), one FatFs call of at most a quarter of its ring and 8 KiB. Card
removal fails every stream with "no card"; an app that stops has its streams closed (recordings flushed); a
dropped app's are discarded.

`<enaga/wav.hpp>` parses a WAV header (PCM 8/16/24/32-bit, float 32-bit, WAVE_FORMAT_EXTENSIBLE, other chunks
skipped), reading byte by byte since the format is packed, and makes the 44-byte header for a recording.

Card speed on a unit: one sector a command, reads 2,860 KiB/s and writes 170 KiB/s, short of one recording; with
up to 128 sectors a command (CMD18 / CMD25, ended by CMD12), reads about 7,600 KiB/s and writes 1,800-2,400 KiB/s,
room for dozens of playback streams (192 KiB/s each for 16-bit stereo at 48 kHz) and several recordings.

### Order of work

1. (**Done** 2026-11-18, see the log.) LFN and exFAT on; the request queue and its slice in the main loop; handles; blocking and asynchronous reads, writes
   and listing; the app's data folder; safe saves; card removal. Tested on the emulator with FAT card images
   (the emulator already models the card), including a full card and a removal signalled on the card-detect
   pin (the emulator drives that pin; a card that stops answering mid-transfer is not modelled).
2. (**Done** 2026-11-18, see the log.) The synth saves and loads patches (E2's exit app gets storage).
3. (**Done** 2026-11-18, see the log.) The card-speed page in the CHECK app; the next unit session measures it.
4. (**Done** 2026-11-18, see the log.) Streams and WAV, and multi-block SD transfers for recording.

## E4 plan (2026-11-20)

Scope, as agreed: full MIDI on the DIN jacks and over USB (USB MIDI moves here from E5; mass storage and USB audio
stay in E5), and a UI toolkit that starts small. Steps in order; each ends tested on the emulator where it can be,
and the ones that need the unit collect into a session.

1. (**Done** 2026-11-20, see the log; feel to be checked on the unit.) **Pad pressure.** An `ENAGA_EVENT_PAD_PRESSURE` beside press / release. Derived on the DSP from the normal pad
   stream, as Lofi-12 XT does (XF-23): a press starts a 40-sample countdown and at 1 the raw value becomes the
   baseline; raw > baseline + 200 enables pressure until release; pressure is the mean of the last 9 raw readings
   passed through a steep curve (Lofi's runs 800, 1277, 1401 ... 3200), scaled to 0-127, and sent only when it
   moves by more than 1/127. Use our own curve fitted to that shape rather than Lofi's table. CyDrums sends every
   sample unfiltered (MIDI Channel Pressure, a flood): copy Lofi's change filter, not that.
2. (**Done** 2026-11-20, see the log; each route to be checked on the unit.) **Input selection.** Model it on Lofi-12 XT and CyDrums: a (source, level) pair, sources built-in mic, Hi-Z L,
   dynamic mic R, stereo line, mono line (USB and resample later), levels 0-2, which maps one-to-one onto the
   SmplTrek's REC SRC routes: codec routing plus the pins GP1[2] (mic switch), GP7[14] / GP7[15] (INPUT L front
   end, +10 dB), GP5[11] (INPUT R mic stage) and GP1[3] (line pad). Table: smpltrek-re `docs/01-platform-map.md`
   "Hardware use per product", Audio (XF-21). Keep the stock rule in Enaga, not in apps: the built-in mic is used
   or monitored only while headphones are in (GP3[8] high), in every product, against speaker feedback. The pin
   roles come from the stock code and want a unit check per route (the next unit session, with the PADS check).
3. (**Done** on the emulator 2026-11-20, see the log; the unit to come.) **MIDI on DIN.** UART0 at 31,250 baud 8N1 (smpltrek-re HW-11: PSC0 module 9, PINMUX3 nibbles 4-5 = 2, divisor 372 at
   186 MHz), interrupt-driven receive and transmit rings. A parser for the whole protocol: running status,
   real-time bytes inside other messages, SysEx of any length (delivered in chunks), system common. Apps get
   messages as events with their port, and send through `<enaga/midi.hpp>` (channel messages, SysEx, real-time);
   THRU (input copied to output) and the MIDI channel as Enaga settings, the channel also in the menu. The stock
   MIDI CONFIG rows (IN FROM / OUT TO DIN, USB or both; clock out; active sensing) are the model for which
   settings Enaga owns. Testing: a UART0 model in the emulator (smpltrek-re has none yet; requested through the user, who
   passes it to the agent working there); then a loop through a cable and an outside instrument on the unit.
4. (**Done** on the emulator 2026-11-20, see the log; the unit to come.) **Clock, transport and SYNC.** An Enaga tempo clock that apps follow or drive: internal tempo, or MIDI clock
   in (24 PPQN, tempo derived), or SYNC IN (GP7[8] edges, 2 PPQN); START / STOP / CONTINUE, and Song Position
   Pointer sent before CONTINUE, as Lofi-12 XT does (XF-24). SYNC OUT on GP7[9]: 2 PPQN, 15 ms pulses, polarity
   settings as stock (HW-27). Clock source and clock out as settings.
5. (**Done** on the emulator 2026-11-20, see the log; the unit and the USB IDs to come.) **MIDI over USB.** A USB device stack for USB0 (a Mentor MUSB controller, full speed as stock: HW-12), class
   compliant USB MIDI (bulk endpoints, 64 bytes), same messages and routing as DIN. Built so mass storage and
   audio can join it in E5 as a composite device. The stack is a decision at this step: a TinyUSB port (MIT; it
   has a MUSB driver for other TI parts) or StarterWare usblib as the stock firmware uses (LIB-1; licence to
   check). The emulator would need a USB model or a host-side shim; the unit and a computer test it for real.
6. (**Done** 2026-11-20, see the log: the toolkit, then app icons.) **UI toolkit, first cut.** Small: a list menu, a parameter page (name / value rows on the encoders), a
   confirmation dialog and text entry (patch names), drawn with the existing fonts on `Canvas`, driven from the
   app's events. Then app icons in the Enaga menu (an optional `ICON` in the package). File browser, waveform
   view and anything larger wait for real uses.
7. (**Done** 2026-11-20, see the log.) **SDK.** A project template and a build tool that work outside this repository; unaligned-safe load/store
   helpers; the null-read note; the DSP library prebuilt if TI's licence allows (check that cl6x code calls none
   of TI's run-time library). Getting-started docs from an empty folder to an app on the card.
8. (**Simulated** 2026-11-20, see the log; a person still to do it.) **Exit.** Someone who has not worked on Enaga builds the template app from the docs alone.

## E5 plan (2026-11-21)

Scope: the rest of the hardware, so that 1.0 (E6) freezes an API that covers the whole machine and has been used.
Survey of what E4 left uncovered: the battery (read, ignored), USB mass storage and audio, and SYNC IN polarity.
Left out on purpose: the original firmware's sounds in SPI flash. What is there depends on what was installed last
(a stock update, another product's firmware), so apps could not count on it; apps bring their own samples on the
card. Enaga still neither reads nor writes the flash. Steps in order, smallest and safest first; each ends tested on the
emulator where it can be, and the ones that need the unit collect into a session.

1. (**Done** on the emulator 2026-11-21, see the log; the unit to come.) **Battery and power.** Panel channel 15 is the battery voltage and GP3[7] is high on batteries (smpltrek-re
   "Power management", XF-8, HW-24). Enaga turns that into a level (0-4, the stock threshold tables per BATTERY
   TYPE: alkaline, NiMH, lithium, with hysteresis), a BATTERY TYPE setting, a battery mark on the menu and STATUS,
   and `enaga::system::battery()` for apps (level, or -1 on USB or adapter power). At the lowest level: a warning,
   then a clean switch-off that closes the app's files first, so a fading battery never cuts a card write. The
   thresholds are the stock ones; the voltages behind them want a reading on the unit with each battery type.
2. (**Done** on the emulator 2026-11-21, see the log; the unit to come.) **SYNC IN polarity.** The stock POLARITY IN setting (rising or falling edges, HW-27), and POLARITY OUT for
   SYNC OUT's idle level. Small; the unit with a falling-edge device checks it.
3. (**Done** on the emulator 2026-11-21, see the log; the unit to come.) **USB mass storage.** The card as a USB drive, so apps and samples go on without taking the card out. The SD
   card cannot be used by FatFs and by the computer at once. *Decided (2026-11-21):* a USB DRIVE page in the Enaga menu that
   stops the app, unmounts the card and hands it to the computer until it is ejected (or OK is pressed, which waits for the writes to stop), then
   remounts and goes back to the menu; rather than a drive that appears while apps run (files would fail
   underneath them, and a computer writes whenever it likes). Class: bulk-only transport, SCSI transparent,
   on top of the existing SD driver, added to the USB MIDI device as a composite (TinyUSB's MSC class). Testing:
   the emulator's scripted host speaks bulk transfers already; a host-side check reads and writes a FAT image
   through it. The unit with Windows, macOS and Linux checks it for real, including writing a large file.
4. (**Done** on the emulator 2026-11-21, see the log; the unit to come.) **USB audio.** As stock (HW-18, HW-40): class 1.0, 2 in / 2 out, 48 kHz, 16-bit, isochronous (OUT adaptive,
   IN asynchronous, 1 ms). *Decided (2026-11-21):* what apps see: the computer's audio arrives as a new input
   source (`enaga::system::input(ENAGA_INPUT_USB)`), so `audio()` gets it in place of the jacks; the unit's
   output goes to the computer as well as to the jacks, with no app code. A later step can mix both inputs. The
   codec runs from its own crystal, so the two clocks drift: the stock firmware trims the codec PLL from TIMER64P1
   while streaming; Enaga does the same, or resamples by a fraction of a sample (to decide at the step from
   measurements). Testing: the emulator has no isochronous transfers yet (a request through the user for
   smpltrek-re); the unit plays and records with a DAW.
5. (**Done** 2026-11-22, see the log.) **UI toolkit, second part: the pieces every screen needs**. What a large app written without the
   toolkit had to build for itself shows what apps need. In `<enaga/ui.hpp>`, header-only:
   - `Line`, a line of text built in place without printf, never longer than the screen: text, numbers (with
     width and padding), fixed point ("130.0"), hex, MIDI note names, outside text made drawable (lower case
     raised, characters the font lacks shown as `-`), a part added only if it fits, padding to a column.
     `drawable(c)` says whether the font has a character.
   - `Notice`, a message that clears itself after a moment (1.5 s by default), drawn over the bottom line.
   - The screen's frame: `status_line` at the top with a rule under it, `hint_line` for key hints at the
     bottom, and the constants between them (`body_top`, `body_bottom`) for the widgets' `top` and `bottom`.
   - `bar` and `bar_centred` (a value's place in its range), `meter` (a level, upright or across, with a peak
     mark) and `meter_db` (an amplitude on a dB scale, as a meter's fraction).
   - api.md says LED writes go out only when a level changes, so apps need no copy of their own.
   Tested on the host (tests/ui/host.cpp); `examples/widgets` uses them and drops its own number formatting.
6. (**Done** 2026-11-22, see the log.) **UI toolkit, third part: larger widgets.** A map of the pads as they lie
   (two staggered rows of 8 and 7, not a 4 x 4 grid as first written here), and a `Grid` of cells for banks and
   slots, both with labels, a selection and lit states; a file browser on `List` and the file service (folders,
   back up, a file type); a four-column layout and page tabs for `ParamPage`. Each with a host test and a page in
   an example. The 16-step grid stays with apps: every sequencer draws its own.
7. (**Done** 2026-11-22, see the log.) **What the first outside apps ran into.** A developer writing an app on
   0.2.0 listed what they had to work around: 64-bit division failing to link; no `<string.h>`; no number
   formatting (step 5's `Line`); `ParamPage` without a step size or faster turning for wide ranges, and resetting
   its group when values are swapped; characters missing from the font; and the emulator script's fixed card,
   keys-only input, no way to run an app's `stop()`, and an unstated `audio.wav` format. All but the formatting are
   this step.
8. (**Done** 2026-11-22, see the log.) **Enaga's own screens and the synth on the newer work.** The synth draws
   with the toolkit where it fits (the status line, a `List` of patches, bars, a `Notice`, `Line` for its text)
   and takes pressure from Enaga's aftertouch; the menu, SETTINGS and USB DRIVE pages share the toolkit's frame.
9. **Exit.** On a unit: copy an app over USB DRIVE and run it; play audio from a DAW through the unit and record
   the unit into it; the battery mark falls with the batteries and the unit switches
   itself off cleanly.

E6, 1.0: a review of the whole API before freezing it (names, the C interface, what is provisional), a person's
exit test of the SDK, the pid.codes USB IDs, the Lofi-12 XT and CyDrums run by someone with one, and the public
release.

## 1.0 addition: input gain (drafted 2026-11-24, built 2026-12-11)

`enaga::system::input_gain(db)`, 0 to 59.5 dB on top of the source's and level's own gain, both channels alike
(api.md, "The input"; log, "The app interface's last basics"). Not built: the codec's automatic gain control
(registers 26-31), for recording at a steady level. It could follow as `input_agc(target_db)` if an app asks.

## Phases

| Phase | Content | Exit |
|---|---|---|
| **E0** | C++ toolchain; app-side C++ runtime; package format; loader that runs constructors | a C++ app with globals, virtuals and `new` runs from a package (done) |
| **E1** | Kernel: audio callback, display DMA, event loop, exception handling and watchdog, cache/L2 set-up | device load test: measured audio headroom with caches on (done) |
| **E2** | Audio API and DSP library, asynchronous file I/O, sample loading and streaming | one real instrument app (done) |
| **E3** | Enaga menu, boot policy, F1 escape, app switching, settings | switch between two apps repeatedly on the unit (done) |
| **E4** | Input selection, pad pressure, MIDI on DIN and USB, clock and SYNC, a first UI toolkit, SDK packaging and documentation | an outside developer builds the template app from the docs |
| **E5** | Battery and power, SYNC polarity, USB mass storage and audio | apps copied over USB, audio to and from a DAW, a clean low-battery switch-off, on a unit |
| **E6 / 1.0** | API review and freeze, the SDK's exit test by a person, the USB IDs, the other two devices, release | public release |

## Status

E0 and E1 are complete. E1's kernel, audio engine, display DMA, exception handling, watchdog, key debouncing
and cache configuration ran on a unit in the first session (2026-11-18, results below and in docs/hardware.md);
its exit measurement, audio headroom with caches on, is taken: Enaga's own share is about 3 % of the audio
budget, a computed voice costs about 1,870 cycles a block and one reading samples from DDR about 2,600-2,700.

E2 is complete: its exit app, `examples/synth`, runs on a unit and keeps its patches on the card. E2 brought pads
as press / release with velocity, the DSP library (`include/enaga/dsp`, tested on the host), and `examples/synth`, an eight-voice virtual analogue
synthesizer (emulator-tested; on the unit: 8 % idle, 24 % with eight notes). The library's block functions, and apps' own `*.ti.c` files, are built with TI's
cl6x when it is installed (GCC otherwise); the synth's worst case is 30 % of the audio budget that way and 65 % with
GCC alone (every feature on: sync, ring, chorus, eight voices). The file service is in (the
"Files" section), and the synth saves patches with it; SD writes work on a unit (polled, FIFO primed before
the command; hardware.md "SD card"); the CHECK app measured the card on a unit; streams (playback and recording
from `audio()`) and WAV headers are in, with multi-block SD transfers (on a unit: reads 7,600 KiB/s, writes about 2,000).

E3 is complete: the Enaga menu on F1 + POWER (and `open_menu`), F1 at power-on, the boot policy
(last app, only app, or the menu) with a start-up record, switching apps without a reboot with a fade and a 3 s limit
on `stop()`, display names, the SETTINGS page (volume, brightness, pad sensitivity, auto-off, speaker) in
`/ENAGA/SETTINGS.TXT`, and apps' own settings (`<enaga/settings.hpp>`). On the unit (session 3, 2026-11-19) its
exit passed: switching, the menu, the boot policy, volume, brightness, the speaker and headphone detect behave as
expected. Session 4 found AUTO OFF working (session 3 saw it revert; not reproduced) and set the PADS steps
by feel to 1,600 / 1,000 / 600. App icons are left for E4.

Since E3: one image serves the SmplTrek, Lofi-12 XT and CyDrums (the same board), and the build writes an update
file for each; Enaga tells which it runs on from the bootloader's file name, confirmed on a SmplTrek in session 4.
The other two are untested.

E4 is complete apart from two checks, and is released as 0.2.0 (2026-11-21): pad pressure, input selection, MIDI on
the DIN jacks and over USB, the clock with transport and SYNC, the UI toolkit, app icons, and the SDK (an SDK zip, a
prebuilt toolchain and its source with each release). On the unit (session 5) pad pressure, the menu icons, an app
built from the released SDK, and USB MIDI passed; still to check there are DIN MIDI, the clock and SYNC, and three
of the input routes, which need equipment. The exit test passed as a simulation (a fresh agent with only the
downloads); a person doing it moves to E6. USB uses test IDs until pid.codes grants one.

E5 ("E5 plan"): steps 1-8 are merged (battery, SYNC polarity, USB DRIVE, USB audio, the UI toolkit's second and
third parts, an outside developer's list, the synth and menu on the toolkit) and released as 0.3.0 (2026-11-23).
On the unit (session 6, Windows) USB DRIVE and USB audio work after four rounds of fixes: full speed, the SD
remount, single-buffered bulk endpoints, one isochronous IN packet a frame. Still owed for the exit: a recording
under a heavy app, checklist steps 7, 16, 17, 19 and 22, and the drive's write speed (about 155 KiB/s, now 0.9
MiB/s on a good port). Its card is staged by `tools/unit_card.py`.

Released as 0.4.0 (2026-11-26, log "Version 0.4.0"): the library additions and the API review's fixes, the USB
debug port, USB DRIVE's speed, the faster and prebuilt DSP library, the audio interrupt's share, the build in the
firmware and recording to WAV files. Still owed on a unit besides E5's exit: checklist step 23 (recording and the
channels' timing).

High speed is merged (UAC1 at full speed, UAC2 at high speed, a USB SPEED setting, HIGH by default): MIDI and the
drive (checklist step 24: USB DRIVE 3.0 MiB/s writing, 6.9 reading), UAC2 stereo both ways (step 25), and since
2026-11-29 USB outputs, 18 channels to the computer (`enaga::usb::send`, `outputs()`), as two recording devices
that may run at once: Main, stereo, for any program, and Multitrack, Main and Out 1-8, for programs that open the
device themselves. On the unit (steps 26-31, logs "USB outputs on the unit" to "The gaps were ISOUPDATE") every
start delivers audio and recordings are whole, at about 3 % of the processor for Main, 5 % for Multitrack and 7 %
for both; Windows names them "Line" (its default) and "Digital Audio Interface". Getting there: dead starts were
the SOF's load overlapping the host's token (packets now load on the endpoint's interrupt), gaps were ISOUPDATE
(now off), and one stereo-and-18 interface let Windows switch it under a running stream and blue-screen once (now
two). Left: full speed without ISOUPDATE on a unit, and the full-speed record-while-playing item. Also merged
2026-11-29: the screen in a browser (`tools/screen`, log "The screen in a browser"), tried on a unit.

## Open items

- **Full speed: lost packets with nothing playing (2026-11-28, log "Feeding the IN FIFO on the unit"):** a 30 s
  stereo recording lost every other 1 ms packet in two bursts (2.77 s), the unit counting one a millisecond. Not
  seen in step 29 (four recordings, loaded on the interrupt or on the SOF).

- **Full speed: no recording while playing (2026-11-27, log "UAC2 on the unit"):** on Windows 11 at full speed
  (UAC1), a recording from the unit delivers no audio for as long as anything plays to it, however the streams are
  opened, also across two programs; it resumes when the playing stops. The unit keeps sending IN packets every
  frame meanwhile (`USB_AUDIO_IN` counts, `LATE` 0) and nothing crashes. At high speed (UAC2) the same checks pass.
  Probably as old as USB audio: the branch changed nothing on the full-speed path, and no earlier session played
  and recorded at once. Seen again in step 28 (build 32dc9e2); in step 29 (26095be) recording while playing worked
  four times out of four, loaded on the interrupt or on the SOF. If it comes back: a USB capture of it.

- **The channels' timing (2026-11-26):** a buffer's word 0 is codec slot 1 and word 1 the next codec frame's slot
  0, so a frame's right sample may be taken 20.8 us after its left; the emulator models it so. If it holds on the
  unit, stereo recordings of a mono source have the channels a sample apart (their sum 3 dB down at 12 kHz), and
  the output has the same skew. CHECK's REC page measures it (checklist step 23, `IN LAG`). If it is -1, the fix
  is to pair words 1 and 2 of each buffer rather than 0 and 1 (input and output), on the emulator first.
- **From the code review (2026-11-25, log), left open:** a short SCSI answer stalled while its packet may still be in
  the FIFO (`dcd_musb.c`, with the double-buffered FIFOs of `usb-drive-speed`; settle with a capture of one mount);
  the SPLOOP flag in ITSR when an app is dropped inside an SPLOOP (`start.s`, unknown on the chip).
- **Library additions before the API review (2026-11-24), one branch each:** (1) math: fast functions and libm
  (log, 2026-11-24); (2) a sample player with a WAV loader, a main-to-audio message queue, voice allocation (the
  synth's, made generic) (log, 2026-11-24); (3) step-sequencing helpers (swing, note lengths with their note-offs, probability),
  note names and scales, parameter smoothing (log, 2026-11-24); (4) a limiter and compressor, DC blocker, bitcrusher, and a waveform
  view widget (log, 2026-11-25); (5) host-side DSP testing for app developers, and a small sampler example (log,
  2026-11-25; an app runner on the PC was weighed and left out, since the emulator is public).
- Microsoft's OS 2.0 alternate enumeration could choose UAC1 for Windows 8.1 to 10 1607 automatically (the
  high-speed decision of 2026-11-26, log "High speed: the desk study"); not unless someone asks.

- USB IDs: the device uses TinyUSB's test vendor and product IDs (0xCAFE / 0x4011, `firmware/usb/usb.c`) until
  the pid.codes product ID (vendor 0x1209) is granted. The request is in, and its timing is pid.codes'; releases
  ship with the test IDs until then (0.2.0 did, and its notes say so).

- USB audio: clock drift is handled by resampling (OUT) and packet sizes (IN), not the stock PLL trim; the
  emulator's clocks agree exactly, so drift was only simulated (packets of 47 / 49 frames). Whether a real
  computer's rate against the codec's crystal stays inside the 2000 ppm the resampler allows, and whether it
  clicks, is for the unit (checklist step 21). An app whose callback holds off the USB interrupt for more than
  about 2 ms would still cost packets.
- USB DRIVE: whether each computer's eject sends START STOP UNIT (which closes the
  page by itself) is to see on Windows, macOS and Linux; OK ends it either way, after 2 s with no writes. That
  covers a cache flushed within a second or so of the copy (macOS; Linux desktops mount removable FAT drives with
  `flush`); a computer that holds writes longer would still lose them, so ejecting stays the safe way.
- SYNC polarity: POL IN RISE arms the pin's falling edge, as the stock RISE does, on the reading that the board
  inverts SYNC IN; nothing has shown that on a unit. Only the phase depends on it (by the other device's pulse
  width), not the tempo. A scope on the jack settles it (checklist step 17).
- Battery: the raw thresholds are the original firmware's; their voltages, and whether 30 s at level 0 is a
  sensible time before switching off, want readings on the unit with each battery type (checklist step 19).
- STEP 4 crash (unit session 5): pressing STEP 4 on CHECK's MIDI page once crashed, with USB connected to a
  Windows PC; not repeated on the unit, nor on the emulator (60 s of STEP 4's clock with a host that never reads,
  then 40 random STEP 1-5 presses). The reason was not noted. If it recurs, photograph STATUS before switching off.
- Input routes HI-Z, LINE ST and LINE MONO are unconfirmed on the unit: session 5's source was too quiet (only DYN
  MIC at HIGH moved, to 2-3 per mille). Retest with a line-level signal.
- Lofi-12 XT and CyDrums: the build makes their update files (docs/hardware.md "Installing and recovery"), but
  Enaga has never been installed on either. A first session on one would follow "Checks on a unit" steps 1-11,
  ready to restore it with its official update.
- AUTO OFF: session 3 saw 5 MIN revert to OFF; session 4 could not reproduce it (kept, saved, and switched the
  unit off after 5 minutes), with no change to the settings code between the two images but the save log lines.
  If it comes back, note the status page's `SETTINGS SAVED` / `NOT SAVED` line and `/ENAGA/SETTINGS.TXT`.
- Whether AUTO OFF should apply on USB power too (it does now; `power_on_batteries` could limit it).
- On the unit: power-key bounce; bounce of keys other than STEP 1 (STEP 1 settles within 784 µs,
  smpltrek-re session M1, well inside the 6 ms sampling and two-sample release).
- LED map: 53 addresses known only from the code, 24 seen on another channel of their LED (docs/hardware.md
  "LED map"; smpltrek-re session L1); the level-to-brightness steps. Left/right on the line outputs (headphones confirmed in M1, the inputs in session 1).
- Pad velocity (session 1 found none): now the higher of the first two reports over the PADS threshold, 127 at 3,300 (light
  press about 1,500, hard about 3,400 on the unit). To check by playing on a unit; recorded press curves would
  show whether two reports catch the peak of a hard, fast hit.
- Pad crosstalk (session 1): pressing a pad raises some other pad's reading slightly (0 -> 4, 1 -> 5, 4 -> 2; 2 and 3
  none), never to a press in the synth. Size not measured.
- Pad events: Enaga passes every MCU message on, about 3,930 raw pad events a second at rest, and press / release
  with velocity (press at the PADS threshold, 1,000 at MEDIUM, release under 3/4 of it, velocity as above). Still open: the release threshold, per-pad
  calibration.
- Synth on the unit: measured 8 % idle, 10 % one note, 24 % eight notes (INIT), 25 % SUPERSAW two notes (eight
  voices), no dropouts; the worst case (30 % on the emulator) not yet measured there.
- **DSP library speed (2026-11-26, log "The DSP library's speed"):**
  - GCC 13's tic6x back end pipelines no loop with a float multiply (its SPLOOP pass gives up on them: "We don't
    handle floating point multiplies yet"). Its selective scheduler crashes the compiler, and the list scheduler
    does not overlap the unrolled copies, so each value waits for its whole chain. Inline math in an app's own
    code is therefore slow whatever the library does (exp2 about 85 cycles a value, tanh 190). Fixing that means
    patching the toolchain we build, a project of its own.
  - The SVF runs at 21 cycles a sample under cl6x (its recurrence). Regrouping into a state-space form would cut
    that to about 12, but it rounds the low-cutoff coefficients (1 - 2 g^2 near 1) far worse, so it was not taken.
  - Not yet looked at closely: the resampler (180 cycles an output under cl6x, 128 multiply-adds), the
    compressor, the limiter and the reverb, and libm's tanhf, which cl6x builds slower than GCC.
  - Enaga's own share of a block (log "Enaga's own share of the audio block"): 7,027 to 2,644 cycles on the
    emulator; on the unit about 5,800 with the app stopped (USB DRIVE open), from about 13,000, and about 9,600
    while Windows streams USB audio (log, "Enaga's own share of the audio block"). `memcpy` copies words when it can (log, "Quick
    wins from an outside review").
- Hangs with interrupts disabled (in a kernel handler, or an app that clears GIE) escape the software watchdog. The
  backstop (log "The backstop") catches them with a timer event taken as an exception,
  instead of the hardware watchdog (branch `hw-watchdog`, not merged: once armed it can't be stopped, which rules out
  handing the chip to the original firmware). Tested on smpltrek-re's emulator, which models external exceptions
  since c80389c, and on the unit (session 8, checklist step 32). Still uncaught: the CPU stalled on a
  bus access, and code that rewrites the interrupt controller or TIMER64P2.
- Interrupt stack gap (firmware/start.s): GCC code is held to 16 KiB frames by the build; libgcc (prebuilt, small
  frames) and cl6x-built code are not checked. cl6x is not known to release frames early. An app that needs a
  bigger local array puts it in a static or on the heap.

## Development log

Entries name the SmplTrek reverse-engineering project, now published as [smpltrek-re](https://github.com/seawaffle/smpltrek-re), as "smpltrek-re".
Its commits and working-tree states cited here (bcce9b3, cdd968f, "not yet committed") are from its history
before publication, which the public repository does not contain.

### E0 (2026-11-15)

- `tools/build_tic6x_gcc.sh` builds C and C++ with `--disable-hosted-libstdcxx`; the C compiler's output
  was checked to be unchanged by adding C++.
- The provisional ABI (`include/enaga/abi.h`, `app.hpp`), the app runtime, the package loader,
  `tools/build_app.py` and `examples/cxxcheck`. `tests/test_e0.py` runs packages through the real loader and
  runtime on the emulator's CPU core: the check app's full log matches, ten malformed packages are rejected
  before any app code runs, and heap exhaustion reaches `fatal()`.
- Findings: this GCC emits `.ctors`, not `.init_array`, and `--gc-sections` silently dropped them until
  `app.ld` kept them; the build now fails if a constructor table is discarded. libgcc's 64-bit helpers use
  the C674x `DMV` instruction, which the emulator then lacked (since added there, with a test).

### E1 (2026-11-15)

- The kernel: `start.s` (vector table, a context-saving interrupt entry, IRP return, a resume path for app
  failures), `kernel/irq.c` (CPU interrupt 8 from event 8, EDMA shadow region 1), `kernel/audio.c` (64-frame
  ping-pong rings, one transmit-completion interrupt per block, float conversion, the app's callback in
  interrupt context, cycle accounting against the 496,000-cycle budget), `kernel/apps.c` (mount, load the
  first `/ENAGA/APPS/<dir>/APP.ENA` straight into the app window, host table, events, `fatal()` recovery from
  either context), `kernel/main.c` (start-up, event loop, 50 ms draw, power hold-off) and
  `firmware/build.py` (the ELF and an installable `ENAGA_0_1_0.bin`). The drivers in `hal/` are unchanged
  from the bring-up firmware that first ran on the unit, apart from `gfx.c`, which now draws on a row-major
  canvas and converts to the panel order when presenting.
- Display frames by EDMA: PaRAM 19 sends the 8192 bytes to SPIDAT1, PaRAM 18 drains SPIBUF and its
  completion marks the end; the main loop keeps running while a frame goes out, and a frame still in flight
  delays the next draw. A frame in flight is always allowed to finish, never cut short: the panel's write
  position only wraps after a whole frame, so a partial frame shifts every later one (the emulator showed
  exactly that before the fix).
- CPU exceptions: TSR.GEE enables internal and software exceptions; `nmi_entry` records NRP, EFR, IERR,
  NTSR, SP and B3 and calls `enaga_exception` on its own stack. A fault at a PC inside the app window drops
  the app as `fatal()` does (from either context) and keeps the PC, EFR and IERR for the status page;
  anywhere else Enaga shows the kernel crash screen (silenced, muted, register dump) and waits for the power
  key.
- Emulator results (`tests/test_e1.py`, `tools/emulate.py`): boots with no card and services one interrupt
  per block with no overruns; loads `examples/tone` from a FAT card; STEP 1 gives a 750 Hz sine at exactly
  0.25 on both channels; apps failing through `fatal()` or a CPU exception, from `update` or the audio
  callback, are dropped while audio continues as silence; an exception injected into Enaga's own code shows
  the crash screen. The tone app's audio interrupt peaks at about 1.6 % of the block budget on the emulator,
  which models no caches or bus latency, so this is not a hardware figure.
- Two bugs of one kind, found by the crash tests: the C6000 ABI lets a called function store at `*SP`.
  (1) The interrupt entry saved ILC/RILC at `*SP`, so an interrupt between an inner loop's `MVC` to ILC and
  its `SPLOOP` restored a return address into ILC and the loop ran for billions of iterations; the frame now
  leaves words 0-1 unused (`test_interrupts_preserve_loop_state` fails on the old layout). (2) Stacks started
  at their very end, so the kernel's first call wrote the first word of the app window and the exception
  handler overwrote its own saved NRP; every stack pointer now starts 8 bytes inside its stack.

### E1 watchdog (2026-11-15)

- `kernel/watchdog.c`: TIMER64P0 now has a 10 ms period, and its TINT12 (event 4, the original firmware's tick
  event) reaches CPU interrupt 4, the highest maskable priority. Each tick checks that the main loop has fed
  the watchdog within 1 s and that the app's audio callback has not been running for 100 ms. A hang while an
  app is loaded, starting (constructors, `init`) or stopping is the app's: it is dropped as with `fatal()`
  ("APP NOT RESPONDING", "APP HUNG IN AUDIO") and the kernel loop continues. With no app it is Enaga's: the
  crash screen ("WATCHDOG"). Times come from the time-stamp counter, so the timer's unconfirmed input clock
  only changes how often the watchdog looks.
- A callback that never returns holds the audio interrupt, and handlers run with interrupts off, so the
  watchdog is the one nested interrupt: `audio.c` wraps the app's callback in `irq_nest_begin`/`irq_nest_end`
  (start.s), which save IRP, ITSR and IER, unmask only the watchdog and set GIE. `irq_active` now counts
  handlers, and every abnormal exit from interrupt context (`fatal()`, a CPU exception, the watchdog) goes
  through `irq_unwind`, which unmasks every enabled interrupt again; without that the audio interrupt stays
  masked after a failure inside the callback (checked by breaking it: the audio tests then fail).
- Emulator tests: an app hung in `update`, in the audio callback and in `init` is dropped while audio and
  drawing continue; an injected hang in Enaga's own code shows the crash screen after one second and not
  before; the tick runs at one interrupt per 10 ms. Removing the nesting makes the audio-callback test fail.

### E1 key debouncing (2026-11-15)

- `hal/keys.c` `keys_poll` follows the original firmware's timing (smpltrek-re claim HW-51, "Key timing and
  debounce"): the matrix is sampled every 6 ms, the spacing at which the original samples each key; a press is
  taken on the first closed sample (0-6 ms), a release on the second consecutive open sample (6-12 ms), so a
  one-sample opening while a key is held is ignored. The original applies that release filter only to bits 0-31,
  so its STEP keys turn a one-sample opening into a release and a new press; Enaga filters every key. A press
  shorter than the sample spacing can be missed, as in the original. A first version (take a change at once,
  then hold the key for a guessed 10 ms) was replaced by this before merging. The power key keeps its own
  handling (a one-second hold, which bounce only restarts).
- Emulator tests (`tests/apps/keys` logs every event): a press and a release that each bounce four times at
  0.5 ms give one press and one release; a press is reported within one sample interval; four 3 ms openings
  while STEP 1 is held (9 ms apart, so at least one is sampled) give no release, where releasing on the first
  open sample, as the original's STEP keys do, gives two spurious release/press pairs; a 13 ms press and a
  25 Hz roll give every event.
- The layout change exposed a fragile check in the kernel crash test, which mapped each sampled PC to the
  function at PC - 4; a sample at a function's first packet named the function before it. It now accepts the
  function at either address.

### Panel LED API (2026-11-15)

- The LED map from the smpltrek-re notes (`docs/04-hardware-access.md` "Panel LEDs", `analysis/led_table.py`), restated in
  docs/hardware.md "LED map" with each LED's confirmation on a unit. ABI: `enaga_led` numbers (pads by MCU
  channel; VOL L, VOL R, microphone, VALUE; every key with an LED as `ENAGA_LED_KEY` + its `enaga_key`) and one
  host function, `led(led, red, green, blue)`; a colour an LED lacks is ignored and levels are clamped to 10.
  The C++ layer has `pad_led`, `step_led`, `button_led`, `vol_led`, `mic_led` and `value_led`.
- `kernel/leds.c` keeps the level last sent to each address and sends only changes (5 bytes, about 108 us at
  465,000 baud), writes the row-0 LEDs on all three a-planes as the original firmware does, and never writes the
  29 unused addresses. Calls from interrupt context are ignored, since their bytes could split a message the
  main context is sending. Every LED is switched off at start-up, when an app is dropped (the kernel loop's entry
  with no app) and when one is unloaded.
- The emulator drops what UART1 sends, so the test checks Enaga's per-address cache: `tests/apps/leds` walks every
  LED and the test, whose table was transcribed separately from the notes' (a, b, c) form and checked against
  `led_table.py`, compares all 144 addresses after each step; clamping, the ignored audio-context call and the
  switch-off on a drop are checked too.
- GCC compiled the brightest-of-three into `MAXU4`, which the emulator lacked; MAXU4 and MINU4 were added there
  with a test (smpltrek-re working tree, not yet committed). The C++20 header needed `int(ENAGA_LED_KEY)`, since
  arithmetic between two enum types is deprecated.

### E1 cache configuration (2026-11-15)

- Enaga had relied on the bootloader having configured the caches. smpltrek-re's trace and simulation of BOOT 1.0.17
  (docs/hardware.md "Boot") show otherwise: it leaves L2 all RAM, L1D half cache, MAR 196-198 (48 MiB of the app
  heap) uncached, and does no cache maintenance before branching. The original firmware's configuration comes
  from its own SYS/BIOS start-up.
- The first instructions of `start.s` record the cache registers (into `.data`, since bss is cleared later), write
  back and invalidate L1D and invalidate L1P, so nothing cached from before the jump is relied on. The image
  itself is in DDR at entry: smpltrek-re's code reading shows the bootloader reads flash by EDMA, behind the caches,
  with no L2 cache (docs/hardware.md "Boot").
- `cache_setup()` (`hal/cache.c`), right after bss is cleared: L1D and L2 written back again, L2, L1P and L1D all
  cache (mode 4 each, read back), and every writable MAR (16-255) set: cacheable for DDR only. L1D is all cache
  rather than the original's half, since Enaga uses no on-chip RAM. The log's second line gives the modes and DDR
  MAR bits at entry and after set-up.
- The emulator keeps these registers but models no caches; its own hand-over is L2 all cache with DDR uncached.
  The new test writes the simulated BOOT 1.0.17 state into the registers before the first instruction and checks
  the log (`CACHE 043 8F>444 FF`) and every register afterwards; keeping the bootloader's MAR 17 and 128 fails it,
  as does leaving `cache_setup` out. The cache operations themselves are not observable there (no MMIO trace of
  this block), so their order is reviewed against SPRUFK5A/SPRUG82 only.

### First unit session prepared (2026-11-15)

- `tests/unit/check` (CHECK) is one app for the whole session, since Enaga loads only the first app it finds:
  an AUDIO page (left-only, right-only and both tones, input peaks), a LOAD page (SYNTH, SAMPLE and GRAIN voice
  workloads, 8 MiB sample bank in DDR, cycles per voice and voices that fit) and a PANEL page (key names and press
  counts for the bounce check, encoder positions, pad readings; held keys and pads light their LEDs). Pages change
  on HOME held one second.
- Overloading the callback past its budget took every cycle: the main loop, and so key presses, stopped, and the
  watchdog would have dropped the app. The LOAD page caps itself from the audio side: a block over 90 % cuts the
  voices to fit 85 % (one overrun at the step), which also makes FIT a direct reading.
- Emulator baseline (no caches or bus latency): about 2,500 cycles per voice per 64-frame block for all three
  workloads; GCC's saw + biquad loop is about 39 cycles a frame.
- `tests/test_check.py` runs CHECK on the emulator: the tones' channels, the cap holding with keys still served,
  and a held key's LED. `tools/unit_card.py` stages the update and the app with their SHA-256.
- `tools/unit_dry_run.py` walks the whole checklist on the emulator from the simulated BOOT 1.0.17 hand-over: 139
  checks (status texts, the cache line, block rate, power-off releasing GP4[11], channel separation, the load cap
  per workload, every key's LED, encoders through their GPIO phases, all 15 pads' LEDs) and a screen per step.
  The screens found what the checks could not: the font had no `>` or `%` (both added to `hal/gfx.c`, after `Z`
  so the `?` fallback keeps its index), and PEAK on the LOAD page stayed at the cap's one over-budget block, so
  it was replaced by LOAD in percent. Received audio follows the transmit side's belief: slot 1 reads as left.

### Function keys named F1-F8 (2026-11-16)

- The 2 x 4 function block left of OK / CLR is printed differently on the SmplTrek, Lofi-12 XT and CyDrums, which
  share the panel, so Enaga names it by position: F1-F4 the upper row, F5-F8 the lower (`ENAGA_KEY_F1`-`F8`;
  docs/hardware.md "Keys" maps them to bits and SmplTrek labels). The old names (`ENAGA_KEY_FUNC`, `HOME`, `REC`,
  `PROJECT`, `PLAY`, `STOP`, `MIXER`, `EDIT`) are gone; OK, CLR, the D-pad, STEP and the knobs keep theirs.
- The menu chord is F1 + POWER (func on all three products); BOOT MODE is F4 + POWER, the SmplTrek bootloader's
  HOME. The CHECK app shows the new names and changes page on F4.

### SD error flags and merged audio completions (2026-11-16)

Two bugs reported from smpltrek-re's bring-up firmware (commit cdd968f) had the same pattern in Enaga.
- `hal/mmcsd.c`: the data-phase waits checked only the wanted flag, so a CRC error or time-out in the same
  MMCST0 read as DATDNE, DRRDY or DXRDY passed. They now fail on any error bit (`data_ok`). The emulator
  cannot inject SD errors, so this is a code fix without a test.
- `kernel/audio.c`: the transmit and receive buffers were chosen by the parity of a completion count, and
  completions that arrive while the pending bit is still set merge. Both are now taken from the PaRAM
  addresses (the buffer not in flight). The transmit buffer is chosen after the app's callback, so a callback
  that runs past its block still writes the buffer that is not playing; the same buffer twice in a row counts
  the replayed block in `audio_blocks` and as an overrun. `tests/apps/stall` and
  `test_long_callback_never_tears_a_block` stall one callback for 2.5 and 3.5 blocks: with the old code a
  played block came out half old, half new.
- Enaga's audio runs from the completion interrupt, not a poll, so merging needs interrupts held off for more
  than a block (a callback overrunning, or a long section with GIE clear); the PaRAM choice holds either way.
  The smpltrek-re note about reading EDMA registers before its power module is on does not apply: the interrupt
  is enabled only after audio set-up.

### Session M1 results (2026-11-16)

smpltrek-re's bench session M1 measured on the unit what Enaga had assumed (docs/hardware.md now marks each
as measured):
- The bootloader's cache hand-over matches the simulation, so the unit check's `CACHE 043 8F>444 FF` stands.
- STEP 1 bounces for at most 784 µs: the 6 ms two-sample release filter is ample.
- The panel MCU sends every channel all the time, about 4,192 messages (12,600 bytes) a second, so UART1's
  16-byte FIFO fills in about 1.3 ms. Enaga polled it once per main-loop pass: on the emulator, at 85 % audio
  load on CHECK's LOAD page, polling lost 94 of 840 messages. UART1 now has a receive interrupt (CPU interrupt
  6 <- event 46) filling a 1 KiB ring that `uart1_poll` parses; it may nest in the app's audio callback, whose
  block can last up to 1.33 ms. `uart1_overruns` counts LSR OE. `test_check.py` floods 840 messages at the
  measured rate under that load and expects all of them parsed with no overrun.
- CHECK's PANEL page showed the last pad, which with continuous traffic would cycle through every pad. It now
  shows the pad with the highest reading and pad messages per second, about 3,930 at rest: a direct check of
  the receive path on the unit. The dry run feeds the MCU's continuous stream in step 10 (141 checks).
- Audio (part A, headphones and speaker only): even buffer words play left only and odd words right only on
  headphones, with the same one-word-short first transfer Enaga uses; the speaker plays once GP2[8] is low.
  Line outputs and inputs were not tested (no equipment), and the LED map (part F) was postponed.
- Recorded without code changes: null reads return leftover data and do not fault; misaligned accesses round
  down without faulting; an EMIFA chip-select-0 store with EMIFA not set up is dropped; USB0's bring-up order
  and reserved registers; both SPI flash chips answer `C2 20 18`, and chip 0 has block-protect bits set.

### Synth example and the start of E2 (2026-11-17)

Started ahead of the first unit session, since none of it needs the unit (the emulator is cycle-level, so CPU
load is measured there):
- Pads as notes: `ENAGA_EVENT_PAD_PRESS` (velocity 1-127) and `ENAGA_EVENT_PAD_RELEASE`, sent before the raw
  reading that caused them; `on_pad_press` / `on_pad_release` in `enaga::App`. Thresholds in `kernel/main.c`,
  provisional (see Open items). Tested in test_e1 through the keys app.
- The DSP library, header-only so apps need no build change and the host can test it: `math.hpp` (exp2, log2,
  sin_turns, tan_pi, soft_clip, Random; nothing divides), PolyBLEP oscillators, the trapezoidal SVF, ADSR and
  LFO, a delay line, stereo delay and an eight-line FDN reverb. `tests/test_dsp.py` compiles `tests/dsp/host.cpp`
  with the host g++ and checks accuracy, pitch, filter response, envelope times, delay time and reverb decay.
  GCC inlines float division on the C674x (no libgcc call), and the synth has no double-precision code.
- `examples/synth`: two oscillators with sub and noise, LP12 / LP24 / BP / HP with drive, three ADSRs (amp and
  two assignable), two LFOs (free or key-synced), an eight-slot matrix (sources ENV2, ENV3, LFO1, LFO2, velocity,
  pad pressure, key, per-note random; 13 destinations), POLY / MONO / LEGATO with glide, delay (stereo or ping-
  pong) and reverb, nine factory patches. Modulation runs every 16 frames (3 kHz), the amplitude envelope per
  sample. Pages on F2-F8; the controls were reworked the same day (next entry). Pads are a piano keyboard by their physical rows (docs/hardware.md "Panel MCU").
- Measured on the emulator: reverb and delay alone 16 % of the audio budget; eight voices of INIT 43 %; the
  worst case (both oscillators, sub, noise, LP24 with drive, all eight slots) 67 %. `tests/test_synth.py`
  checks pitch from keys and pads, the worst case under 80 %, knobs, pages, patches, and MONO's note priority.

### Synth controls reworked; an emulator bug in predicated ADDKPC (2026-11-17)

The owner's model for editing, now the synth's: a page holds groups of at most four parameters, one per knob
A-D; the selection buttons under the screen flip between the groups; the D-pad has no job on parameter pages.
F1 is the app's function button, as in the stock firmware (Enaga's menu is the F1 + POWER chord, decision 3,
so F1 alone belongs to the app): F1 + F2 opens PATCH, where VALUE chooses and OK loads. Pushing a knob puts its
parameter back to the patch's value; edited values show dimmer than stored ones. The five-parameter groups were
split (FX gained DELAY ROUTING with the delay's mode and a new delay-to-reverb send; VOICE gained KEYS with the
pad layout and a new STEP velocity).

The rework crashed the synth on the emulator: a value bar's fill ran 22 KB past the canvas and wiped kernel
data. Traced to the emulator, not Enaga or GCC: libgcc's `__c6xabi_divi` issues `[a1] addkpc ..., b3, 4` in the
delay slots of its call to `__c6xabi_divu`, relying on ADDKPC's NOP cycles happening even when the predicate is
false (as BNOP's do). The emulator (smpltrek-re bcce9b3, `core/core.cpp`) drops them for a false predicate, so with
both operands non-negative divi falls into the next packet's `b b5` and returns twice; the caller's loop then
runs with two branches in flight. smpltrek-re's emulator now has the two-line fix (in its working tree after
bcce9b3, not yet committed there), and all 31 tests pass against it; emulators without it fail `test_synth.py`.

### cl6x for apps' inner loops (2026-11-17)

Question from the owner: does GCC limit DSP apps, against TI's compiler? Measured on the emulator (fixed core),
kernels modelled on the synth's loops, one 64-sample block, cycles (GCC -O2 / cl6x 8.5.0 -O3): LP24 filter
4314 / 1407, 32-tap FIR 29461 / 9177, mix 916 / 162, PolyBLEP saw 2885 / 2163, envelope 2715 / 3607. The two give
identical samples. GCC's tic6x backend does no software pipelining (`-fmodulo-sched` changes nothing) and put
nearly all of the float work on the A side, so one multiplier; `-funroll-loops` helps it a lot (FIR 13781, mix
387; synth worst case 67 % to 59 %), and four accumulators in the FIR bring GCC to 8661. cl6x refuses to pipeline
a loop with branches in it ("Loop contains control code"), so its gains depend on writing loops with selects.

Building Enaga itself with cl6x would not help: its own share of an audio block is about 6,000 cycles (1.2 %).
The time is in the app's DSP, which apps compile. So the app build now takes `*.ti.c` files to cl6x when it is
installed (`tools/paths.py` TI_CGT: `ENAGA_TI_CGT`, else the newest `~/ti/ti-cgt-c6000_*`; `none` to switch it
off): far data model (apps have no data page pointer), function subsections for `--gc-sections`; `runtime/app.ld`
takes `.text:NAME` and drops cl6x's `.TI.*` and `__TI_*` sections. The same file builds with GCC when cl6x is
absent, and exports plain C functions. Everything else gains `-funroll-loops`. The owner preferred not to tie
developers to library functions: any app can put its own loops in a `.ti.c` file.

The synth's voice loops (oscillators, noise, filter) moved to `examples/synth/voice.ti.c`. Timed per stage with
TSCL in the worst case (GCC alone / cl6x): oscillators and noise 28.3 % / 6.3 %, filter 6.6 % / 3.0 %, modulation
8.3 %, amplitude and pan 5.8 %, reverb 9.4 %, delay 1.4 %; worst case 63 % / 37 %. Getting there took a
branch-free oscillator: the phase as a 32-bit fraction of a turn (wrapping by itself, top 24 bits as the float
phase) and a PolyBLEP that computes both corrections and selects one. With branches cl6x managed only 23 % for the
oscillators. The noise now has its own xorshift state. The emulator's packet-sampling profiler under-counts code
with many NOPs (GCC's), so the per-stage figures come from TSCL reads in a scratch copy. New test: the cl6x and GCC
builds of the synth give identical samples (skipped without cl6x). 32 tests pass.

### The DSP library on a C core built by cl6x (2026-11-17)

The owner wants app writers free to write their own DSP and still get a fast product easily, so the library is now
three layers, all optional: the maths (`include/enaga/dsp/math.h`, static inline C, written with selects so that
loops using it can pipeline; `math.hpp` wraps it); a C interface (`include/enaga/dsp.h`) with plain state structs,
per-sample steps (inline) and block functions; and the C++ classes, now thin wrappers whose state is the public C
struct, with block methods added (`Svf::process`, `Svf::cascade`, `OnePole::process`, `Envelope::render`,
`Random::add_noise`). The block functions live in `runtime/dsp/*.c` and `tools/build_app.py` builds them into
`build/dsplib/{cl6x,gcc}/libenaga_dsp.a` (cl6x when installed), rebuilt when a source, a header or the script
changes, and links the archive into every app. Every cl6x loop pipelines (oscillators ii 3-9 per sample, SVF 21,
envelope 15-17, buffer arithmetic 1-6).

The envelope renders without branches: attack, decay and sustain share one loop that selects between the attack
and decay updates (decay and sustain are the same update), release clamps at zero. The oscillator keeps the 32-bit
phase; its PolyBLEP selects for cl6x and branches for GCC (the same arithmetic): GCC was slower with the selects.
`Svf::cascade` runs two filters in one loop so the stages overlap: two separate calls cost the LP24 filter 6.0 %
of the budget against 4.5 %. Host tests check each block function against the per-sample code bit for bit
(they caught deliberately wrong envelope and one-pole code).

The synth uses the library again (`voice.ti.c` is gone): worst case 36.3 % with cl6x (oscillators and noise
6.4 %, filter 4.5 %, amplitude 3.1 %) and 57.6 % with GCC alone, better than the old header-only 59 %. The test
that both builds sound the same now aligns the two captures at their first sound: they matched sample for sample
but three blocks apart, because the main loop, which hands the keys to the engine, runs slower when the audio takes
more of the CPU. 32 tests pass.

### Delay and reverb as block functions (2026-11-17)

`enaga_stereo_delay` and `enaga_reverb` (C state and block functions in `runtime/dsp/effects.c`; the C++ classes
wrap them, with their memory on the app heap as before) and delay-line block reads and writes. Both effects work
in chunks no longer than their shortest delay (the stereo delay's 16-sample minimum, the reverb's first diffuser,
149 samples at 48 kHz, capped at 64): everything a chunk reads was written before it, so each chunk reads its
lines, computes and writes after, which gives the per-sample results and keeps loads and stores of one buffer out
of the same loop. The reverb's eight damping one-poles run side by side in one loop, and the Hadamard transform is
written out. All of the effect loops pipeline under cl6x except the chunk loops, which call functions.

The host test keeps the old per-sample delay and reverb as references and compares bit for bit over uneven block
sizes, setting changes, ping-pong and 22.05 kHz. Its first version never brought the gliding delay time near the
16-sample minimum and so missed a deliberately too-long chunk; it now holds the shortest time long enough.
cl6x subsections constant tables (`.const:NAME`), so `runtime/app.ld` places `.const:*` and the other data
subsections.

Synth worst case (GCC alone / cl6x): reverb 9.4 % to 4.3 % / 1.3 %, delay 1.4 % to 1.2 % / 0.4 %; the whole worst
case 52 % / 27 % of the audio budget. 32 tests pass.

### Biquads, FIR, wavetables and modulated delay reads (2026-11-17)

The building blocks the Open items listed, as block functions in `runtime/dsp` with C++ wrappers:
`enaga_biquad_*` / `Biquad` (direct form I; `enaga_biquad_design` gives the Audio EQ Cookbook's eight shapes; a
two-stage cascade like the SVF's), `enaga_fir_*` / `Fir` (the app's taps; a history of length - 1 + 64 floats on
the app heap), `enaga_wavetable_add` and `_morph_add` on the oscillator's phase (`Oscillator::table_add`,
`morph_add`; tables of 2^bits samples and a guard sample, band-limiting left to the app), and
`enaga_delay_read_linear` / `DelayLine::read_linear` (a per-sample delay array, every delay[i] >= i). `Memory`
moved to `math.hpp` so filters can use it.

The biquad design computes 1 - cos w as 2 sin^2(w / 2): the plain form lost 1e-4 of gain at 1 kHz to cancellation,
and would lose about 10 % at 50 Hz. The FIR computes eight outputs per pass over the taps, eight sums in flight
against the adder's four-cycle latency, each summed in tap order, so the results match the plain loop. cl6x puts
switch tables in `.switch:NAME` sections; `runtime/app.ld` places them. The cl6x library calls C6000 EABI helpers
(`__c6xabi_divf` for float division, `__c6xabi_fixfu`), which libgcc provides under the same names; nothing from
TI's run-time library.

Host tests: each block against a per-sample loop bit for bit (uneven block sizes, in place, FIR lengths 1 to 150
across the 64-sample chunk), biquad responses at their defining frequencies (30 Hz included), the wavetable
against sin to 2e-6 and backwards; deliberately wrong FIR, delay, wavetable and high-pass code was caught.
Emulator, one 64-sample block, cycles (GCC / cl6x; the same samples): biquad 1699 / 628, two in series 3032 / 664,
FIR 16 taps 3269 / 1071, 128 taps 20559 / 6223, wavetable 1226 / 315, morph 2155 / 397, modulated delay read
1180 / 306; for comparison the SVF 1444 / 1395. 32 tests pass.

### The synth's modulation in blocks across voices (2026-11-17)

Profiled per voice and control step (cl6x build), the modulation was 8.5 % of the budget: envelopes, LFOs and the
matrix 2.7 %, pitch 3.2 % (five exp2 and two divisions), filter coefficients 2.3 % (tan_pi and two divisions),
all scalar GCC code. GCC inlines float division (RCPSP and two refinements, not a libgcc call), so the cost was
long serial chains. `Engine::control_step` now runs the scalar part voice by voice, gathers the exponents
(LFO rates, both oscillators, cutoff), the frequencies to invert and the filters' g and k into arrays across the
eight voices, and converts them with new library block functions: `enaga_exp2_buffer`, `enaga_tan_pi_buffer`,
`enaga_reciprocal_buffer`, `enaga_svf_coefficients_buffer`. `render_voice` keeps only the audio.

`enaga_reciprocal` (math.h): 1 / x by three Newton steps from a guess made of the bits, relative error under
2e-7, only multiplies and adds. A division in a loop is a call under cl6x, which stops it pipelining; the
reciprocal also gives the same bits under both compilers, where GCC's estimate-based division and cl6x's exact
routine can differ in the last place. `tan_pi` and `SvfCoefficients::from_g` use it, so scalar and block forms
agree exactly. cl6x pipelines exp2 at 7 cycles a value, tan_pi 16, reciprocal 5, but its pipelined exp2 and
tan_pi loops need ten iterations: eight cutoffs went through the plain fallback loop (1,000 cycles a step), so
the synth converts sixteen. Accumulating the matrix into the `Control` struct's array cost 30 % more than a
local array (the stores might alias the settings).

Result, worst case: cl6x 27 % to 25 % (modulation 8.5 % to 6.4 %: block math 1.2 %, the scalar part 5 %); GCC
alone 52 % to 55 %, since GCC's code for the buffer loops is poor (above) and the padding doubles its tan_pi work.
A four-way interleave for GCC and -O3 did not help. 32 tests pass.

### No float division in the library's C code; the emulator agent's GCC notes (2026-11-17)

From smpltrek-re's emulator work: GCC 13.3 for tic6x divides floats by a reciprocal estimate (RCPSP, refined
twice), not exactly, so its quotients can be a unit in the last place off the host's, and cl6x's exact
`__c6xabi_divf`; the estimate's bits are not yet checked on hardware either. `-fno-reciprocal-math` would make
GCC exact at a cost. The library's C code (built by either compiler) no longer divides: the biquad design, the
one-pole coefficient and the reverb's gains use `enaga_reciprocal`, the effects' rate scale a constant
reciprocal, so cl6x and GCC builds give the same coefficients by construction and the cl6x library calls no
division helper (only `__c6xabi_fixfu`, an exact conversion). Apps' own C++ still divides the GCC way, the same in
both builds. The same note: `_smpyh`, `_smpyhl` and `_smpylh` from GCC's `c6x_intrinsics.h` emit plain SMPY
(wrong halves); Enaga uses none, and should write half selection in C, `(x >> 16) * (y >> 16)`. And the emulator
gains about 30 instructions GCC can emit (MPYH and family, saturating arithmetic, the packed ADD2 / SUB2 / ADD4 /
MAX2 / SWAP4) in smpltrek-re's working tree, not yet committed: rebuild the emulator and rerun the tests after that
commit. 32 tests pass.

### Synth: chorus, unison, hard sync, ring modulation, LFO fade-in (2026-11-17)

The owner kept `synth-modulation` (cl6x 25 %, GCC alone 55 %) and asked for these five, offered after the synth's
first version. Ten parameters, added at the end of the table so earlier numbers (and patches) stay: OSC MOD
(SYNC, RING) on the OSC page, FADE on each LFO, CHORUS (RATE, DEPTH, MIX) first on the FX page, UNISON (VOICES
1-4, DETUNE in cents at the outermost voices, SPREAD) on the VOICE page. Three patches show them: SYNC LEAD (OSC 2
alone, synced, ENV2 sweeping its pitch, vibrato fading in), SUPERSAW (four voices, chorus), RING METAL.

- Chorus: `enaga_chorus` / `Chorus` in the library, two lines read at 8 ms +-5 ms swept by a sine, the channels a
  quarter turn apart, on `enaga_delay_read_linear` in 64-sample chunks (the depth is capped so every delay stays
  over the chunk). In place; the synth runs it on the voices before the delay, and with MIX at 0 only feeds its
  lines, so turning it up plays nothing stale. 0.6 % of the budget.
- Hard sync: `enaga_oscillator_sync_add` / `Oscillator::sync_add`. Every jump, the restart's and the wave's own
  (and a pulse's falling edge, also when it falls in a restart's sample), gets the two-sample PolyBLEP correction
  -J/2 (1 - a)^2 now and J/2 a^2 on the sample before; the loop runs a sample ahead so the output stays in step
  with `enaga_oscillator_add` (`carry` holds the sample in hand). The master is read, not moved; a silent master
  moves with `enaga_oscillator_advance`. A loop per wave written out by a macro: cl6x would not inline a generic
  helper (it emitted calls, which stop pipelining), and the per-wave copies pipeline at 12 (saw), 24 (pulse) and
  15 (triangle) cycles a sample; sine, with three sin_turns a sample, does not pipeline. Branch-free for cl6x,
  branching around the restart for GCC, the same arithmetic: the cl6x / GCC test now runs with sync, ring and
  chorus on and still matches sample for sample.
- Ring: OSC 1 x OSC 2 (`enaga_mix_product`) into the mixer. With sync or ring on, the two oscillators render to
  their own buffers.
- LFO fade-in: a per-voice linear ramp from note-on over FADE, multiplying both LFOs' outputs.
- Unison: a note takes VOICES voices (POLY: allocated as usual, so polyphony divides; MONO / LEGATO: voices 0 to
  N - 1), each at its place -1..1 for detune and pan, from random oscillator phases (one phase would make them
  one), gain 1 / sqrt(N).

Host tests: the chorus against a per-sample reference on `DelayLine` (and in place, two rates); the synced
oscillator without restarts equal to `render_add` (saw and pulse), equal over block sizes, periodic at the
master's period, smoother than naive sync, a sine following the exact synced phase with restarts between
samples, and a pulse's mean matching the continuous wave's at two ratios (the edge 0.7 and 0.07 of a sample
before the restart). Deliberately wrong code at each jump correction, the restart's phase and the chorus's
quadrature was caught; the first versions of the tests missed the restart phase (restarts on whole samples) and
the edge-before-restart terms, so the last three checks were added. Emulator tests: sync makes OSC 2 a fourth up
play at OSC 1's pitch; ring sounds with both oscillator levels at 0; a centred voice is identical left and right
until the chorus is up; three unison voices a note, in tune; a square LFO on pitch an octave up at once, and
barely moved a quarter second into a 19 s fade.

Worst case, now with sync, ring, LFO fade and chorus on: cl6x 30 %, GCC alone 65 % (oscillators 10.2 % / 28.7 %;
the first, branchy sync loop took cl6x to 35 %). 34 tests pass.

### GPIO enabled at start-up; a GCC stack hazard under interrupts (2026-11-17)

Enaga now enables GPIO (PSC1 module 3) itself, before the power hold, as the original firmware's board set-up
does. The bootloader leaves it on (smpltrek-re's own firmware, which never enables it, drove the power hold and
read keys on a unit in session M1), so on a unit nothing changes; it lets Enaga start from the power-on state the
emulator's panel (`stock_ui.py`) uses, so the panel runs Enaga with no wrapper:
`stock_ui.py --firmware build/firmware/ENAGA_0_1_0.bin --card <card with /ENAGA/APPS/...>`. It runs at about
0.5-0.6x real time on the development host, so its sound breaks up.

The smpltrek-re emulator work found that tic6x GCC 13.3 at -O2/-O3/-Os can raise SP (release the frame) a few
cycles before a function's last reads of a local array; an interrupt there, pushing onto the interrupted stack,
overwrites the array. Reproduced in Enaga: `tests/apps/stack` calls such a function (`addk 72, b15` in the same
packet as the last store, two loads after) 2 million times under audio interrupts: 6 wrong results. Their
suggested fix, `-fno-schedule-insns2`, costs too much here (synth worst case cl6x 30 % -> 40 %, GCC alone
65 % -> 104 %: it is GCC's scheduler for this VLIW CPU). Instead each interrupt vector first moves SP 16 KiB
down, and back on return (one instruction each, in slots that were NOPs), so a just-released frame is not
written; the build makes any GCC frame over 16 KiB, a VLA or alloca an error (the largest today is the reverb's
2,824 bytes). After: 0 wrong, regression test in test_e1. The C interrupt handler was already entered through an
assembly stub saving the registers GCC needs (their other note: GCC ignores `__attribute__((interrupt))`). 35
tests pass; the unit dry run passes 141/141.

### The main loop sleeps between interrupts (2026-11-17)

From the emulator agent: the emulator ran Enaga slowly mainly because `kernel_loop` never slept. Each pass now
ends with IDLE; the audio block (every 1.33 ms), UART1 (each panel MCU byte, about 12,600 a second on the unit)
and the timer (10 ms) wake it, so a pass still runs at least 750 times a second, faster than the original
firmware's 1 ms encoder poll. Work an interrupt leaves after a pass's polls waits at most one audio block; the
UART ring holds 80 ms. Measured in the panel (`stock_ui.py`, compiled blocks), synth with four notes held:
0.27x real time before, 0.81x after. The whole test suite went from 265 s to 109 s. Checked: 35 tests (watchdog,
keys, pads, display DMA among them) and the unit dry run (141/141) pass; in the panel with the MCU stream off
(audio the only regular wake), 27 fast detents on a knob (2 ms a phase) all counted. On the unit it also lowers
power draw. `update` is no longer called flat out: background work in it gets at least 750 calls a second.

### tools/panel.py (2026-11-17)

`tools/panel.py [app_dir ...] [-- panel options]` builds the firmware and apps (examples/synth by default), writes
them to a fresh 64 MiB card image and starts the smpltrek-re emulator's web panel (`stock_ui.py`) on Enaga's update
file, so apps can be played live with the display, controls and sound. Panel options go after `--` (some take
paths, so they can't be told from app directories otherwise). Tried with the synth and the tone app.

### First start on a unit: a watchdog crash (2026-11-18)

The first Enaga run on a unit (unit-session-synth build, d62587f2...): the install worked; the splash went by
quickly, the status page showed `NO /ENAGA/APPS` for under a second, then the kernel crash screen with WATCHDOG
(its six lines all zero, as they are for any watchdog crash: they are filled only by CPU exceptions). So
interrupts were still taken (the watchdog runs in the timer interrupt) while the main loop stopped feeding it for
a second. Not seen on the emulator. The watchdog's crash screen now shows where the main loop was: IRP when it
tripped (the interrupted code), the loop's stage (1 inputs, 2 update, 3 power key, 4 display DMA poll, 5 draw,
6 present, 7 idle), passes, interrupts taken on CPU interrupts 4 (timer), 6 (UART1), 8 (audio), audio blocks.
Two diagnostic images in `build/unit-diag/`: A as built, B without the main loop's IDLE.

Diagnostic image A's crash screen (2026-11-18): PC `C00082DC` (the branch after the main loop's IDLE, stage 7: the
loop was parked as designed), 88 passes, 103 timer ticks, 12,715 UART1 interrupts, **658,339 audio interrupts**
for 761 audio blocks (the right count for the second). An interrupt storm on the EDMA's shadow-region-1
interrupt: `audio_isr` clears only channels 0 and 1 and then writes IEVAL, which raises the interrupt again while
any other channel is pending and enabled. Enaga never reset IER, and the bootloader, which copies Enaga by EDMA,
evidently leaves such a completion behind; the emulator starts the EDMA clean, so it never showed. Reproduced on
the emulator by simulating that hand-over (one finished transfer on channel 20, pending and enabled): 2.46 million
interrupts for 1,382 blocks. Fix: audio's EDMA set-up clears every interrupt enable (IECR, IECRH) and every
pending completion (ICR, ICRH) before enabling its own; then one interrupt per block. Regression test in test_e1
(fails without the fix). The idle was not involved; image B was not needed. 36 tests, dry run 141/141.

### First unit session: results (2026-11-18)

Image 9ebb7e07 (the EDMA fix above), CHECK app and synth; every step of docs/hardware.md "Checks on a unit" passed:

1. Install and start: status page with `NO /ENAGA/APPS`, stays up. 2. `CACHE 043 8F>444 FF`, as M1 measured.
3. Audio with no app: status 0, about 46,000 blocks in a minute (750 a second), peak load 3.8 %, 0 overruns.
4. Power: off after a one-second hold, nothing on a short press. 5. The CHECK app starts.
6. Channels: left and right as expected. 7. Input: IN L and IN R follow their jacks.
8. Load with caches (LOAD page; idle 2.5-3.5 %):

| Workload | 16 voices | 64 | 128 | CAP | Cycles a voice (large counts) | Fit at 90 % |
|---|---|---|---|---|---|---|
| SYNTH | 8.7 % | 26.9 % | 50.3 % | 228 voices, 85.9 % | 1,868 | 230 |
| SAMPLE | 12.1 % | 36.2 % | 69.0 % | 163 voices, 85.3 % | 2,592 | 170 |
| GRAIN | 11.5 % | 37.2 % | 70.2 % | 160 voices, 87.0 % | 2,690 | 166 |

   The emulator (no caches) gave about 2,500 cycles a voice for each: computation runs about 25 % faster on the
   unit, and reading samples from DDR costs about 40 % more than computing. Per-voice figures fall with the count
   because Enaga's own share, about 13,000 cycles a block (3 %), is spread wider.
9. Keys and LEDs: every name, count and LED right. 10. Encoders one count a detent; pads: MCU messages at the
   expected rate, at rest RAW 1-2, pressed about 1,500 (light) to 3,400 (hard); crosstalk as in Open items.
11. Synth: starts; load 8 % idle, 10 % one note, 24 % eight notes, 25 % SUPERSAW two notes (eight voices); no
   extra notes, no crackle or dropouts; no velocity response (Open items).

Also confirmed on the unit: GPIO enabled by Enaga, the interrupt stack gap and the idling main loop (keys,
encoders and pads all right with it).

### Pad velocity from two reports (2026-11-18)

Session 1 found no velocity response: velocity was the first report over the 800 threshold, and a pad's reading
rises over several 3.8 ms reports, so that report was nearly always just over 800 (velocity 1-10); full scale was
also 12,000 where a hard press reads about 3,400. Now the press is sent at the pad's next report, with velocity
from the higher of the two, 1 + 126 (peak - 800) / 2,500, 127 from 3,300: at most 3.8 ms later. A tap released by
that next report still gives its press, then its release. Tests send each press as two reports, as the MCU's
stream does. 36 tests, dry run 141/141. The synth's VELO (VOICE page, 50 % by default) sets how much velocity
changes its volume.

### The file service, step 1 (2026-11-18)

As designed in "Files": `firmware/kernel/files.c`, the app's side in `abi.h` (14 host functions, error codes,
`ENAGA_EVENT_CARD`) and `<enaga/files.hpp>` (free functions, a `File` that closes itself, callbacks as member
functions, `App::on_card`).

- FatFs: long names with UTF-8 paths (`FF_LFN_UNICODE 2`), exFAT, `FF_FS_LOCK 12` (a file open for writing cannot
  be opened again or replaced). `firmware/hal/ff_unicode.c` replaces FatFs's ffunicode.c: code page 437 from
  Python's codec, upper-casing for ASCII, Latin-1, Greek and Cyrillic. exFAT's 64-bit division brought libgcc's
  unwinder into the link through its unwind tables; their personality routines are stubbed (`abi_stubs.c`).
  The firmware grew from 60 KiB to 95 KiB.
- The queue runs in the main loop after `update` (crash-screen stage 8), 2 ms a pass, 8 KiB per FatFs call; the
  loop does not idle while requests remain. A 1 MiB load spans about 40 passes on the emulator.
- When the app stops, its handles are closed after `stop()` (which may still save) and its requests dropped
  without callbacks. When it is dropped (possibly from an interrupt, possibly mid-FatFs-call), the next pass
  discards everything and remounts.
- `tools/card.py` (with `tools/cardtool.c`) builds FAT and exFAT images and reads files back through Enaga's own
  FatFs; the firmware starts apps from both.
- `tests/test_files.py` runs `tests/apps/files` four ways: a FAT card with a removal and reinsertion on the
  card-detect pin; exFAT; a nearly full card (writes report FULL, removing the partial file frees room); an app
  dropped with a load pending (no callback afterwards, card intact). About 60 checks a run: safe saves replacing
  a file without leaving .TMP, the .TMP fallback, the write areas and refused paths, eight open files and a
  ninth refused, case-insensitive names, a close cancelling queued reads, calls from audio() refused.
- Not covered on the emulator: a card that stops answering mid-transfer (the emulator only drives the
  card-detect pin), and the SD driver's real speed. 40 tests pass; the unit dry run passes 141/141.

### Synth patches on the card, file service step 2 (2026-11-18)

The synth's PATCH page (F1 + F2) lists the twelve factory patches, then sixteen user slots, U1-U16. OK loads the
chosen entry; F1 + OK saves the sound into a user slot (on a factory patch it says USER SLOTS ONLY), under the
name of the patch it was edited from, so U3 shows "U3 BRASS". The sound when the app stops, switching off
included, goes to LAST.SYN with the patch it came from, and the next start restores both (knob pushes still go
back to that patch's values). Loading a patch now also silences held notes, since the voice mode may change.

- Files in `/ENAGA/DATA/SYNTH/`: "USER 01.SYN" to "USER 16.SYN" and LAST.SYN, written with `files::save` and read
  with `files::read_all` (the blocking calls: a few hundred bytes each). The format is in `patches.hpp`: a
  26-byte header (magic, version, value sets, parameter count, list entry, name) and int16 values by parameter
  number. Parameters keep their numbers, so an older file with fewer loads with INIT for the rest; values are
  clamped to their ranges. The slots are scanned at start and on each card event.
- `test_synth.py` saves into U1, loads an older ten-parameter file from U2, BRASS and U1 again, switches off by
  the power key and checks the card's files byte for byte, then boots from that card and finds the sound and
  its patch restored. The card is made by `tools/card.py`, since the names are long. 41 tests pass.
- Not done: naming a patch on the unit (there is no text entry yet; E4's UI toolkit), a confirmation before
  saving over a full slot, deleting a slot.

### Card speed page, file service step 3 (2026-11-18)

CHECK's fourth page, CARD: STEP 1 writes a 4 MiB file to `/RECORD/CHECK.BIN` in 32 KiB requests (four queued),
reads it back the same way, then makes 256 reads of 4 KiB at random offsets (seek, read, one at a time), and
removes the file. It shows KiB/s for each, scattered reads a second, and the 48 kHz stereo streams READ's rate
would feed; results go to the log too. It measures what an app gets through the queue (2 ms a pass in the main
loop), not the bare driver. On the emulator, which models no card timing, it runs to the end (about 8-9 MiB/s;
meaningless for the unit). Step 11 of docs/hardware.md's checklist.

- **Bug found and fixed:** `sd_read` and `sd_write` take only word-aligned buffers, and FatFs transfers whole
  sectors straight in the caller's buffer, so any read or write whose whole sectors fell at an unaligned address
  (a read from offset 314, a save from an odd pointer) failed with CARD ERROR. Step 1's tests read from offset 0
  into `new` memory, so they never hit it. `hal/diskio.c` now passes such sectors through an aligned 512-byte
  buffer, one at a time (aligned transfers are unchanged). `tests/apps/files` checks a save from an odd pointer
  and a read into one (`unaligned`; it fails with -7 without the fix).
- Not in the unit dry run: its staged card is 4 MiB, too small for the test file. 42 tests pass; the dry run
  passes 141/141.

### Unit session 2: the card test stopped CHECK (2026-11-18)

STEP 1 on CHECK's CARD page dropped the app as APP NOT RESPONDING (the main-loop watchdog, 1 s), before any
result: the first time Enaga wrote to a real card. The SD driver writes one sector per command and waits for each to
program (CMD13 until tran, up to 1 s), and a FatFs call writes up to 16 sectors, so a card slow to program, or
one never reported back in tran, holds the main loop past the watchdog; the watchdog blames the app, though the
time is Enaga's. On the emulator a sector programs at once.

- The driver now calls `sd_wait_hook` while it waits, and the file service sets it to `watchdog_feed`: every
  wait stays bounded by the driver's own time-outs, so a slow card gives a slow pass and a failing one an error.
- The driver keeps its last read / write failure (`sd_io_error`, and MMCST0 or, for -6, the card status) and the
  slowest one-sector write; the file service logs `SD ERR <code> <word>` on a disk error and `SD SLOW <n> MS` for
  each new slowest write over 50 ms.
- CHECK stops itself (`fatal`) when the card test fails, so the status page shows those lines.
  `test_check.py` covers that path with a card too small for the test file. 43 tests; dry run 141/141.
- Which it was (slow programming or a status the driver misreads) is for the rerun to show. If writes are slow,
  multi-block writes (CMD25), which cards are built for, are the next step for the driver.

Second try (same day): CHECK stopped with CARD TEST FAILED, `CARD CARD ERROR` and no `SD ERR` line, so FatFs
failed with something other than a disk error (an inconsistent FAT gives FR_INT_ERR); after it every boot showed
CARD ERROR, while a PC still reads the card. The write path had never run on hardware, and how it orders the
data and the command is in doubt: TI's CPU write sequence, as read here, fills the FIFO before the command; the
driver sends the command first, and the emulator models the latter (a write to the FIFO before the command
faults there once DCLR has raised DXRDY). Neither is confirmed, so the next build measures instead of guessing:

- `sd_write_mode` chooses the sequence (0, the old one, stays the default; 1 fills the first 64 bytes before
  the command, then waits for MMCST1 FIFOEMP before each further 64).
- With `/ENAGA/SDTEST.BIN` on the card (`tools/unit_card.py` stages 4 KiB of zeros), each boot writes a pattern
  into the file's first sector by sequence 0 and its second by sequence 1, reads both back, and logs `SDT <mode>
  OK <ms>`, or `BAD <word> <value>` and `SHIFT <words>`. Only that file's data is written, never the FAT or a
  folder. `test_files.py` checks it on the emulator (both OK, the patterns in place, the rest untouched).
- A failed mount logs `MOUNT <FRESULT> <sd_init code> <MMCST0>`, and every file failure reported as CARD
  ERROR logs `FS ERR <FRESULT>` (with `SD ERR` for a disk error). 44 tests; dry run 141/141.

Third try: STEP 1 failed with `FS ERR 1` (disk error) and `SD ERR -2 0 00000010`: a read or write command got no
response at all (MMCST0 TOUTRS). The remount after CHECK stopped failed the same way (`MOUNT 3 -2 00000010`:
sd_init's ACMD41 step, after CMD8 had answered). So partway through the writes the card stops answering
commands and stays that way across switching the unit off (the boots after the second try), until it is taken
out (a PC then reads it, and Enaga mounts it again). The stock firmware runs the card at the same 23.25 MHz with
the same open-drain command line, but writes by EDMA with multi-block CMD25 and CMD12; Enaga writes one sector
per CMD24 from the CPU. GP4[1], which the stock drives low, is of unknown purpose (a card power switch would
explain why switching off does not clear it); not touched without the owner.

- The status page gains an SD line: sectors read and written since start-up (`sd_reads`, `sd_writes`), and on a
  failure its code, the command in flight (`sd_io_command`) and MMCST0's low byte. The log shows five lines.
- With the owner's agreement, GP4[1] is tried as the card's power switch: when a mount fails because the card
  does not answer (FR_NOT_READY or a disk error), `sd_power_cycle` holds the controller in reset with its clock
  off, drives GP4[1] high for 250 ms and low again, waits 50 ms, and the mount is tried once more; the log says
  `SD CYCLED OK 0` or `SD CYCLED MOUNT <FRESULT>`. This covers start-up, the remount after an app is dropped, and
  a card put back in. Not exercised on the emulator (its card always answers).

Fourth try, the probe on a freshly formatted card: `SD R7 W0`, `SDT 0 ERR -2 -2` and `SDT 1 ERR -2 -2`, last
failure `E-2 C17 0010`. Sequence 0's first CMD24 got no response, and after it the card answered nothing (the
read-back's CMD17 timed out too). So it is the first write command, not an accumulation of writes, that stops the
card. Sequence 1 ran second, on a card already silent, so its result says nothing.

- The probe now runs sequence 1 first, and after a failed write tries to revive the card: `sd_init` alone, then,
  if that fails, the GP4[1] power cycle and `sd_init` again. One line per sequence, at most 21 characters (the
  status page's width; the old lines ran off it): `T1 OK 3MS`, `T1 BAD 5 1234ABCD` (+ `T1 SH -16`), `T1 ERR-2
  0010 R-2 P0`. FatFs is remounted afterwards.
- A failed write resets the controller's command and data logic, so it is not left mid-transfer.
- Sequence 1 is now the default for every write (sequence 0 is known to stop the card); all 44 tests pass with
  it, the synth's patches and the CHECK card test included.

Fifth try: `T1 ERR-4 0210`: sequence 1's CMD24 was answered and all 512 bytes left the FIFO (each FIFOEMP wait
succeeded), but DATDNE (the card's CRC status and programming) did not come within 500 ms (0x0010 is the driver's
own time-out flag, 0x0200 DXRDY). Neither `sd_init` alone nor the GP4[1] cycle revived the card afterwards (`R-2
P-2`): GP4[1] is not the card's power, and a failed write still leaves the card silent until it is taken out.

- The probe is now a bus-clock ladder: one sector each at 1.5, 5.8 and 23 MHz (CLKRT 61, 15, 3), read back,
  stopping at the first failure, so one boot (one stuck card) answers whether the CPU keeping the FIFO fed is the
  problem (the stock writes by EDMA). Lines `W1 OK 3MS` ... `W3 ERR-4 0210 S 21` (MMCST1 at the failure).
- The write's DATDNE wait is 2 s (the SD limit for programming is 250-500 ms).

Sixth try, the clock ladder: `W1 ERR-4 0210 S 26` at 1.5 MHz, so not a matter of feeding the FIFO fast enough.
MMCST1 0x26 is FIFOEMP | DXEMP | CLKSTP without BUSY: the controller had stopped the card's clock with its FIFO
empty, which it does during a write when it still wants data. So it never got all 512 bytes, though 128 words
were written to MMCDXR. The likeliest loss is the 64 bytes put in the FIFO before the command, if the command's
DCLR empties the FIFO on the chip (the emulator only sets DXRDY for it); and if the controller holds a write
command until the FIFO has data, sequence 0's unanswered CMD24 is explained too.

- Write sequences 2 (FIFO first, command without DCLR) and 3 (command with DCLR, then the first 64 bytes at once)
  join 0 and 1 (`sd_write_mode`).
- The probe writes sequences 1, 2 and 3 into SDTEST.BIN's first three sectors. While it waits for DATDNE, a
  controller stalled wanting data (CLKSTP | FIFOEMP, not BUSY, for 20 ms) gets 64 bytes of filler, up to 8 times
  (`sd_write_topup`), which should also complete the transfer rather than leave the card stuck; the read-back
  then shows what the card received. Lines: `W1 OK T0 3MS`, `W1 BAD SH-16 T1`, `W1 ERR-4 S26 T8`. The filler
  path does not run on the emulator (its controller never stalls).
- Test runs met the emulator core being rebuilt mid-edit (`C++ core build failed`); after it settled, 44 tests
  pass; dry run 141/141.

Seventh try, the filler: `W1 ERR-4 S10 T1`. One filler went in, then the FIFO held it (MMCST1 0x10: not empty,
clock not stopped) and nothing moved for 2 s, with no error bit and no DATDNE. A controller still wanting data
would have taken it, so 0x26 last time was the controller idle, having already left the transfer; the lost-DCLR
theory does not hold for sequence 1. Sequences 2 and 3 never ran: the probe stops at its first failure.

- Sequence 4 is Linux's davinci_mmc PIO write: 64 bytes in the FIFO, the command without DCLR, then 64 bytes at
  each DXRDY (sequence 2 waits for FIFOEMP instead).
- The probe now runs 4, 2, 3, the likeliest first, and lines are named by sequence (`W4 OK T0 3MS`). 44 tests pass.

Eighth try: `W4 OK T0 3MS`, `W2 OK T0 1MS`, `W3 ERR-2 S26 T0`, status `SD R12 W2`. **Writes work on a unit.**
Both FIFO-first sequences without DCLR read back exact; sequence 3 (command first) got no response to CMD24,
like sequence 0, so the controller holds a write command until its FIFO has data.

- `sd_write` is now sequence 4 only (Linux's); the other sequences, `sd_write_mode` and the filler are gone.
- The probe writes SDTEST.BIN's first sector once per boot and reads it back (`W OK 3MS`), as a check per card.
- hardware.md "SD card" records the write rule. Next on the unit: the CARD page (step 11) and synth patch saving
  (step 12). 44 tests pass; dry run 141/141.

Ninth try, the CARD page twice on a Toshiba microSD (about 3.6 GB, FAT32) in a PNY adapter: WRITE 173 / 170 KiB/s,
READ 2856 / 2878 KiB/s, SCATTER 1787 / 1793 KiB/s (446 / 448 reads/s), STREAMS 15. No failures. Synth patch
saving works: U1 saved and came back after switching off and on. Writes are about 3 ms a sector, one CMD24 each
with its programming wait, so recording needs multi-block writes (CMD25) before it streams; reading is enough for
15 streams as it is.

Synth on the unit: one note V1 about 11 %, eight notes V8 about 24 %, SUPERSAW two-note chord V8 about 25 %.
SUPERSAW (four unison voices a note) holds only two notes and steals the oldest; a little crackle on pad presses
there. Cause, from the code: a stolen voice still sounding (held, or in SUPERSAW's long release) restarts with
reset oscillator phases and filters at its current level, a step in the output. Velocity is noticeable on the bells
(VELO 80) but not usually: most patches keep the default VELO 50, a 6 dB span from softest to hardest.

- The click fixed: a voice taken while still sounding keeps its oscillator phases and filter state (the envelope
  already went on from its level, and the output gains are ramped). A test holds eight sines and takes one with a
  ninth note: the largest sample-to-sample step was 6.7 times the sines' own before, and stays under twice now.
  The synth is a demo for app writers, so voice count and velocity stay as they are. 45 tests pass.

### Streams, WAV and multi-block SD transfers, file service step 4 (2026-11-18)

- `hal/mmcsd.c` moves up to 128 sectors a command: CMD18 and CMD25, each ended by CMD12 (a failed multi-block
  transfer is stopped too). Writes keep the unit's rule (FIFO primed, no DCLR). The emulator's card speed hardly
  changes (it models no per-command programming time); the unit's single-sector writes were 170 KiB/s.
- The boot probe writes SDTEST.BIN's first sector (CMD24) and then sectors 1-7 in one CMD25, reading each back:
  `W1 OK 3MS`, `W7 OK 4MS` (or `W7 NOT IN A ROW` when the file's sectors are not consecutive).
- Streams (abi.h, `enaga::files::Stream`; "Streaming" above) and `<enaga/wav.hpp>`.
- `tests/test_streams.py`: four 64 KiB-ring playback streams from one WAV file (after a LIST chunk) and one from a
  short file played to its end, every word checked in `audio()`; a recording from `audio()` for 1.5 s closed
  with its WAV header and read back with Python's `wave`; no underruns, no audio overruns. With the stream
  service switched off the streams never fill and the test fails. 46 tests pass.
- Not tested: a card removed while streaming (the path is the handles' one), underruns on a slow card.

On the unit (same Toshiba 3.6 GB FAT32 card): probe `W1 OK 3MS`, `W7 OK 6MS`, so CMD25 works. The CARD page, three
runs: WRITE 2382 / 2367 / 1837 KiB/s (was 170), READ 7613 / 7585 / 7585 KiB/s (was 2,860), SCATTER 2085 / 2077 /
2115 KiB/s (521 / 519 / 528 reads/s; was 447). That is room for about 39 playback streams of 16-bit stereo at
48 kHz by reading, or about 9 recordings at the slowest write run, on this card.

### The Enaga menu and app switching, E3 step 1 (2026-11-18)

- `kernel/menu.c`: the app list and STATUS ("Boot and app switching" has the behaviour). `main.c` routes every
  input through `deliver`, which gives it to the menu while open, and otherwise to the app, keeping a record of
  the keys and pads the app saw pressed: opening the menu sends their releases, and a release the app never saw
  pressed is not sent. F1 + POWER opens and closes the menu on the POWER press; holding POWER after the chord does
  not switch off.
- `apps.c`: `apps_scan`, `apps_start(folder)` (stops the app running, then loads the new one into the same window:
  its memory is simply overwritten), `apps_boot` (decision 2 and the start-up record `/ENAGA/LAST.TXT`) and
  `apps_service` (marks the record RUNNING after 2 s). `apps_load_first` is gone.
- A bug found on the way: after an app hung while handling a key press (here, OK choosing an app that hangs in
  `init`), the debouncer still had the key down when the kernel loop restarted, so the press was delivered again
  (opening the menu over the crash screen). The loop now resets the key state after a drop.
- `tests/test_menu.py`: TONE and CXXCHECK switched ten times from the menu; STEP 1 pressed in the menu does not
  reach the paused TONE, and does once it resumes; the record reads `TONE RUNNING` and the next boot starts TONE;
  F1 held at power-on opens the menu; a record of a removed app is ignored. An app that hangs in `init` (HANG)
  leaves the status page with APP NOT RESPONDING, OK opens the menu, and the next two boots open the menu with
  `HANG DID NOT START`. 48 tests pass; dry run 141/141.

### E3 completed on the emulator: fade, stop() limit, open_menu, names, settings (2026-11-19)

- `audio.c`: the output is scaled by `audio_volume` and a fade, ramped across each block by at most 1/8 a block;
  at full level the samples are not touched. `audio_set_callback` starts a new app from silence; `audio_fade_out`
  ramps down and waits (50 ms at most).
- `apps.c`: `apps_unload` fades, then runs `stop()` with `app_stopping` set; `watchdog.c` drops an app whose
  `stop()` has run 3 s (`APP STOP TOO LONG`) even when the main loop is being fed. `apps_start` keeps the folder it
  is switching to in `apps_next`, so after such a drop `apps_service` finishes the switch; `main.c`'s
  `powering_off` does the same for a power-off. Host table: `open_menu` (a flag the main loop acts on after the
  app's callback) and `set_busy` (holds off AUTO OFF; cleared when the app stops). C++:
  `enaga::system::open_menu()` and `set_busy(bool)`.
- `menu.c`: display names from each package header (`apps_title`); the lines are now apps, SETTINGS, STATUS.
  `settings.c`: the settings table, `/ENAGA/SETTINGS.TXT` and the page ("Settings"). `spi_oled.c`: `oled_contrast`,
  sent after any frame in flight. The pad thresholds are variables (`pad_press_level`, `pad_release_level`).
- `<enaga/settings.hpp>`: `enaga::Settings` with `load`, `get` / `text`, `set` (number or text) and `save` (only if
  changed), up to 32 keys.
- `tests/apps/menu` and a third test in `tests/test_menu.py`: names (MENU-TEST in folder MENUAPP), `open_menu` from
  STEP 1, `set_busy` holding off AUTO OFF, a `stop()` that saves forever dropped after 3 s with the switch to TONE
  completed, no step in the output across the switch (the test fails with the fade removed: a jump of 0.25 full
  scale), the SETTINGS page changing all four settings and writing the file, the app's own `SETTINGS.TXT`, the
  settings read back at the next boot, and AUTO OFF switching off with no app busy.

### The speaker (2026-11-19)

Enaga had kept the speaker muted since bring-up (GP2[8] high), which the owner noticed on the unit. Now
`audio_speaker_apply` releases it when the SPEAKER setting is ON and the app has not muted it, with a fade around
the change; power-off mutes it first. Host table: `speaker(on)` (reset when the app stops, or is dropped) and
`jack()` (GP3[8] as read, provisional); C++ `enaga::system::speaker(bool)` and `jack()`. The status page shows `J`
and the jack reading. `tests/test_menu.py` reads GP2[8] back from the GPIO registers: released by default, set by
the app's mute and by SPEAKER OFF, released when the muting app is dropped, and SPEAKER OFF kept across a reboot.

### Unit session 3: E3 on the unit (2026-11-19)

Image ba465148. Switching, the menu, F1 at power-on, the fade, volume, brightness and SPEAKER worked as expected;
the speaker plays and headphones cut it. Headphone detect: GP3[8] reads 0 with nothing plugged in, 1 with
headphones, 0 with a plug in any other jack (inputs or outputs), so `jack()` became `headphones()` (host table
`headphones`, status page `H`). PADS made only a small difference. AUTO OFF set to 5 MIN read OFF again after
leaving the SETTINGS page and after a restart, while the other settings were kept; the emulator does not show
it (open items).

### Update files for the Lofi-12 XT and CyDrums (2026-11-19)

The three devices are one board, so one firmware image serves all of them; only the update container differs
(family word, two CRC seeds, the file name on the card). `tools/sysimage.py` gained a device table (values from
smpltrek-re's `tools/palette_swap.py`), and `firmware/build.py` writes `build/firmware/<device>/<card name>` for
each, plus `ENAGA_<version>.bin` (the SmplTrek's, byte-identical to before: image 63a110a1 either way).
The family words and both CRCs were checked against the official Lofi-12 XT 1.2.179 / 1.5.205 and CyDrums 1.1.84
files. `tests/test_sysimage.py` (host) pins the SmplTrek bytes and checks each file verifies only as its own
device. Untested on either device.

Enaga also tells which device it runs on: each bootloader contains its update file's name, and the SmplTrek's
is still in DDR at the hand-over (`SmplTrek.bin` at 0xC70A8BA0). `firmware/kernel/device.c` searches
0xC7000000-0xC7200000 at power-on, before an app can reuse that memory; the result is the third log line, the
host table's `device()` (`enaga_device`) and `enaga::system::device()`. The family word was the other candidate,
but the bootloader compares it as an instruction immediate, not a stored word. A search of the top 16 MiB took
0.4 s on the emulator when nothing was found, so it covers 2 MiB (about 30 M cycles). The emulator writes the name
where BOOT 1.0.17 has it (`tools/emulate.py`, `bootloader_file`); `tests/test_e1.py` covers each name, none, and a
near miss.

### Unit session 4: device detection, AUTO OFF, PADS (2026-11-20)

Image 9bcbb5be (branch `devices`). The status page's third line read `SMPLTREK`; app switching still worked.
AUTO OFF set to 5 MIN was kept, logged `SETTINGS SAVED`, was in `/ENAGA/SETTINGS.TXT`, and switched the unit off
after 5 minutes. Session 3's revert did not recur; the settings code is the same in both images apart from the save
log lines, so its cause is unknown (open items). PADS: the user chose 1,600 / 1,000 / 600 (LOW / MEDIUM / HIGH)
from 1,100 / 800 / 500, which made little difference; MEDIUM, the default, now presses at 1,000 rather than the
original firmware's 800.

### Documentation pass (2026-11-20)

README, design.md and hardware.md checked against the code and the unit sessions. E2 and E3 marked complete in
Phases and Status; open items settled in sessions 1 and 3 removed (key names, inputs L/R, headroom with caches,
F1 at power-on, brightness, patch saving); Enaga's size corrected to about 190 KB; the Files plan notes the API
as built; per-device build output and device detection noted where the build and memory are described.

### API reference (2026-11-20)

docs/api.md documents the app interface header by header: the app's callbacks and contexts, audio, input,
display, LEDs, system calls, files, streams, WAV, app settings, the DSP library, the C interface and the language
runtime. `tests/test_api_docs.py` (host-only) gathers the public names from `include/enaga/` with regular
expressions (C names, host-table functions, C++ classes, enums, functions, members and constants, without
`namespace detail` and `private:` sections) and fails when one is not mentioned in api.md: 395 names now.
`<enaga/dsp.hpp>`'s summary gained what it had left out (biquads, FIR, wavetables, sync, chorus, Memory).

### Release builds (2026-11-20)

`.github/workflows/release.yml` runs on a pushed `v*` tag: it checks the tag against `VERSION` in
`firmware/build.py`, restores the tic6x toolchain from the Actions cache (built by `tools/build_tic6x_*.sh` on a
miss, 20-30 minutes; the key is the hash of those scripts and the patch), builds the firmware and creates a GitHub
release with `enaga-<tag>-<device>.zip` for each device and `SHA256SUMS`. The zips keep the card names, spaces
included, which GitHub would rewrite in a bare asset name. The firmware needs only GCC, so TI's tools are not
involved; apps are not part of the release.

### Pad pressure, E4 step 1 (2026-11-20)

`ENAGA_EVENT_PAD_PRESSURE` (7) and `App::on_pad_pressure(pad, pressure)`, 0-127, between a pad's press and release
(`firmware/kernel/main.c`). The algorithm follows Lofi-12 XT's (XF-23):
- **Settle:** a press starts a 40-report countdown, about 150 ms. The reading at the end is the baseline.
- **Start:** pressure turns on once a reading is more than 200 above the baseline.
- **Value:** the mean of the last 9 readings on a curve, sent when it moves by more than 1.

The curve is our own formula: 127 u³, with u running from the PADS threshold to 3,300, the same span velocity
uses. Lofi's table, read from its image, has thresholds 800, 1277, 1401 ... 3200. Read as raw = 800 + 2400 (k /
127)^a, the exponent comes out 0.333-0.346 along the table, so its inverse is a cube. 127 u³ reaches 1 at 1,277
from Lofi's 800, as the table does. It follows the user's PADS setting rather than a fixed 800.

The emulator test (`test_pad_pressure_after_the_hit_settles`) checks:
- the settle;
- a rise too small to start it;
- the 9-reading ramp;
- the change filter;
- nothing after the release.

The CHECK app's PANEL page shows the last pad's VEL and PRS for the unit; checklist step 10 asks how it feels.

### Input selection, E4 step 2 (2026-11-20)

`enaga::system::input(source, level)` (host table `input`, appended): sources `ENAGA_INPUT_MIC`, `_HIZ`,
`_DYNAMIC_MIC`, `_LINE_STEREO` and `_LINE_MONO`, levels `ENAGA_INPUT_LOW`, `_NORMAL` and `_HIGH`.
- **The routes:** each pair writes the codec's ADC routing and PGAs and sets the front-end pins to the stock REC
  SRC end state (docs/hardware.md "Input routes"). The ISR feeds a one-ADC source to both channels.
- **Levels:** our own uniform scheme rather than Lofi's. LOW / NORMAL / HIGH are the stock three gain steps for
  Hi-Z and the dynamic mic. For the lines, LOW is the PAD and NORMAL and HIGH are the same.
- **Mono with the PAD:** stays mono (Lofi's behaviour), not the stock's both-slots artefact.
- **Built-in mic rule:** applied in the ISR. The mic's input is zeroed while GP3[8] reads low.
- **Switching:** the input is silenced while the codec is rewritten and for 8 blocks after.
- **Between apps:** `apps_unload` puts LINE_STEREO NORMAL back, the start-up state, writing the codec only if
  the input had changed.

Tests:
- `tests/test_input.py` checks every pair's codec registers, pins and what the app hears, with distinct levels
  on the two ADC slots. It also checks the headphone rule and the quiet stretch.
- `tests/test_menu.py` checks the reset on an app switch.

On the emulator, the input stream's second word and the output capture's second word are the left channel
(slot 1), as the ring's word order implies.

CHECK's AUDIO page chooses the input (STEP 9-13, B for the level) for the route-by-route unit check
(checklist step 7). The routes copy stock code and have not run on a unit; GP1[2]'s role in particular is
inference.

### MIDI on the DIN jacks, E4 step 3 (2026-11-20)

UART0 driver `firmware/hal/uart0.c`, parser and sending `firmware/kernel/midi.c`; apps use `on_midi(MidiMessage)`,
`on_midi_sysex` and `<enaga/midi.hpp>`. ABI additions:
- `ENAGA_EVENT_MIDI`: id = port bit, value = the three bytes;
- `enaga_midi_port`, `enaga_sysex_flags` and `ENAGA_SYSEX_CHUNK`;
- host `midi_send` and `midi_channel`;
- the app table's `midi_sysex`, called only when the app's `size` covers it.

Channels: apps get and send all 16; MIDI CH is only a default (docs/api.md "MIDI").

Choices:
- **Transmit:** one byte per THRE interrupt, so a real-time byte from its own queue waits behind at most one
  byte. A message queue of 2 KiB, all or nothing per call.
- **Contexts:** the main loop and the audio callback may both send. Queuing turns interrupts off briefly.
- **Delivery:** MIDI goes to the app while the menu is open, so notes from outside keep playing. It also counts as
  activity for AUTO OFF.
- **Normalising:** note on with velocity 0 arrives as note off. Active sensing is consumed: a gap of over 300 ms
  gives CC 123 on every channel.
- **THRU:** at the message level, through the same queue, so it never interleaves with the app's output. SysEx is
  not forwarded, since a long one would block the app's messages while it passed.
- **New settings:** MIDI CH and MIDI THRU. IN/OUT routing waits for USB.

Tests:
- `tests/test_midi.py` covers the parser cases, SysEx chunking and cutting, the sensing timeout, every send helper,
  a clock byte going ahead of a 300-byte SysEx, and THRU.
- Short cases use the emulator's unpaced UART0 path in bursts of at most 16 bytes.
- With the emulator's MIDI additions of the same day (a paced MIDI IN sender, transmit timestamps, an OUT-to-IN
  cable), the tests also cover:
  - a 1,002-byte SysEx dump and 350 dense messages at the full 31,250 baud, with no byte lost;
  - sent bytes going back to back, one character time (119,040 cycles) apart;
  - a round trip through the cable;
  - CHECK's 120 BPM clock (`tests/test_check.py`): 48 a second, each gap within 19-23 ms, no drift.

CHECK has a fifth page, MIDI, for checklist step 16.

### Clock, transport and SYNC, E4 step 4 (2026-11-20)

`firmware/kernel/clock.c`, `<enaga/clock.hpp>`. One clock, 96 ticks to the quarter note (Lofi-12 XT's
resolution).
- **Where it runs:** it advances in the audio interrupt before the app's callback. `clock_ticks` gives the
  block's ticks with their frames, so apps sequence on the sample.
- **Sources** (the CLOCK SRC setting):
  - INT: the app's start / stop / continue / locate / tempo.
  - MIDI: clock and transport taken in UART0's interrupt, in byte order with Song Position Pointer, so a CONTINUE
    after an SPP resumes at it.
  - SYNC: rising edges on the GPIO bank 7 interrupt.
- **Following** works as stock HW-41. The clock runs at the measured tempo, capped at the next clock's or pulse's
  tick. Over one clock or pulse behind, it catches up at once.
- **Outputs** (CLOCK OUT for MIDI clock and transport, SYNC OUT for pulses) follow the clock from any source.
  They are sent from the audio interrupt, so they are exact on average and within one block (1.33 ms).
- **Transport events:** `ENAGA_EVENT_TRANSPORT` to the app from the main loop.
- **ABI:** the event, the clock enums and structs, and host `clock_control`, `clock_state`, `clock_ticks`.

Found while testing:
- **Next tick:** working out the next tick from the float fraction lost a tick now and then at the cap, when
  rounding put the position a hair past it. An explicit next-tick counter, and pinning the position exactly at
  the cap, fixed it.
- **No interval yet:** before an outside source's first interval the clock stalled, then caught up dozens of
  ticks in one block. It now runs at the last known tempo until the interval arrives.

`tests/test_clock.py` uses the emulator's paced MIDI IN, `sync_in` pulse trains, transmit timestamps and the
SYNC OUT pin trace:
- **Internal at 120 BPM:** MIDI clock exact on average, every gap within a block. SYNC OUT 250 ms apart and
  15 ms wide. Every tick reaches the app in order.
- **Song Position Pointer** before CONTINUE, and on a locate while stopped.
- **Following MIDI clock** at 100 BPM: the tempo to within 0.5, START, STOP, then SPP plus CONTINUE resuming at
  tick 192.
- **Following SYNC** at 90 BPM, stopping when the pulses stop, and bridged to MIDI clock.

CHECK's MIDI page shows the clock and starts it (checklist step 17).

Not built: the original's SYNC polarity settings (falling edges in, active-low out). Add them if a unit or a
user's gear needs them.

### USB MIDI, E4 step 5 (2026-11-20)

**The stack.** TinyUSB 0.21.0 (MIT), vendored as a subset in `firmware/third_party/tinyusb`, with its Mentor MUSB
device driver.
- **StarterWare's usblib**, which the original firmware uses, carries a TI-only licence forbidding combination
  with "viral" open-source code, so it cannot ship in an MIT project.
- **TI's Processor SDK USB driver** for the OMAP-L138 (BSD-3) was the reference for the chip-specific parts and is
  the fallback.

**The C6748 port** (`firmware/usb/musb_enaga.h`, selected by `TUP_USBIP_MUSB_ENAGA` in `firmware/usb/tusb_config.h`
since the C6748 is not a TinyUSB MCU) copies the original firmware's bring-up and interrupt handling. Three
patches to TinyUSB, each marked `Enaga:` and listed in its README:
1. **Interrupt status from the TI wrapper**, for the first read and for the handler's re-check. With CTRLR.UINT =
   0 the core's own interrupt registers must not be read (SPRUH79C), and TinyUSB read them.
2. **No double-packet-disable registers:** the C6748's core lacks them at 0x340 / 0x342. The emulator stopped on
   the access during enumeration.
3. **Real-time MIDI as CIN 0xF:** TinyUSB sent CIN 0x5, contrary to USB MIDI 1.0 table 4-1.

**Code checks.**
- The FIFO registers get 32-bit accesses with 16- and 8-bit tails. The main register struct is not packed.
- User buffers are read with byte loads: TinyUSB treats non-ARM targets as strict-alignment.
- The firmware grew by about 37 KB.

**Glue** (`firmware/usb/usb.c`).
- **Descriptors:** one configuration with the MIDI interfaces (audio control and MIDI streaming), bulk 0x01 /
  0x81, 64 bytes, self-powered. The product string names the device ("Enaga SmplTrek", "Enaga Lofi-12 XT",
  "Enaga CyDrums").
- **Ports and settings:** MIDI from USB goes through midi.c's parser as port `ENAGA_MIDI_USB`. Sending goes through
  a 2 KiB queue (any context, all or nothing, nothing while unconfigured) drained in the main loop. New settings
  MIDI IN and MIDI OUT (DIN, USB, BOTH); the clock's MIDI out follows MIDI OUT.
- **MIDI clock from USB** reaches the clock from the main loop, so it jitters by about a pass. The tempo is the
  mean of 24 intervals, so it holds to within about 2 BPM on the emulator.

**Tests** (`tests/test_usb.py`, on the emulator's USB0 model and scripted host, which the emulator agent built to
the brief of 2026-11-20):
- enumeration, the descriptors and the per-device product string;
- MIDI in and out, SysEx both ways;
- the routing settings;
- MIDI clock in and out over USB;
- unplugging and plugging back in.

CHECK's MIDI page marks each message D or U (checklist step 18).

Not done: mass storage and USB audio (E5), the real USB IDs.

### The UI toolkit, E4 step 6 (2026-11-20)

`<enaga/ui.hpp>`: header-only, app side, nothing in the firmware or the ABI. Four widgets, each fed the app's key
and knob callbacks and returning an `Action`:
- **`List`:** scrolls with UP / DOWN / VALUE; OK chooses, CLR goes back.
- **`ParamPage`:** the synth's pattern made general. Parameters in groups of four on knobs A-D, the selection
  buttons flip groups, a knob push resets, values shown by labels, a format function or number and unit.
- **`Dialog`:** OK / CLR in a box over the page.
- **`TextEntry`:** up to 16 characters from the font's file-name-safe set; knob A or LEFT / RIGHT move, knob B,
  VALUE or UP / DOWN change.

The look follows the Enaga menu and the synth: title row, dim cursor bar, right-aligned values, value bars. The
controls follow the owner's conventions: four-knob groups, selection buttons for groups, F1 left to the app.

Tests:
- `tests/test_ui.py` compiles the header for the host against a stand-in host table that records the text drawn.
  It checks each widget's logic and what it draws.
- A mutation check (resetting to the wrong value, not trimming text) failed the expected checks.
- `tests/test_widgets.py` drives `examples/widgets` on the emulator through every widget by keys and encoder
  pins.
- Screenshots of the four pages were looked at.

The synth keeps its own drawing: it is a demo and gets bug fixes only. Naming a patch on the unit would use
`TextEntry`, but that is a feature.

Not done here: app icons in the Enaga menu, which came next (below).

### App icons in the menu, E4 step 6 (2026-11-20)

The second half of step 6, with the owner's choices: a 16 x 16 icon in the screen's 16 greys, optional, in the
package; a list with the icon at the left of each line; a generic icon for apps without one.
- **Package:** `ENAGA_PACKAGE_ICON` (flags bit 0) says 128 bytes of icon follow the payload, two pixels a byte. The
  loader accepts that flag only (any other bit is still `BAD_HEADER`) and calls a package whose icon is cut short
  `TRUNCATED`. The header is unchanged, so packages without an icon load as before.
- **Build:** `icon.txt` in the app's folder, 16 lines of 16 hex digits (`.` for 0), read by `tools/build_app.py`;
  a malformed file stops the build. `examples/tone` (a sine) and `examples/widgets` (a knob) have one. The synth
  does not (it is a demo).
- **Menu:** lines 20 pixels apart from y = 24, five on screen. Each has a 16 x 16 icon at the left: the package's,
  else a generic one (four tiles). SETTINGS (three faders) and STATUS (an i in a circle) have their own. The name
  follows at x = 22 (15 characters shown, was 18), ON at the right for the running app. The selected line is a
  dim grey bar, as in the toolkit's `List`; grey 0 in an icon shows the bar. Marks at the right edge show more
  lines above or below. The icon is read with the name, when the menu opens.

Tests:
- `tests/test_e0.py`: the loader takes a package with an icon, rejects unknown flags and a short icon. `icon.txt`
  lands after the payload pixel for pixel.
- `tests/test_menu.py`: on the emulator, the menu's canvas holds TONE's icon, the generic icon for the menu test
  app, and the SETTINGS and STATUS icons, each over the right background. With package icons switched off in
  the menu code, the test failed.
- Screenshots of the menu, at the top and scrolled to SETTINGS, were looked at.

### The SDK, E4 step 7 (2026-11-20)

The owner's choices: a prebuilt Linux x86-64 toolchain published with each release, its source alongside; the
DSP library stays source in the SDK, built with each app by cl6x when the developer has it, GCC otherwise.
- **`tools/make_sdk.py <tag>`** writes `enaga-sdk-<tag>.zip`: `include/`, `runtime/` (DSP sources included),
  `tools/build_app.py` and `tools/paths.py`, `template/`, the tone, widgets and synth examples,
  `docs/getting-started.md`, `docs/api.md`, the licence and a README. 0.1 MB. The SDK root plays the repository's
  part for `paths.py`, so nothing in the build tool changed for it.
- **`build_app.py`**: an app folder outside the repository (or SDK) now builds into its own `build/APP.ENA`,
  not into the SDK's folder. Inside, as before.
- **`tools/package_toolchain.py <tag>`** writes `enaga-toolchain-<tag>-linux-x86_64.tar.xz`, `tic6x/` to unpack
  into the SDK's `tools/`. Host programs are stripped, target libraries have no debug information, and LTO, gcov
  and the manuals are left out. 27.6 MB from 1.1 GB. It needs glibc 2.38 or newer and libzstd (built on Ubuntu
  24.04). The same script writes `enaga-toolchain-<tag>-source.tar`: the six upstream tarballs (GCC, binutils,
  GMP, MPFR, MPC, ISL), checked against pinned SHA-256s and downloaded when the build directories lack them (a
  CI toolchain cache hit), with the patch and both build scripts. That meets GPLv3's corresponding-source duty for
  the binaries. Apps are not bound by it: libgcc and the libstdc++ headers fall under GCC's runtime library
  exception.
- **The release workflow** adds the three archives to each release, covered by `SHA256SUMS`, with a note on them.
- **`template/`**: a one-voice synth on a `ParamPage` (wave, attack, release, level), played by the pads and MIDI
  notes, with a note icon. Each value it shares with `audio()` is one word written by one side; `audio()` builds
  the envelope shape itself when the times change, so it never reads a half-written struct.
- **`<enaga/bytes.hpp>`**: little- and big-endian loads and stores at any address, byte by byte.
  The null-read note was already in api.md ("Language and runtime"); the getting-started guide repeats both.
- **`docs/getting-started.md`**: from the release downloads to the app on the card, then what to change first
  and the rules that matter most.
- Not done: the prebuilt DSP library (the owner chose source); macOS and Docker toolchains.

Tests:
- `tests/test_sdk.py` unpacks the SDK zip on its own, copies the template outside it, and builds it and the
  three examples with the SDK's build tool. Each is byte-identical to the repository's build apart from the
  display name, which comes from the folder.
- The packaged toolchain is unpacked and builds the template and the synth to the same bytes as the full one.
  Its source archive holds every tarball.
- The template plays a MIDI note on the emulator, and the release dies away after note off.
- `tests/test_bytes.py` checks every load and store at eight offsets on the host, and that the bytes around
  them are untouched. A swapped byte order in `store_le32` failed it.
- The source download and its hash check were run against gcc.gnu.org for one tarball.
- The release workflow itself runs only on a tag, so it has not run yet.

### The exit test, simulated, E4 step 8 (2026-11-20)

A fresh agent with no knowledge of Enaga got only `enaga-sdk-v0.2.0.zip` and the toolchain archive, as a release
would publish them. It also got an empty home folder and an empty folder for the card, and was barred from the
repository and the network. It followed `docs/getting-started.md` literally:
- Unpacking, copying the template, the build and the copy to the card each worked first time, in about five
  minutes. It ran with its own HOME, so it had no cl6x: the GCC-only path, as a newcomer would have.
- It then made the guide's first two changes from `docs/api.md` alone: the pads an octave down, and a fifth
  parameter, CUTOFF, through `Svf`. Both compiled first time under `-Werror`.
- Its card, booted in the emulator: the app started (the only one installed), played a MIDI note and fell silent
  after the release. Its screen was the one it had predicted from the docs (MY APP, 1/2, PLAYING).

It found no blockers. Fixed from its notes:
- **The guide:**
  - Installing Enaga now links to the project README on GitHub, since the SDK has no README section for it.
  - The three names are explained: the project folder, the card's package folder, and the menu's upper-case name.
  - It says which folder the commands run in.
  - It covers `*.ti.c` files, `ENAGA_TI_CGT`, and that the DSP library is built into the SDK's own folder, so
    the SDK must be writable.
  - "Where next" says plainly that the emulator is in the repository, not the SDK.
- **api.md:**
  - The opening points to the guide instead of the repository README.
  - `Param`'s field order and `format`'s signature are given, with examples.
  - The package-name rule is the same as in the guide.
- **build_app.py:**
  - Its own errors (no sources, a bad name or icon, a failed compile or link) are one line, not a traceback.
  - A folder without sources no longer gets a `build/`.
  - The missing-compiler and no-cl6x messages point to the guide, not to repository scripts or `paths.py`.

Left as they are: a number-to-text helper for `format` functions (it wanted Hz, and the SDK has no libc), and a
way to try apps without a unit or the repository.

### Version 0.2.0

`VERSION` in `firmware/build.py`, `ENAGA_VERSION`, the USB device release (`bcdDevice` 0x0020) and the README go
to 0.2.0 for the first release with E4's work: MIDI (DIN and USB), the UI toolkit, app icons and the SDK. ABI_VERSION
stays 0; the interface is still provisional, and an app needs firmware of its own version.

### Unit session 5: the 0.2.0 release (2026-11-21)

The release's `SmplTrek.bin` (sha256 a93f1cb1..., the same bytes as the local build), CHECK, SYNTH and MYSYNTH (the
SDK template built from the release downloads). Checklist steps:
- 1-3: as expected; the log starts `ENAGA 0.2.0`.
- 7, input routes: no ERR on any route. MIC follows the built-in microphone, and LOW / NORM / HIGH change the level.
  The source was too quiet to judge the others (open items).
- 10, pad pressure: PRS stays at 0 resting after a hit and follows harder presses smoothly; the feel is good.
- 13: the menu icons read clearly; switching works. MYSYNTH, built from the SDK, plays.
- 14: the settings work; PADS is fine.
- 16-17, DIN MIDI and clock: not run (no equipment at hand).
- 18, USB MIDI: passes (docs/hardware.md "USB"). A first reading of SYSEX after a USB SysEx was not repeated in
  five later tries, the same bytes included.
- One crash on CHECK's MIDI page after STEP 4, not reproduced (open items). An "SD issue" remembered on the status
  page (not photographed) was probably the
  `W1` / `W7` write probe that `ENAGA/SDTEST.BIN` on the staged card starts at every boot.

### MIDI out: a stalled USB host no longer holds up DIN (2026-11-21)

`midi_out_bytes` is all or nothing across the ports, so a sender can wait for room. With a host that had stopped
reading USB (Windows lists the device but no program has the port open), USB's 2 KiB queue filled and then every
message was refused for DIN too: a new test (`test_usb`, a host that stops reading) sent twelve 301-byte messages
and DIN got 8. Sending to each port separately would have broken that waiting: USB taking a message DIN had no room
for would return true and lose it on DIN. Instead USB counts as stalled after 100 ms with bytes queued and none
taken (`usb_midi_stalled`), and a stalled USB no longer holds a message back: it gets what fits and drops the rest
(`usb_tx_lost`). DIN always drains (31,250 baud), so its queue being full is only ever a wait. When the host reads
again, USB carries on.

### Battery and power, E5 step 1 (2026-11-21)

Enaga reads the battery, as the original firmware does (`firmware/kernel/power.c`, docs/hardware.md "Power"). The
level rules were not fully known: smpltrek-re had the threshold tables but had not read the loop that steps the
level, so the stock `battery_sample` and `battery_set_type` were run in its c6sim with every raw value from 3700 down
to 2400 and back, for the three types. Result: a step down below the first table, a step up at or above the
second (so the second is hysteresis, as smpltrek-re supposed), the first average setting the level directly, and
readings under 2000 ignored.
- `enaga::system::battery()`: 0-4, or -1 off batteries (GP3[7] low). A new `battery` entry at the end of
  `enaga_host_t`.
- BATTERY setting (ALKALINE, NiMH, LITHIUM) on the SETTINGS page and in `SETTINGS.TXT`. The file's write buffer
  grew from 160 to 320 bytes: with the new line the longest file is about 180.
- A battery mark at the top right of the menu (one bar per level) and `B` on STATUS; level changes are logged
  with the raw average, for tying the raw values to volts on the unit.
- At level 0 on batteries: a bar at the bottom of the screen counts down 30 s, then the unit switches off as POWER
  does, showing BATTERY EMPTY. The app's `stop()` runs and its files are closed first. If the level recovers in
  time, nothing happens. The original firmware only redraws every 30 s at levels 0-1; the switch-off is Enaga's
  own, to keep a fading supply from cutting a card write.
- `tests/test_battery.py` (an app that logs the level and saves a file in `stop()`): thresholds and hysteresis,
  readings under 2000, the power source, the BATTERY setting, the menu mark, the switch-off with the file saved,
  and a recovery that cancels it.

### SYNC polarity, E5 step 2 (2026-11-21)

POL IN and POL OUT settings (RISE, FALL; both RISE by default), as the original firmware's POLARITY IN and OUT
(smpltrek-re HW-27; docs/hardware.md "SYNC IN / SYNC OUT").
- Which label is which value was not written down in smpltrek-re's docs beyond a note in its emulator README, so
  the stock settings row (0xC15B9E80) was read: value 0 shows RISE, 1 FALL. Stock value 0 arms GP7[8]'s *falling*
  edge, so RISE on the stock unit is the pin's falling edge, presumably the jack's rising edge through an inverting
  input. Enaga follows the stock meaning of each label. Before this, Enaga armed the pin's rising edge, so with
  a device whose pulse reaches the pin inverted it counted the end of each pulse: same tempo, late by the pulse
  width. That is the new default's only change in behaviour.
- POL OUT RISE idles SYNC OUT low and pulses high (as before); FALL idles high and pulses low.
- `clock_sync_polarity_changed()` re-arms the edge (clearing any edge pending from the change) and re-drives
  SYNC OUT, at start-up and whenever either setting changes.
- `tests/test_clock.py` `SyncPolarity`: RISE counts the pin's falling edge and not its rising one, FALL the other
  way round, and POL OUT FALL idles high with 15 ms low pulses. The settings come from `SETTINGS.TXT`, through
  the same apply as the SETTINGS page.

### USB DRIVE, E5 step 3 (2026-11-21)

The SD card as a USB drive, from the menu's new USB DRIVE line (between SETTINGS and STATUS), as decided in the plan.
- **USB:** a mass storage function beside MIDI in one configuration (interface 2, bulk endpoints 0x02 / 0x82),
  TinyUSB's MSC class vendored from the same 0.21.0 tarball (hash checked). It is always there but reports no
  medium unless the page is open, so a computer sees an empty card reader; MIDI is never interrupted by
  re-enumerating. Opening the page reports UNIT ATTENTION (medium changed), and the computer mounts the card.
  Reads and writes go straight to the SD driver in the main loop's `usb_poll`, 16 sectors per command. START STOP
  UNIT with START clear (eject or stop) marks the drive ejected. SYNCHRONIZE CACHE passes (nothing is cached);
  other commands TinyUSB does not answer get ILLEGAL REQUEST.
- **The page:** opening it stops the running app as a switch does (`stop()`, files closed), unmounts FatFs
  (`files_release`) and shares the card. It shows whether a cable is in and the computer has read the card, and
  the KB read and written. It ends on the eject, on the cable pulled after a computer had the drive, or on OK /
  CLR; then the card is mounted again (`apps_mount`) and the menu reopens rescanned, with the reason as its
  message. The app is not restarted. AUTO OFF waits while the page is open.
- **Card size:** `sd_init` now reads the CSD (CMD9, between CMD3 and CMD7) into `sd_sectors`, for CSD 1.0 and 2.0;
  the response registers are read as Linux's davinci_mmc does (MMCRSP01 = bits 31-0).
- **Unplugging:** TinyUSB's MUSB driver left the DISCON interrupt empty, so after a cable was pulled the device
  stayed configured in TinyUSB's eyes until the next bus reset (USB MIDI included). DISCON now signals
  `DCD_EVENT_UNPLUGGED` (a marked local change).
- `tests/test_usb_drive.py`: no medium before the page (INQUIRY answers, TEST UNIT READY says medium not present,
  reads fail, the app runs on); the page stops the app (its `stop()` file is on the card), UNIT ATTENTION then
  ready, READ CAPACITY matches the card, sectors read back as the card holds them; an app package copied the way a
  computer would (added to a copy of the image offline, the changed sectors written over USB) lands intact, the
  eject closes the page, the drive is gone again and the menu lists the new app; OK ends it; unplugging ends it.
  `tests/test_usb.py` expects the new interface and endpoints.
- `tests/test_synth.py` pressed F1 and the second key of a chord at the same instant; which one the key scan
  saw first depended on where the firmware was in its scan, and this step's larger kernel moved that, so the synth
  saw F2 alone. The test now holds F1 15 ms first, as a hand does. Nothing in the synth changed.

### USB audio, E5 step 4 (2026-11-21)

USB Audio Class 1.0 beside MIDI and the drive, on the emulator's new isochronous streams (smpltrek-re, at the
user's request: `usb_iso_stream_out` / `_in`, ISOUPDATE, SOF every millisecond).
- **Descriptors:** one AudioControl interface (0) for the whole audio function, listing MIDI streaming (1) and the
  audio streaming interfaces (2 out, 3 in); USB streaming terminal -> line out terminal, line in terminal -> USB
  streaming terminal; no feature unit. Each streaming interface: alternate 0 empty, alternate 1 PCM 2 x 16 bits at
  48 kHz, one isochronous endpoint of 196 bytes (0x03 adaptive, 0x83 asynchronous). The drive moved to interface 4.
- **A class driver of Enaga's own** (`firmware/usb/usb_audio.c`, TinyUSB's app driver hook), not TinyUSB's audio
  class (UAC2-first, and its transfers finish in the main loop, which runs about 850 times a second: too few for a
  packet every millisecond). It claims interfaces 2 and 3, allocates their double-buffered FIFOs, and answers
  SET_INTERFACE. The packets move in the USB interrupt on SOF through the driver's `sof` hook: OUT read from the
  FIFO, IN loaded for the next frame (POWER.ISOUPDATE), the endpoints' own interrupts off. TinyUSB's MUSB
  `dcd_sof_enable` was empty; it now sets the SOF interrupt enable (a marked local change).
- **The app's side:** `ENAGA_INPUT_USB` (abi.h, value 5) makes the computer's audio the callback's `in`; the codec
  route is left alone. The callback's `out` goes to the computer before VOLUME, whatever the input.
- **Clocks:** OUT is resampled (linear interpolation) by a ratio that keeps its ring at 176 frames (144 until the review of 2026-11-25 found the level's sign wrong), the ratio
  following the smoothed level (proportional, at most 2000 ppm); IN packets are 47, 48 or 49 frames to keep its ring
  at 128, on a level averaged over about 32 packets. Both levels are taken at a steady phase: the frames the other
  side made or used since its last packet or block are counted from the TSC, since 1 ms packets against 1.33 ms
  blocks otherwise saw-tooth by up to a block and look like drift. The IN ring starts exactly at its target. Both
  halves of the IN FIFO are kept loaded, so a SOF served up to a block late (the USB interrupt waits for the app's
  callback) costs no packet: checked with an app whose callback takes 86% of the block, which loses packets when
  only one half is loaded.
- **A harness lesson:** asking the emulator for a set number of IN frames and stopping leaves one frame with no
  packet and no token at each stop, 2000 ppm at 500-frame chunks, which looked like drift and pinned the
  resampler. The tests stream as a computer does: tokens asked for well ahead, OUT packets kept in hand.
- `tests/test_usb_audio.py` (with `tests/apps/input`, STEP 10 now the USB input, STEP 11 a heavy callback): the
  descriptors; a 1 kHz sine and a counter sent to the unit come back through the app at their level, in order,
  48 frames a packet, ratio 1.0; a computer 1000 ppm fast and then slow (a 49- or 47-frame packet in 20) is
  followed (ratio 1 +- 1/960) with nothing lost; the output reaches the computer without the USB input; stopping
  the OUT stream silences `in` and stopping IN stops loading; unplugging and replugging while streaming; the heavy
  callback. `tests/test_usb.py` expects the new endpoints. CHECK's AUDIO page: STEP 14 chooses USB.
- `tests/test_e1.py` `test_one_sample_opening_while_held_is_ignored` failed on this step's build: its 3 ms
  openings 9 ms apart assumed key samples exactly 6 ms apart, but samples ride the main-loop passes (on the
  emulator, gaps alternating 5.25 / 6.75 ms in a 12 ms pattern), and a 6.75 ms gap could catch two openings in a
  row, a genuine release. Twelve openings 10 ms apart now: never two in a row, and several sampled; the test fails
  again if the debounce is removed (checked). The firmware is unchanged.

### USB DRIVE: OK waits for the writes (2026-11-22)

macOS and Linux keep a copy's writes in memory and send them a moment after the copy looks finished, so OK on the
USB DRIVE page could end the drive in the middle of them and cut the file short. OK now starts a wait: the page
shows WAITING FOR THE WRITES TO FINISH and ends once the computer has written nothing for 2 s (at once if it wrote
nothing at all); OK or CLR again ends it at once. The quiet time is measured in `menu_service` from the write
count, so `usb.c` is unchanged. *Decided:* no automatic restart of the app afterwards; the menu stays, and choosing
the app loads the new package, as leaving the menu always works. `tests/test_usb_drive.py`: OK waits while a write
arrives late, restarts the wait on another, ends 2 s after the last; OK twice ends it at once. Checklist step 20
gains copying over the running app and pressing OK.

### UI toolkit, second part, E5 step 5 (2026-11-22)

The pieces around the widgets that every screen ended up needing, in `<enaga/ui.hpp>` as planned: `Line` (text,
padded numbers, fixed point, hex, note names, outside text made drawable, `add_if_fits`, `column`, `copy_to`),
`drawable`, `status_line` / `hint_line` with `body_top` / `body_bottom`, `Notice`, `bar`, `bar_centred`, `meter`
and `meter_db`. `ParamPage` draws its bars with `bar` (the same pixels). api.md now says LED writes go out only
when a level changes.
- `bar` placed values with a 64-bit division at first; the C674x has none, and libgcc's helper drags in its
  unwinder, which an app cannot link (`__exidx_start` undefined). The arithmetic is 32-bit now, halving a range
  wider than 2^22 first.
- `examples/widgets` uses all of it: the status line and hints on every page, a notice for each action, `Line`
  in place of its hand-written formatting, and a LEVELS page (F6) metering the input with peak marks and a
  centred PAN bar.
- Tests: tests/ui/host.cpp checks each piece's text and pixels (including a notice across the millisecond
  counter's wrap); `tests/test_widgets.py` adds the notice on the screen and gone after 1.5 s, and the meters
  dim in silence and lit with input on the emulator.

### UI toolkit, third part, E5 step 6 (2026-11-22)

`Grid`, `PadMap`, `FileBrowser`, and tabs and columns for `ParamPage`, in `<enaga/ui.hpp>`.
- **The pads are not a grid.** The plan said a 4 x 4 grid mirroring the pads; the panel has 15 pads in two
  staggered rows (hardware.md "Panel MCU"), so `PadMap` draws them that way, 16 px cells with the upper row offset
  by half a cell, and the general case, cells moved with the arrows, is its own widget, `Grid`.
- `Grid` keeps its lights in a 64-bit mask, hence `max_cells` 64. Right and left stop at a row's ends; VALUE runs
  through all cells in order.
- `FileBrowser` sorts as entries arrive (insertion into an index array; the file service lists in directory
  order). A listing still running when the browser moves on (OK into a folder, CLR, a new `open`) would deliver
  its entries into the new folder's list; requests run in order, so the browser counts the listings outstanding
  at the move and drops entries until that many have finished. Names of 64 bytes or more are left out rather
  than kept cut short, since a cut name gives a path that does not open.
- `ParamPage` tabs fall back to "2/3" when the names do not fit beside the title. Columns show five characters of
  name and value; `examples/widgets` now shows CUTOFF above 1 kHz as `4.5K` so it fits.
- `examples/widgets`: F7 PADS (the map labelled as a keyboard, lit by velocity while held), F8 FILES (from the
  root), F1 switching SOUNDS between list and grid and EDIT between rows and columns, and EDIT's groups as tabs.
- Tests: tests/ui/host.cpp (also run under the address and undefined-behaviour sanitizers while writing) checks
  grid movement, scrolling and drawing, the pads' places, tabs and columns, and the browser against a hand-driven
  file service: sorting, filtering, going in and up, errors, late listings and over-long names.
  `tests/test_widgets.py` adds the grid, the tabs and columns, pads lighting the map, and browsing a card with
  `/SAMPLES/Drums/kick_01.wav` on the emulator.

### What the first outside apps ran into, E5 step 7 (2026-11-22)

A list from a developer who wrote an app on 0.2.0, worked through in order.
- **64-bit division.** libgcc's `_divdi3.o` and its relatives carry unwind tables naming
  `__c6xabi_unwind_cpp_pr3`, which pulls in libgcc's unwinder, whose `__exidx_start` / `__exidx_end` the app
  linker script never defines (it discards `.c6xabi.exidx`): `undefined reference to __exidx_start`, far from the
  cause. Defining the symbols would link the unwinder into every app that divides; instead the runtime defines
  `__c6xabi_divlli`, `__c6xabi_divull`, `__c6xabi_remlli` and `__c6xabi_remull` (shift and subtract, a zero
  divisor is `fatal`), which come before libgcc, so its objects are never linked. libgcc's other helpers
  (shifts, multiplies, float) carry no unwind references. cxxcheck had an `int64` division check all along, but
  on constants the compiler folded; it now divides `volatile` values, signed and unsigned, and the old runtime
  fails to link it exactly as reported.
- **Strings.** `<enaga/string.h>` declares the runtime's `memcpy`, `memmove`, `memset`, `memcmp`, `strlen`, and
  the new `strcmp`, `strncmp`, `strchr`, `strrchr`. Not a plain `<string.h>` in Enaga's include folder: that
  would also shadow the system's in host builds of Enaga's headers (tests/ui). cxxcheck checks each.
- **`ParamPage` speed.** `Param::step` (per detent), and acceleration for parameters of more than 100 steps:
  turning the same parameter the same way within 60 ms counts three, within 30 ms eight. Encoder events come
  once a main-loop pass with the detents since, so the page times them itself (`enaga::ms`). It follows the
  parameter, not the knob, so flipping groups starts afresh. The times are guesses for the unit to settle; the
  widget tests now turn at 80 ms a detent for exact values, and check a 12 ms spin separately.
  `set_values` swaps the value array and keeps the group.
- **Font.** `< ( ) , _ ' * [ ]` added (drawn for Enaga, in the font's 5 x 7 style). Lower case always drew as
  upper case, so `ui::drawable` now says so; api.md had said other characters are left blank, when they draw as
  `?`. `Line::shown` keeps `_` now.
- **Emulator script.** `Emulation(card_mib=...)`, `turn()` (moved from the dry run, which still exports it),
  `power_off()` and `card_file()`; the command line's `--card-mib`, `--file`, `--turn`, `--power-off` and `--get`,
  and `--help` shows the whole description, `audio.wav`'s format included. `Emulation` now sets the encoders'
  pins at rest itself.

### Enaga's screens and the synth on the newer work, E5 step 8 (2026-11-22)

What steps 5-7 offer, put to use where Enaga and its example drew things by hand.
- **The synth** (an exception to "bug fixes only", as its job is to show how an app is written): the status line
  (patch, voices, load), the PATCH list as a `ui::List` (UP / DOWN now move it as well as VALUE, and it stops at
  the ends rather than wrapping; the loaded patch is marked `>` rather than with a block, and empty slots are no
  longer dimmed), `ui::bar`, a `Notice` for its messages, and `Line` in place of its own number and text helpers,
  in `params.cpp`'s formatting too. Paths stay hand-built: a `Line` is a screen's line, shorter than a path.
  Pressure now comes from `on_pad_pressure` (Enaga's aftertouch, from the pad's resting reading after the hit)
  rather than the synth's own curve over raw readings, which began at the press threshold, so a hard hit no
  longer read as pressure.
- **Not** `ParamPage`: the synth's groups hold two to four parameters picked from one table, and their values are
  `int16_t` in the engine, written with single stores the audio context reads. `ParamPage` wants four to a group
  in order and an `int` array; the synth draws its rows the same way instead.
- **The menu, SETTINGS and USB DRIVE pages** (C, in the firmware, so not the C++ toolkit): `ui_title`,
  `ui_hint` and `ui_cursor_bar` in `menu.c` draw the toolkit's frame: a rule under the title, hints on the bottom
  rows (120 and 110), and the lit bar for the current line. SETTINGS now marks its line with the bar instead of
  `>`, at 11 px a row like a `List` (eight on screen, with the same marks when there is more).
- **The template** shows the frame too: a status line with the note playing (`Line::note`), the parameter page
  under it and a key hint at the bottom; its ATTACK and RELEASE (0-2000 and 0-4000 ms) now speed up when turned
  quickly. getting-started.md's rules point at `Line` and `<enaga/string.h>`.

### USB audio on a computer: refused requests hung it (2026-11-22, unit session)

On the unit the computer listed the audio device, but playing to it hung the player and Audacity could not record.
On the emulator, the request computers send as a stream starts, SET_CUR of the endpoint's sampling frequency
(UAC1 5.2.3.2.3.1, sent although the descriptor offers no controls), timed out rather than stalled. Two faults:
- **Refused requests never stalled.** TinyUSB's MUSB port leaves the SETUP's RXRDY parked when the request has no
  data stage or an OUT one, and its EP0 stall wrote SendStall without servicing it; the core went on NAKing, and
  the computer's control transfer timed out (seconds, then a hang). The stall now services RXRDY too (vendored
  README); `tests/test_usb.py` refuses a request of each shape and expects a stall and a working device after,
  and fails on the old code. The emulator's host had only ever sent requests the device knew.
- **The sampling frequency was refused.** `usb_audio.c` now accepts SET_CUR (a rate other than 48,000 is logged,
  not refused mid-transfer) and answers GET_CUR / MIN / MAX / RES with 48,000. Anything else for the audio
  interfaces or endpoints is refused and logged on the status page as `USB REQ <type> <request> <value> <index>`
  (the first eight), so the next surprise shows itself. `tests/test_usb_audio.py` covers both.

### Unit session 6: USB DRIVE and USB audio on Windows (2026-11-22/23)

USB DRIVE and USB audio failed on the unit; both work since round 4 (below).
Build under test: `a24ba51d` (branch `usb-audio-requests`, c9df676), card a 4 GB Toshiba microSDHC in a PNY
adapter.
- USB DRIVE: Windows lists the drive but asks to format it, with endless errors until the page is ended. Ending
  it leaves the card unusable until the unit is switched off: `MOUNT 3 -2 00000010`, `SD CYCLED MOUNT 3` (ACMD41
  no response after CMD8 answered). The size is right: `CSD 400E0032 5B590000`, `CSD 1D177F80 0A40008D`,
  `CARD 7626752 SECTORS` (CSD 2.0, C_SIZE 7447). Ruled out: size, MSC offset handling, caches (sd_read copies
  by CPU, no DMA). Untested ideas: what data Windows gets back (misaligned accesses in FIFO code, which the
  emulator may not model as the C674x does; bulk IN on the real MUSB), and what leaves the card unanswering.
- USB audio: after the request fix (9775a5e) the streams start (`USB AUDIO OUT ON`, `IN ON` / `OFF`), but a
  video player playing to the unit still hangs; Audacity records silence (CHECK plays nothing unless STEP 1-3,
  so that may be right). The `UA O.. I..` STATUS line never appeared: either packets never moved and the
  streams were off when looked at, or a crash record took its row. Suspect: the SOF interrupt reaching the CPU
  through the TI wrapper on the real chip (the emulator gates SOF by the core's INTRUSBE; ENAGA_USB0_SOURCES
  includes USB bits 16-24).
- Windows session's findings (`~/smpltrek-debug/FINDINGS.md` on the user's machine): over USB the 4,534 sectors
  Windows got match the card reader's byte for byte. The failure is a 128-sector READ(10) cut short: 57,856 or
  58,112 of 65,536 bytes (seven 8 KiB chunks, then 8 or 12 packets of the eighth), then the CSW (passed, residue
  0), after 5 to 35 good reads; Windows waits 20 s, cancels, and the drive reports no medium. Every control
  request answered OK. Isochronous: Windows completes its own URBs at once with USBD_STATUS_INVALID_PARAMETER
  (0x80000300), 10 packets of 192 (OUT) or 196 (IN) bytes, ASAP: nothing reaches the wire. No MIDI device
  appears in Windows at all (USB MIDI was only ever tested through WSL).
- Fix tried for the drive: `process_epin_isr` wrote the next packet on every TX interrupt without checking the
  FIFO had room; an extra TX interrupt with TXRDY still set overwrote an unsent packet and counted it, so a chunk
  "finished" early. It now skips while TXRDY is set and counts the skips (`USB TX BUSY n` logged when the page
  ends); drive read / write failures log the SD driver's code, command and status (`DRV R -3 C18 0008`). The
  emulator never delivers such an interrupt, so `test_large_reads_as_windows_makes_them` (128-sector reads) is
  coverage, not a reproduction.
- Round 2 (`FINDINGS2.md`): **Windows ran the unit at high speed** (USB Device Tree Viewer, the xHCI trace's
  DeviceSpeed 2). The core's POWER.HSENAB is on after reset and nothing cleared it (the original firmware writes
  POWER = 0x40; TinyUSB only ORs SOFTCONN in), so the core chirped. At high speed the full-speed descriptors mean
  other things: isochronous bInterval 1 is 125 us, so usbaudio's 10-packet URBs are not whole frames and the
  stack rejects them (USBD_STATUS_INVALID_PARAMETER, never dispatched); bulk at 64 bytes is illegal there (the
  drive's BABBLE). `enaga_usb_phy_start` now clears HSENAB. The drive's photo showed no USB TX BUSY line: the
  TX guard (kept, harmless) was not the cause. Windows groups interfaces 0-3 as one usbaudio function (the AC
  header's baInterfaceNr), so MIDI is usbaudio's, with no MIDI child; worth checking once audio works.
- **The remount failure was the SD driver**: `sd_init` kept the RCA from the last start-up and sent it with
  CMD55 before ACMD41; a card just reset answers CMD55 only for RCA 0, hence `MOUNT 3 -2 00000010` after every
  USB DRIVE and the power-cycle retry. It now starts from RCA 0; `test_ok_ends_it` checks the CMD55 arguments in
  the emulator's SD trace and fails on the old code.
- The emulator now matches the hardware on both (done by its agent from our brief, 2026-11-23): POWER resets
  to 0x20 (HSENAB on), each bus reset picks the speed from HSENAB and sets HSMODE, and `usb_state()` reports
  `speed` and `high_speed_resets` (its host still sends only full-speed traffic); the card answers CMD55 only
  for RCA 0 before CMD3 and only for its own RCA after. With the two firmware fixes reverted, `test_usb` and
  five `test_usb_drive` tests fail; with them, all pass. `test_usb` also checks HSMODE and `high_speed_resets`.
  Not asked for yet: high-speed rules in the host (512-byte bulk, bInterval in microframes, device qualifier),
  needed only if Enaga moves to high speed on purpose.
- Round 3 (`FINDINGS3.md`, build `ea4d223f`, 2026-11-23): the unit enumerates at Full-Speed, playback works at
  the USB level (EP 0x03 OUT, all URBs succeed), apps survive USB DRIVE. Still failing:
  - **USB DRIVE never mounts**: the drive sends INQUIRY's 36 bytes and then never its CSW (from plug-in; earlier,
    a CSW then no sense data). Cause, from SPRUH79C 33.2.7.1.2.1.2: with double packet buffering TXPKTRDY clears
    and the interrupt comes when a packet is *loaded*; when it is later sent there is no interrupt. TinyUSB's
    MUSB port waits for FIFONOTEMPTY to clear before completing an IN transfer, so the completion never came
    (at high speed the packet had usually gone before the ISR looked). Bulk endpoints are now single-buffered.
    The emulator raises an interrupt as each packet leaves, so it could not show this (relay below).
  - **Recording babbles**: 97.7 % of EP 0x83 IN packets end in BABBLE_DETECTED, two good packets every 134
    frames, though the samples in the good ones are right and continuous (the packets carry 48 frames each).
    Not explained. Diagnostics: STATUS LEFT / RIGHT choose `usb_audio_in_mode` (0 double-buffered with both halves
    loaded and ISOUPDATE, as before; 1 one packet a frame with ISOUPDATE; 2 the same without; 3 single-buffered
    without), shown as `M` on the UA line and taken when a stream starts; the stream's end logs
    `IN M<mode> L<underruns> U<ring gaps>`. UNDERRUN is now cleared without writing TXPKTRDY back (the
    read-modify-write committed a packet whenever both halves were full).
  - For the emulator (via the user): with double packet buffering, a TX endpoint interrupts when TXPKTRDY
    clears (at the load, if the other half is free), not again when the packet is sent.
- Round 4 (build `9a4d6133`, 2026-11-23): **USB DRIVE works**: a 102 MB file copied to it and back is identical,
  the drive mounts, ejects and keeps the apps. Writes ran at about 155 KiB/s (11 minutes), about the unit's
  single-sector write speed, though the drive writes 16 sectors a command; the limit was not yet known (later logs,
  from "USB DRIVE's time"). **USB audio works** in IN modes 1-3 (`L0 U0`) and fails in mode 0 (`U4006`: the ring emptied twice
  as fast, so with two packets pending the core sent more than one a frame, which is the babble). Playback no
  longer hangs the player; the meters follow it. Now fixed at one packet a frame, double-buffered, with
  ISOUPDATE; the selector is gone, and the end of a recording logs `USB AUDIO IN L<underruns> U<ring gaps>`.
  One packet a frame needs the SOF handled within a frame, which an app callback longer than 1 ms prevented
  (`test_a_heavy_callback_does_not_cost_packets`: a quarter of the packets empty, samples lost), so the USB
  interrupt now nests in the app's callback, as the watchdog, UARTs and SYNC IN already did.

### Version 0.3.0

`VERSION` in `firmware/build.py`, `ENAGA_VERSION`, the USB device release (`bcdDevice` 0x0030), the README and the
getting-started version go to 0.3.0 for E5's work so far: battery and power, SYNC polarity, USB DRIVE, USB audio,
the UI toolkit's additions, runtime 64-bit division and `<enaga/string.h>`, and the USB fixes from unit session 6.
ABI_VERSION stays 0: apps built for 0.2.0 must be rebuilt.

### Long names on the emulator tools' cards (2026-11-24)

An app with a file browser needed samples on the panel's card. `tools/panel.py` now takes `--file CARD_PATH=LOCAL`
(repeatable) and `--card-mib` (default 64), as `tools/emulate.py` already did. Both tools now build their cards with
`tools/card.py`, through the firmware's own FatFs configuration, instead of the emulator's `media.build_card`. That
builder's FatFs has long names off, so `--file` paths had been limited to 8.3. Now a card holds any name the unit
can read, spaces and Unicode included. `card.py` gains `file_args()` for the options: it expands `~` and stops on a
missing local file. `make()` checks the local files before it starts and raises `CardFull` when a file does not fit;
the tools report that with a hint to use a larger `--card-mib`. A `--file` path that is an app's `APP.ENA` (FAT
names ignore case) is an error. `tests/test_card_files.py` covers the panel's card, the widgets example browsing to
a long name on an `Emulation` card, and the errors.

### Fast memory measured and set aside (2026-11-24)

Part of L2 (or L1D, or the 128 KiB of shared RAM) as RAM that apps could allocate from was drafted for 1.0 and
measured on the unit first, by a MEMORY page added to CHECK on the branch `fast-memory` (not merged; it holds the
page, the draft and the full table). Three loops (a delay line, random interpolated reads, one pass) timed on
buffers in DDR, L2 RAM, L1D RAM and shared RAM across eight cache splits, firmware 0.3.0:
- L2 RAM was 1-4% faster than the same 64 KiB buffer in DDR through the cache. L1D reaches L2 RAM and L2 cache the
  same way, so L2 RAM only saves the misses of a buffer the cache would drop.
- L1D RAM gained nothing; halving L1D cost a 64 KiB delay line 7%.
- Shared RAM was DDR's speed cached and 3-8 times slower uncached.
- A smaller cache cost random reads on a 1 MiB buffer 13-21% and the LOAD page's voices up to 7%.

So Enaga keeps L2 and L1D all cache, and apps get no fast-memory API. The original firmware also makes all of L2
cache (it keeps 16 KiB of L1D as RAM for its audio DMA buffers). Not measured: an app whose code and data together
overflow 256 KiB; if one turns up, the branch's MEMORY page can be rerun.

### Register writes diffed against the original firmware (2026-11-24)

The smpltrek-re side captured the original firmware's register accesses in the emulator, phase by phase (its
`docs/stock-register-writes/`: USB0, the codec and I2C0, McASP0 and EDMA, MMC/SD and the SD commands), and gave the
emulator a capture (`capture_start` / `capture_take`, `codec_log`, `sd_log`). `tools/register_capture.py` runs
Enaga through the same phases with the same ranges and raw format (the input app: boot, USB attach, bus reset,
enumeration, MIDI out, the audio interfaces on, streaming and off, suspend, detach, each input route, power-off;
the battery app: USB DRIVE opened, read, written and ejected, with the remount). The emulator's own
`stock_register_tables.py --raw` lays it out like the stock tables. What the diff shows:
- **Fixed: USB0 touched before it was powered.** TinyUSB's `dcd_init` reads and writes INTRUSBE and clears the
  wrapper's interrupts before its PHY hook, which is where Enaga enabled PSC1 module 1. Accessing a module that is
  still off is undefined on the chip (it worked on the unit, and the core's reset just after undid the writes; the
  original firmware never does it). `usb_init` now starts the PHY before `tusb_init`, and the hook skips a second
  start. `test_usb.test_no_module_is_touched_while_powered_off` runs both capture runs (boot, USB attach,
  enumeration, MIDI, audio streaming, suspend, detach, the input routes, power-off, a USB DRIVE session) on the
  emulator's PSC violation log and expects no access to a module that is not enabled; it fails on the old order
  (3 at boot, all in `dcd_init`) and skips on an emulator without the log.
- **The same as the original:** the PHY bring-up (CFGCHIP2 0x0972, PSC, CTRLR reset, the clock-good wait, POWER 0
  then 0x40), the codec's whole start-up (49 writes against Enaga's 42: the same values in the same order; the
  extra seven are the original's first route), every McASP0 register, the SD clock (CLKRT 3) and the card's
  start-up commands with CMD55 at RCA 0 until CMD3. The input routes put the same input into the same converter
  as the original's for every source (byte for byte the original writes 21 and 24 as 0xFC when it changes route,
  Enaga keeps the 0xF8 both write at start-up), with the HIGH levels at +10 and +21 dB.
- **Different by design, kept:**
  - The audio DMA buffers are in DDR (the original's are in L1D RAM), with 128-frame blocks against 256, and a
    transfer-complete interrupt.
  - The SD driver moves data by CPU with multi-block commands; the original uses EDMA, and also sends CMD6 (high
    speed) and ACMD51, at the same 23 MHz clock.
  - USB: the audio IN FIFO is double-buffered and loaded for the next frame (ISOUPDATE), where the original's is
    single-buffered without ISOUPDATE. The original's way of knowing a packet went (TX interrupt, never
    FIFONOTEMPTY) is safe only single-buffered; Enaga's audio class serves IN on SOF and does not depend on it.
    MIDI and the drive's bulk endpoints are single-buffered, 64 bytes, as the original's.
  - USB: SOF interrupts only while a stream is open (the original keeps them on); TinyUSB masks and unmasks the
    wrapper's interrupt around its critical sections (about 2,500 pairs over the run), which the original never
    does; the endpoint interrupt enables follow the open endpoints (the original enables all).
- **The original's card-reader mode runs at high speed:** it resets USB and comes back with HSENAB left on, a
  mass-storage-only configuration and CPPI DMA. Enaga's drive is a function of the full-speed composite device. At
  about 150 KiB/s the drive is far from full speed's limit, so this is not yet the bottleneck.
- **Emulator reset values:** 13 registers the original writes differ from SPRUH79C in the model (the USB interrupt
  enables, McASP clock controls, ICSAR, CFGCHIP2, SUSPSRC, MMCST1). Enaga writes each whole (the endpoint
  interrupt enables at the first bus reset, before any endpoint can interrupt) or only reads status, so none
  affects it.

### From PR #1's list: sample formats, rate conversion, the whole run's audio, two notes (2026-11-24)

PR #1 (an outside developer) brought a fix and two doc notes, and offered two more things. The fix, 64-bit
division in apps, went into 0.3.0 (E5 step 7). The rest is done here, written afresh (the PR's code for the offers
was never posted):
- **Sample formats** (`runtime/dsp/sample.c`, `<enaga/dsp.h>`): `enaga_pcm_to_float` and `enaga_pcm_to_int16`
  from 8-bit unsigned, 16-, 24- and 32-bit signed and 32-bit float WAV data, read byte by byte (any address: the
  C674x rounds a misaligned word access down), every `stride`-th sample to take a channel out of interleaved data;
  int16 rounded and saturated. `enaga_int16_to_float` and `enaga_float_to_int16` go back and forth for playing
  and recording; `enaga_pcm_format` maps a `wav::Format` to the format.
- **Rate conversion:** a streaming 64-tap Kaiser-windowed sinc (beta 8.6) in 64 interpolated phases, cut off at
  0.95 of the lower rate's Nyquist, with the ratio exact in 32.32 fixed point (no drift) and no division (the
  ratio by shift and subtract). Measured on the host: from 44.1 kHz flat to 19 kHz, -0.6 dB at 20 kHz; from 96
  kHz, 26 kHz -44 dB and 28 kHz and up -89 dB or more (32 taps lost 2 dB at 19 kHz and let 26 kHz through at
  -24 dB). Output 0 is input 0's instant; any blocking gives the same samples (tested with 7 inputs and 3 outputs
  a call). About 128 multiply-adds an output: for converting on load, not per voice. `Resampler`
  (`<enaga/dsp/sample.hpp>`) wraps it; a second channel shares the first's 16.6 KB table.
- **The whole run's audio:** `Emulation(keep_audio=True)` drains the emulator's capture ring (0.68 s) every run
  slice through `audio_tail`, keeping left and right in step if words are ever lost; `tools/emulate.py` uses it,
  so `audio.wav` covers the whole run and the report gives its length and any lost words. The panel's sound
  still breaks up, as it runs slower than real time; that is not addressed.
- **api.md:** the knob pushes' numbering (`PUSH_B` is 0, `PUSH_A` 1, unlike the encoders' A-D) in the keys table and
  a note under it; `<atomic>` read-modify-write works on 32-bit types only (8- and 16-bit fail to link), in the
  wording given in the review.

### Math: fast functions and the standard float functions (2026-11-24)

The first of the library additions before the API review. Apps had a dozen math functions and no libm at all:
`sqrtf`, `tanhf`, `powf` or `sinf` in radians failed to link, and there was no `<cmath>` or `<math.h>` to include.
- **Fast math** (`<enaga/dsp/math.h>`, `enaga::dsp`): `sqrt`, `rsqrt`, `tanh`, `sin`, `cos` and `tan` in radians,
  `atan`, `atan2`, `asin`, `acos`, `log`, `log10`, `pow`, `db_to_gain`, `gain_to_db`, `abs`, `copysign`, `wrap`.
  Inline, without branches or division, the same results from GCC and cl6x. Polynomials fitted near-minimax on the
  host (Lawson's reweighting) and measured in float: `tanh` an odd degree-9 polynomial below 0.55 and
  1 - 2 / (e^2x + 1) above, relative 6e-7; `atan` degree 15 on [0, 1] with 1 / x beyond, absolute 5e-7; `sqrt`
  three Newton steps from the bit guess, 3e-7. `log2` moved from absolute 1e-4 (degree 6 on [1, 2)) to 2e-7
  (degree 8 on [sqrt(1/2), sqrt(2))), so `pow` and decibels are usable; the meters use it. `enaga_sqrt_buffer`
  and `enaga_tanh_buffer` (saturation with a drive), pipelined by cl6x at 8 and 18 cycles a value.
- **libm** (`runtime/libm.c`, `include/libm/math.h` and `cmath` on GCC's system include path): the C standard's
  float functions, from `sinf` to `fmodf`, built into the DSP library's archive so an app links only what it
  calls. Each works in double, which the C674x adds, multiplies and converts in hardware, and stays within 1 ulp
  over the whole float range. sin, cos and tan reduce their argument by Cody and Waite below 1.6e6 and by Payne and
  Hanek's method above, with 2/pi's bits from mpmath, so `sinf(1e30)` is right. No run-time division (cl6x's would
  need TI's library): 1 / x is the float guess refined in double. Rounding, `fmodf` (long division of the
  mantissas), `frexpf` and the rest are exact.
- **Only float:** the double functions are left out, and `<cmath>` deletes their overloads, so `std::sin(1.0)` is a
  compile error rather than a silently slow double computation. Decided here; the review may revisit it.
- **Tests:** `tests/test_dsp.py` builds libm for the host under other names and measures every function against
  the host's libm on random bit patterns and sweeps: all within 1 ulp, the exact ones bit for bit. It also covers
  the fast functions' stated accuracy. `tests/test_math.py` runs `tests/apps/math` on the emulated C674x and checks
  11,515 results against Python's math. The cl6x and GCC builds give identical bits. A double call fails to
  compile.
- **Cost** (emulator, per call; its cycle counts are not exact for pipelined loops, so relative only): `std::sin`
  about 300 cycles against `enaga::dsp::sin`'s 80; `std::pow` 830 against 195; `std::tanh` 780 against 200.

### Samples, their player and loader, the queue, voice allocation (2026-11-24)

The second of the library additions before the API review: what a pad sampler needs, so one can be built almost
entirely from library parts.
- **`dsp::Sample`** (`<enaga/dsp/sample.hpp>`, C `enaga_sample`): float frames in memory, mono or stereo
  interleaved, at a rate. `allocate` returns false when the heap has no room, through a new `new (std::nothrow)` in
  the app runtime (with `std::nothrow` itself, which libsupc++ would define), so a sampler can refuse a sample
  that is too large instead of stopping. Float, not int16: simpler players and the same code as the rest of the
  library, at 192 KiB a second of stereo (about ten minutes of the heap); int16 storage could come later.
- **`dsp::SamplePlayer`** (C `enaga_sample_player`, `runtime/dsp/sample.c`): a 32.32 position (no drift), 4-point
  Catmull-Rom interpolation (exact at whole frames), start and end points, reverse, forward and ping-pong loops
  entered when the playing reaches them, and a loop switched off at release to play out. `render` writes raw
  frames for an app's own envelope and pan; `render_add` mixes with gains ramped across the block (click-free),
  taken at once on the first block so attacks stay sharp.
- **`wav::Loader`** (`<enaga/wav.hpp>`): a WAV into a Sample in the background, 16 KiB a step through `File`
  reads, converted (`enaga_pcm_to_float`) and resampled to 48 kHz per channel with a shared table, frames split
  across chunks carried over. Data starting past the first 16 KiB (long chunks before it) is found by reading up
  to 1 MiB of header; a data size of 0 reads to the end of the file. Errors: the file service's, `not_wav`,
  `no_memory`. `cancel()` waits for the file service's callback (it still comes, with `ENAGA_FILE_CANCELLED`)
  before freeing its buffer; a Loader must outlive its load. Found by its test: a file that is not a WAV was loaded
  with the previous file's format; the parse result is now checked.
- **`enaga::Queue<T, N>`** (`<enaga/queue.hpp>`): the single-producer, single-consumer ring the docs recommended
  but apps had to write; indices written by one side each, `std::atomic_signal_fence` between an item and its
  index (a compiler fence, enough on one core).
- **`VoiceAllocator<N>` and `NoteStack<N>`** (`<enaga/dsp/voices.hpp>`): the synth's allocation (a silent voice,
  else the oldest released, else the oldest held; unison and legato) and its held-note stack for mono and legato,
  made generic over the app's own voice array. The synth now uses both, and the Queue for its note events; its
  tests pass unchanged. Small difference: a key pushed again on the stack moves to the top instead of appearing
  twice.
- **Tests:** host (`tests/dsp/host.cpp`): the queue wrapping its indices, allocation order, release by key, unison,
  legato age, the stack; the player exact at rate 1, a ramp interpolated at a quarter rate, reverse, both loops,
  play-out, stereo, `rate_for`, the gain ramps, a failed allocation. Emulator (`tests/test_sampler.py`,
  `tests/apps/sampler`): 16-, 24-, 32-bit, 8-bit and float files, mono and stereo, at 22.05, 44.1, 48 and 96 kHz,
  converted or kept, a 40 KB chunk before the data, a size field of 0 with a partial last frame; exact values where
  nothing is converted, within 2e-3 of the sine where it is (0.015 for 8-bit); not a WAV, a missing file, a
  cancelled load; the loaded sample played at 1 kHz.

### Step sequencing, music helpers, parameter smoothing (2026-11-24)

The third of the library additions before the API review.
- **`<enaga/sequencer.hpp>`** (`enaga::seq`): `StepClock` turns `clock::ticks` into steps of any length in ticks
  with swing (0.5 to 0.75 of the way through each pair, to the nearest tick) and gives each step's index, count,
  pass and frame; stateless, so the clock's locates and catch-ups need nothing special. `NoteOffs<N>` holds notes
  until their length in ticks has run and ends them through a callback or as MIDI note-offs; it also ends a note
  when time goes back before its start (a locate), ends the same note before it is started again (so the old
  note-off cannot cut the new note), ends the soonest due when full, and ends all at a stop; tick arithmetic is
  wrap-safe. `chance` and `every(a, b, pass)` (the a-th of every b passes) for probability and conditions. The
  pattern itself stays the app's.
- **`<enaga/music.hpp>`** (`enaga::music`): `note_name` (60 = C4, or C3 by choice; sharps or flats), fourteen scales
  as 12-bit masks with names for menus, `in_scale`, `quantize` (ties to the lower note), `degree` (a scale across
  pads, negative indices going down), `note_hz`, note lengths with `dotted` and `triplet`, and tempo to seconds,
  milliseconds, frames and Hz.
- **`dsp::Smoothed`** (`enaga_smoother`, `enaga_smoother_render` in `runtime/dsp/envelope.c`): a one-pole glide to
  within 1 % of a new value in the time set, per sample, as a block function, or a whole block at once for settings
  recomputed per block.
- **Tests** (host): note names at the edges and both conventions, scale sizes, quantising with ties, degrees up
  and down, tempo conversions; straight and swung steps, `step_at` and `tick_of`, a step after a locate; note-offs
  due, retriggered, after a locate back, when full, all at once, across the tick counter's wrap; `every` and
  `chance`; smoothing's time, `render` equal to steps, `advance` equal to a block of steps.

### Dynamics, a DC blocker, a bitcrusher, the waveform view (2026-11-25)

The fourth of the library additions before the API review.
- **`<enaga/dsp/dynamics.hpp>`** (C in `runtime/dsp/dynamics.c`):
  - `Compressor`: feed-forward, stereo linked, peak detection, a soft knee (quadratic across its width), and the
    gain reduction smoothed in dB with attack and release time constants. It takes a side chain (`key_l` /
    `key_r`) for ducking, and reports `reduction_db()` for a meter.
  - `Limiter`: look-ahead. Each sample's needed gain is held for at least the look-ahead L (the minimum over the
    current 16-sample block and the last ceil(L / 16) blocks, a little longer than L, so it errs safe), released
    where it rises (the reduction, 1 - gain, fades by a one-pole and is flushed to exactly 0 below 1e-7, so the
    gain gets back to exactly 1), and averaged over L (a box filter); the signal is delayed L - 1. When a peak leaves,
    the box holds L values all at or below its need, so the gain is down to it, reached in a straight line. A
    clamp at the ceiling catches rounding. The box keeps gain - 1, so with nothing to limit the gain is exactly 1
    and the signal passes untouched. The box sum is rebuilt each block, so the running sum does not drift. L is at
    least 16 samples, so each block reads its delay lines and box apart from its writes, and cl6x pipelines the
    loops (ii 14 to 2-3 for the delay loops).
  - `Bitcrusher`: bits 1-24 (fractions too), held rate up to the sample rate, no filtering. The phase is a Q31
    integer and every sample is quantised, the ones taken kept: no branch, ii 7 in stereo (it was not pipelined).
- **`DcBlocker`** (`enaga_dc_blocker`, in `filter.hpp` / `filter.c`): y = x - x1 + r y1, r = exp(-2π fc / rate).
- **`ui::Waveform`**: min / max per column of a sample (both channels together), read when the view changes and
  kept, so draws cost nothing; zoomed in past a frame a column, a line through the frames. `show`, `zoom` (keeping
  a frame in place), `scroll`, `mark`, `column` / `frame_at`, `refresh(frames)` for a growing recording.
  `ui::scope` draws a short buffer the same way, without keeping anything.
- **Tests** (host): DC blocker (an offset gone, 1 kHz passes, -3 dB at 10 Hz, block = steps); bitcrusher (on the
  grid within half a step, held at 12 kHz, mono = stereo's left); compressor (static curve, knee, makeup, attack
  and release time constants, side chain, chunking changes nothing); limiter (no sample over the ceiling on noise
  bursts 12 dB over, spikes 20 dB over at look-aheads from the least to the most, smooth gain, the input exactly
  and `latency()` late below the ceiling, a sine at the ceiling and the input exactly again after the release, blocks of any
  size the same, mono = stereo's left); waveform pixels (steps, stereo, zoomed-in line, marks), zoom, scroll,
  frames and columns both ways, a growing recording, the scope. A scratch app with each piece builds for the
  target with cl6x.

### Tests on a PC for app developers, and the sampler example (2026-11-25)

The fifth and last of the library additions before the API review.
- **`tools/host_test.py`**: each `tests/*.cpp` in an app's folder is a program, built with the PC's g++ / gcc
  together with every `.cpp` and `.c` of the app, `runtime/dsp`, and `runtime/host/host.cpp`, then run in the
  build folder. The spike first: the synth's whole folder compiled and linked on the PC against a stub host table
  with no warnings, so the tool builds whole app folders, with no per-app setup. `--sanitize` adds ASan and UBSan;
  a crash is reported with its signal (the test's output is line-buffered, so what it printed before is kept);
  exit status 0 / 1 failed / 2 did not build.
- **`runtime/host/host.cpp`**: the stand-in host table. Log printed and kept, MIDI kept, `ms` set by the test, a
  clock at a set tempo (each tick placed by its own frame from the start, so nothing drifts: exactly 192 ticks a
  second at 120 BPM, where adding a fraction per block gave 193), no card, `fatal` ending the test with status 3,
  everything else inert.
- **`<enaga/testing.hpp>`**: signals (sine, impulse, noise), `render` / `process` a block at a time as `audio()`
  does, measurements (peak, RMS, mean, frequency, first frame above, gain at a frequency), `Checks`, WAV out
  (float) and in (any format Enaga reads, through `wav::parse` and `enaga_pcm_to_float`), and the stand-in host's
  controls. It refuses to compile for the C674x.
- **Considered and left out: an app runner** (the app's sources on the PC driven by a script of pads and knobs).
  It would be a fast, inaccurate second emulator: two contexts run one after the other, no load or memory limits,
  64-bit pointers, and a second implementation of the firmware's services to keep in step. The emulator is public
  (smpltrek-re) and runs the real thing, so the docs point there for whole apps.
- **`examples/sampler`**: a WAV on each of the 15 pads (F1 browses /SAMPLES; `wav::Loader` loads in the
  background), START / END / PITCH / LEVEL on the knobs (END before START plays backwards), the waveform with
  START and END marked, VALUE zooming around START, eight one-shot voices (`VoiceAllocator`, `SamplePlayer`)
  through a `Limiter`. The engine is apart from the app and talks to it only through a queue; loading a new
  sample onto a pad first silences the pad's voices and waits for the audio context to say so (`silence()`,
  `silenced()`), so no voice reads a sample being replaced.
- **Tests**: the sampler's engine on the PC (pitch, level, length, trims, reverse, the limiter with all pads at
  once, silencing, an empty pad); with the reverse and the silencing broken on purpose it fails, and with the
  silencing broken, `--sanitize` names the null read in `sample.c`. `test_host_test.py`: passing, failing,
  crashing and non-compiling tests, the helpers, the stand-in host's log, MIDI and clock, and the sampler's tests
  plain and sanitised. `test_sampler_example.py` (emulator): load through the browser, 44.1 kHz made 48 kHz, the
  waveform's pixels, 1 kHz from the pad, 2 kHz at +12, START past the tone silent, no audio overruns.
  `test_sdk.py`: the sampler builds from the SDK byte for byte, and the SDK's `host_test.py` runs its tests from
  a copy outside the SDK.

### The USB debug port (2026-11-25)

Step 1 of the USB work: Enaga's log, its state, the screen and memory over USB, so a session on a unit needs no
photographs of STATUS.
- **A second MIDI cable** on the existing bulk endpoints (`firmware/usb/usb_debug.c`), named "Enaga Debug" by its
  jacks' string. A serial port (CDC) was not possible: USB0 has endpoints 1-4 each way, MIDI, audio and the drive
  use six of the eight, and CDC needs three. Received bytes are read per cable (`tud_midi_n_demux_stream_read`);
  cable 0 goes on to the MIDI parser as before. The debug port writes whole event packets on cable 1
  (`tud_midi_packet_write`), so it never mixes with cable 0's byte stream.
- **Protocol:** SysEx `F0 7D 45 <command> ... F7` (non-commercial ID). HELLO, LOG ON / OFF (the 32 lines kept,
  then each new one, numbered, with a LOST message for lines overwritten before they went), STATUS (NAME VALUE
  lines), SCREEN (the canvas, a row a message), PEEK (1-32 words of RAM, the USB0 wrapper or SYSCFG0; not the MUSB
  core, whose interrupt registers clear on read). Requests wait for the message under way to end.
- **Staying out of MIDI's way:** silent until the computer asks; sends only when cable 0's queue is empty; fills at
  most 128 bytes of TinyUSB's 512-byte MIDI IN buffer (`tud_midi_n_write_available`, added to the vendored MIDI
  driver), so a note waits behind at most two packets of debug data, even during a screen. A computer that stops
  reading for 2 s stops the log and the answer (the message under way still ends whole). The user chose no on/off
  setting: the port is inert unless used, and adding or removing it would change the descriptors, which Windows
  caches per VID / PID.
- **`tools/usb_debug.py`**: python-rtmidi on Windows, macOS and Linux; finds the port by asking each Enaga port
  (debug-looking names first); `log` (with `--out`), `status`, `screen` (PNG, no other modules), `peek` (an address,
  or a symbol from the firmware's ELF). Its protocol code is separate from the transport, so the emulator tests run
  the same `Client`.
- **Tests** (`test_usb_debug.py`, emulator): two cables in the descriptor, HELLO, the log kept and live in order and
  stopped by LOG OFF, cable 0's note, 300-byte SysEx and clock intact while the log streams, a note waiting behind
  at most 48 packets of a screen (129 with the cap removed: the test fails), STATUS, the screen equal to the
  panel's frame, PEEK of `log_count` and a refused address, an unknown command, and a computer that stops reading
  (MIDI carries on, the log stops, the port answers again). Bugs found on the way: the tool's `answer` spun
  forever on a message it was not waiting for (it put it back and took it again without the clock moving); an
  answer cut short by a stall glued itself to the next (the unit now ends the message, and the tool restarts on
  F0).
- **On the unit (2026-11-25, Windows 11 25H2, build b9eb849a; `~/smpltrek-debug/usb-testing/FINDINGS-debug-port.md`
  on the user's machine).** The port works. Windows MIDI Services names the pair "MIDIIN2 / MIDIOUT2 (Enaga
  SmplTrek)", and the tool found it by itself every time. The log's backlog came at once, and live lines arrived
  within a few ms. STATUS, the screen (matching the unit) and PEEK (`log_count`, and the refused core address)
  worked. MIDI on cable 0 (notes, SysEx, clock) was unaffected with the log on, and after the tool was killed
  without stopping the log, the port still answered and MIDI still worked. USB DRIVE and USB audio streamed as
  before. The two gaps were the brief's: CHECK logs nothing for keys and pads, and its AUDIO page meters the input
  without passing it on (the meters read 99-100 on USB input; nothing was heard or recorded, as expected).
  - USB DRIVE baseline for step 2: a 20 MiB file written in 98.0 s (0.204 MiB/s) and read in 84.5 s
    (0.237 MiB/s), identical after the round trip. Reads are as slow as writes, though the card reads at about
    7,600 KiB/s, so the limit is on the USB side. `SD SLOW 320 MS` and `351 MS` were logged during the writes.
  - USB_AUDIO_OUT counted 1,729 overruns while Windows played a short sound to the unit just after USB DRIVE (no
    app was reading USB input then, so the ring stays full and every packet counts). The counter misleads, and
    stale frames wait in the ring for the next reader. Fix with the USB work: drain the ring while nobody reads.
  - Underruns rose by one now and then as Windows opened and closed short streams; none during the 30 s streams.
  - `peek` at a refused address printed a traceback; the tool now prints one line.
- **Remote input (protocol 2), added at the user's request** so that a unit can be driven by a script: the log,
  STATUS and SCREEN to see, cable 0 for MIDI, USB audio both ways, USB DRIVE for files, and now KEY, TURN, PAD,
  PRESSURE and RELEASE to act. What is left for a person: DIN MIDI, SYNC, the analog inputs and outputs, the
  battery, power-up and flashing.
  - **Where it enters** (`main.c` `remote_*`): keys are OR'd into the switch word, so their events, F1 + POWER and
    the menu's release of held keys are the unit's own code path; knobs add detents to the next pass; pads are
    delivered as press, pressure and release (raw readings are the MCU's, and a remote pad must not be released
    by the physical pad's idle readings).
  - **POWER** only while F1 is down: alone it would switch the unit off, which a computer must not do.
  - **Waiting for the effect:** each input's answer comes once a frame has been drawn in a later loop pass than
    the request (`kernel_drawn`), after the next poll_inputs, so a script's SCREEN shows the result without
    guessing delays.
  - **Who is in charge:** while remote input is in use a 3 x 3 square shows at the top right. It is drawn on the
    canvas just before the frame is converted and the pixels put back after, so apps that draw only what changed
    never keep it, and SCREEN shows the app's own frame. Any key, knob or pad on the unit releases everything the
    computer held, as do RELEASE, a computer silent for 2 s while the port has something to send, USB going, and
    5 s without any request (`REMOTE_HOLD_MS`, added after the unit session below).
  - **Cost:** nothing while unused beyond a few comparisons per pass; no change for apps.
  - **Tests** (`RemoteInput`, on `tests/apps/keys`, which now logs knobs too): keys with the mark on the display
    and not in SCREEN, a chord's order, knobs either way, pads with pressure and RELEASE, POWER refused alone and
    opening and closing the menu with F1 (held 1.5 s: no switch-off), the unit taking over, a computer gone quiet,
    a hold kept by `Client.wait` for 7 s and let go 5 s after the last request; and STEP 1 from the computer
    sending the MIDI app's note.
  - **On the unit (2026-11-25, Windows 11 26200, build 169b7c1c; `~/smpltrek-debug/remote-input/
    FINDINGS-remote-input.md` on the user's machine): all twelve checks passed.**
    - CHECK's pages changed by holding F4 from the computer. Keys counted once a press, chords came in order, a held
      key lit its LED, knobs moved the VOL and VALUE LEDs, pads gave velocity and pressure. POWER alone was refused
      and the unit stayed on; F1 + POWER opened the menu, DOWN and UP moved in it, and F1 + POWER closed it.
    - Taking over by hand worked for a key, a knob and a pad, and unplugging USB let go within a second or two.
      MIDI notes and CC from remote presses reached a monitor on the MIDI port.
    - A press (two inputs, each answered after a frame) took 100 ms, a screen 50 ms, and a whole command line,
      Python start included, about 250 ms.
    - With nobody at the unit, a script went MIDI → CARD, ran the card test and read its result from the log:
      `CARD W 1676 R 7501`, `CARD S 2068 517/S`, in 9.4 s.
    - **The gap:** a program killed while holding STEP 1 left it held. After 36 s it was still held, through another
      program opening and closing the port, and it ended only when a key was pressed on the unit. Windows keeps
      reading the endpoint after the program is gone, so the 2 s stall never comes. Fixed with `REMOTE_HOLD_MS`:
      5 s without a request lets go, and `Client.wait` (used by `press --hold`, `pad --hold` and the helper)
      asks HELLO each second.
    - The tool's rough edges, also fixed: an unplugged port raised rtmidi's own error as a traceback (now a
      ConnectionError, one line), and an unknown key's message was printed in a KeyError's quotes.
    - Seen in passing, not remote input: `USB_AUDIO_OUT` counted an overrun for nearly every packet while no app
      read USB input (the ring-drain fix planned with the USB work). The count stopped after a replug, since
      Windows no longer streamed to the unit; `USB_AUDIO_IN UNDERRUNS` went 0 → 357 across the unplug. CHECK's
      PAD MSG/S read 82 just after the menu closed (its one-second window spans the pause).

### USB DRIVE's time (2026-11-25)

Step 2 of the USB work, measuring first. Counters (usb.c, dcd_musb.c; STATUS `USB_DRIVE_TIME`, `USB_DRIVE_PACKETS`,
from the page's opening): per direction, the 8 KiB callbacks, the time in the SD driver and between callbacks;
per bulk endpoint, each packet's time from load to its TX interrupt, and the time between OUT packets.
- **On the unit** (Windows 11 26200, build b8cbeb29, a 20 MiB random file, four rounds; `~/smpltrek-debug/
  drive-timing/FINDINGS-drive-timing.md` on the user's machine). Writing took 118-124 s (0.16-0.17 MiB/s), reading
  141-142 s (0.14 MiB/s), buffered or not; both read-backs matched. With the counts before each copy taken away:

  | Round | Callbacks | SD driver | Between callbacks | Packets | Their time |
  |---|---|---|---|---|---|
  | read | 2,560 R | 2.5 s (0.96 ms each) | 138.8 s | 328,001 IN | 138.1 s, 0.42 ms each |
  | write | 2,714 W | 6.3 s (2.3 ms each) | 117.8 s | 347,916 OUT | 120.5 s apart, 0.35 ms each |

  The SD card is 2-5 % of the time. Nearly all of it is the packets: the computer took one 64-byte packet every
  0.42 ms reading and sent one every 0.35 ms writing, 2-3 a millisecond where full speed carries up to 19.
  Single-buffered, the FIFO is empty from a packet's leaving until the interrupt loads the next (or, writing,
  full until it is emptied); the host's token meanwhile is NAKed, and Windows (an xHCI controller, full speed
  through its transaction translator) tries again only some 0.3-0.4 ms later. The emulator's host retries within
  microseconds, so it never showed this.
  - Mounting read about 15,200 sectors (7.4 MiB, FAT32's tables) before D: answered: 53 s each time.
  - The counters were not zero before the page opened: the host's commands at enumeration (TEST UNIT READY and
    the like) use the drive's endpoints too.
- **The fix: double-buffered bulk FIFOs** (dcd_musb.c dcd_edpt_open), so the next packet is waiting when the host
  asks (IN) and a packet can arrive while the last is emptied (OUT). This is what went wrong in unit session 6:
  the C6748's core interrupts when TXPKTRDY clears, which double-buffered means a half is free, not that the
  last packet has gone, and TinyUSB waited for the FIFO to empty before completing a transfer, an interrupt that
  never comes. Now a transfer completes once its last packet is loaded and a half is free (TXPKTRDY clear): the
  next transfer's first packet goes into that half and follows in order. MIDI's bulk endpoints are double-buffered
  too, so a MIDI note can wait behind four packets of debug data instead of three (test bound 64 event packets).
  The emulator models the core's double-buffered behaviour (its `test_double_buffered_bulk_in_interrupts_only_
  when_txpktrdy_clears`); the drive, MIDI and debug tests pass on it.
  - With 0.96 ms of SD time per 8 KiB, about 1 MiB/s is the ceiling reading if the packets now go at full speed;
    overlapping the card with the USB transfer is the next step if that falls short of 700 KiB/s.
- **On the unit with double buffering** (build 8898abb9; `~/smpltrek-debug/drive-speed/FINDINGS-drive-speed.md`):
  writing 95.6-96.0 s (0.21 MiB/s), reading 84.5 s (0.24 MiB/s), the mount 31.9 s (from 53), hashes matching. One
  packet every 0.25 ms in both directions, for the mount and the copies, buffered or not: 1.3-1.7 times faster,
  not the several times hoped for. USB audio nobody reads: `OVERRUNS 0` after a 10 s tone. MIDI and the debug port
  as before. 0.25 ms is two 125 us microframes, which fits two explanations: the host schedules one full-speed
  transaction per two microframes (the NAKs added retries on top before), or the unit's USB interrupt answers that
  late. Counted next (STATUS `USB_DRIVE_FIFO`, `USB_ISR`): at each TX interrupt, whether the other FIFO half still
  held a packet (the host is the slower side) or the FIFO was empty (the host waited for the interrupt), and the
  same for OUT; and the interrupt handler's time. On the emulator the handler takes 1 us and every interrupt finds
  a packet still queued. If the host is the limit, 64-byte full-speed packets cannot go much faster, and high speed
  (step 3) is the way.
- **Which side waits, on the unit** (2026-11-26, build b9811df8, the same PC, the unit straight into a front port
  of an AMD USB 3.20 xHCI; `~/smpltrek-debug/drive-waits/FINDINGS-drive-waits.md`): writing 99.5 s (0.20 MiB/s),
  reading 83.3 s (0.24 MiB/s), mounts 31.6-32.4 s, the read-back matching. **The computer is the slower side, both
  ways:**

  | Copy | Packets | Unit ready first | Unit late | Per packet | USB interrupt | SD driver |
  |---|---|---|---|---|---|---|
  | read | 328,002 IN | 325,120 queued (99.1 %) | 0 empty | 0.244 ms | 412,434, avg 3.3 us, max 10 us | 2.5 s of 83 |
  | write | 380,904 OUT | 375,721 alone (98.6 %) | 2,586 backlog | 0.249 ms | 479,064, avg 5.1 us, max 12 us | 7.6 s of 100 |

  Reading, every TX interrupt found the other FIFO half still holding a packet: the host never asked for one the
  unit didn't have. Writing, after nearly every packet the next had not yet come; the 2,586 backlogs are about one
  per 8 KiB write callback (2,970), the packets that arrived while the SD card was being written. The interrupt
  takes 3-5 us of each 250 us. So the unit is not late packet by packet: the host polls the drive's endpoints
  only every 0.25 ms, about 256 KB/s. That is a quarter of what full speed carries in practice (about 1 MB/s), so
  why the host schedules this device so sparsely is still open. Candidates: this controller (the front port is on
  the chipset's xHCI, AMD 43FC; the PC has a second, the CPU's 15B8), or the unit's isochronous audio streams
  (Windows streamed USB_AUDIO_IN throughout; 392 of each frame's bytes reserved). The PC's other drives are no
  comparison: they run at high speed or faster. To try: a port on the other controller, the unit's audio devices
  disabled in Windows, and a USB 2.0 hub. Double buffering stays: it removed the NAKs and is the 1.3-1.7 times
  already measured.
  - After the last eject (a file deleted, then Eject), `USB_DRIVE ERRORS` went to 1 with `DRV R RANGE`: Windows
    read once after its STOP UNIT, which `drive_range` refuses (the drive is no longer ready). The writes before
    the STOP had all landed; nothing was lost. Only once in three ejects.
- **By port and with audio off** (2026-11-26, same build and PC; `~/smpltrek-debug/drive-waits/
  FINDINGS-drive-ports.md`). Mostly the controller, partly the audio streams:

  | Port, controller | Audio | Write | Read | Read, per IN packet | Mount |
  |---|---|---|---|---|---|
  | rear, CPU's xHCI (AMD 15B7) | off | 29.7 s, 0.67 MiB/s | 21.7 s, 0.92 MiB/s | 0.057 ms | 8.2-8.7 s |
  | rear, CPU's xHCI (AMD 15B7) | on | 33.0 s, 0.61 MiB/s | 25.7 s, 0.78 MiB/s | 0.069 ms | 10.1-10.3 s |
  | front, chipset's xHCI (AMD 43FC) | off | 64.9 s, 0.31 MiB/s | 57.8 s, 0.35 MiB/s | 0.166 ms | 22.0 s |
  | front, chipset's xHCI (AMD 43FC) | on | 99.5 s, 0.20 MiB/s | 83.3 s, 0.24 MiB/s | 0.244 ms | 31.6 s |

  On the CPU's controller with audio off, reading takes 17.6 packets a millisecond, near full speed's 19 for
  64-byte bulk (1.16 MiB/s), and every TX interrupt still found a packet queued: the unit keeps up at full speed.
  The audio streams (392 bytes of each frame reserved) cost 15 % there and 30 % on the chipset's controller,
  which schedules full-speed bulk three to four times more sparsely. All read-backs matched.
  - Against the 700 KiB/s target, on a good port: reading 943 KiB/s with audio off, 796 on; writing 689 and 621.
    What is left is the unit's own: the SD card's time is in series with the USB transfer, 25 % of a write
    (7.4 s of 29.7) and 11 % of a read. Overlapping them (the next 8 KiB from USB while the card writes the last)
    would bring writing to about 0.9 MiB/s; not done.
  - What a user can do: use a port on the CPU's controller (on this PC the rear ones), and disable the unit's
    audio in Windows while copying if it is not wanted.
  - `DRV R RANGE` after the last eject came again on the front port (twice in two sessions there, never on the
    rear): one read after STOP UNIT, refused. Harmless. Once in set-up B, Explorer's first Eject did nothing (D:
    stayed ready, a few sectors read and written meanwhile); the second, 17 s later, worked: Windows still using
    the volume, most likely, since the unit saw no STOP.
- **The card beside the packets** (2026-11-26, usb.c): a second 8 KiB buffer. Writing, each chunk of a command
  but the last is copied aside and acknowledged, and written to the card in usb_poll while the USB interrupt takes
  the next chunk's packets; the last is written before its callback returns, so a command's status still comes only
  once all of it is on the card, and a SYNCHRONIZE CACHE or STOP after it finds nothing pending. A chunk written
  behind that fails fails its command at the next chunk (`side_failed_next`). Reading, the next chunk of the command
  is read into the buffer while this one goes out, and copied in when asked for; any write, and sharing or taking
  back the card, drops it. TinyUSB's MSC driver gained `tud_msc_data_left` (Enaga's patch) to say whether a chunk
  is its command's last. STATUS `USB_DRIVE_TIME` ends `AHEAD` (chunks read ahead) and `BEHIND` (written behind).
  The emulator
  test checks a 64 KiB write is on the card at its status, seven of its eight chunks written behind, the read-back
  seven chunks ahead, and a write dropping what was read ahead. The write-behind failure path is untested (the
  emulator cannot fail the card).
- **Reads and writes after the eject** are NOT READY, MEDIUM NOT PRESENT, as TEST UNIT READY already said, and no
  longer counted or logged as card errors (`DRV R RANGE` was Windows' read after STOP UNIT).
- **On the unit with the overlap** (2026-11-26, build 9cc86011, the rear port on the CPU's xHCI;
  `~/smpltrek-debug/drive-overlap/FINDINGS-drive-overlap.md`), the 20 MiB file as before, both read-backs matching:

  | Audio | Write | Read | Mount | Before (b9811df8): write, read |
  |---|---|---|---|---|
  | off | 21.7 s, 0.92 MiB/s | 19.7 s, 1.02 MiB/s | 8.1 s | 0.67, 0.92 MiB/s |
  | on | 25.1 s, 0.80 MiB/s | 23.8 s, 0.84 MiB/s | 9.5 s | 0.61, 0.78 MiB/s |

  Writing gained 31-37 %, reading 8-10 %. `BEHIND` 2,240 of 2,586 write chunks (seven of each 64 KiB command's
  eight), `AHEAD` 2,240 of 2,560 read chunks. `OUT_BACKLOG` fell from 2,550 to 234 (170 with audio): packets no
  longer pile up while the card writes. Reading kept its 0.057 ms a packet, so the gain there is the card's 2.4 s
  hidden; writing's packets came every 0.062 ms. Both directions are now near full speed's 1.16 MiB/s, and past the
  700 KiB/s target with the audio on too. `ERRORS 0` after all four ejects (the rear port never showed the read
  after STOP; the emulator test covers it). `SD SLOW 60 MS` and `373 MS` in the log, as in earlier sessions: the
  card's own pauses. `USB_AUDIO_OUT` counted 1,750 packets at each eject with audio on: Windows' removal sound,
  played on the unit as its default output, most likely.
- **USB audio nobody reads** (the first debug-port session): with no app on USB input, the computer's packets
  filled the ring and each one counted an overrun. The audio interrupt now trims the ring to its 3 ms target each
  block while USB input is unused (`usb_audio_unread`), so the counter means what it says and an app switching to
  USB input starts on recent audio (`test_audio_nobody_reads_does_not_pile_up`).

### The debug port's guide (2026-11-25)

`docs/usb-debug.md`, for app developers: setting up python-rtmidi, the commands, logging from an app, how input from
the computer behaves (waiting for a frame, pads without raw readings, POWER with F1, the mark, taking over, the 5 s
hold), scripting with `Client` (an example checked on the emulator), the status lines, peek, and the protocol for
other languages. The SDK now ships it with `tools/usb_debug.py`, which needs nothing from the repository. Linked
from getting-started's "Where next", `enaga::log` in api.md, the README and hardware.md.

### The test suite side by side (2026-11-25)

The serial suite had grown to about 16 minutes (162 tests on the drive branch). Two changes:
- **Builds once per process.** Every emulator test started an emulation, and each one compiled the whole firmware
  (3.4 s) and its app again: about half the suite's time. `firmware/build.py` now builds once per process for each
  output folder, and `tools/emulate.py` keeps each app's package, rebuilding only when the DSP library's compiler
  changes or another build has since gone into the same folder (the synth tests read symbols from the app's ELF
  there, and its cl6x/GCC comparison builds the same app both ways).
- **`tests/run.py`** runs each test file as its own process, as many at once as there are cores, with its own
  `ENAGA_BUILD` under build/test-runs/ so that no two write the same firmware, app or card files (the approach of
  the emulator's own verify.py). Logs go beside them; files start longest first from the last run's times. On the
  16-core host: 83 s for all 27 files, against about 950 s, the longest file (test_sdk) setting the time.
  `discover` still runs everything in one process.

### FAT32's FSInfo signature (2026-11-25)

A reviewer found FatFs's `FSI_TrailSig` at 498; Microsoft's FAT specification puts the FSInfo sector's trailing
signature (0xAA550000) at 508. The vendored R0.15a has it so (and so does the emulator's copy). The effects:
- **Reading:** a correct FSInfo sector never validated, so its free cluster count and next free cluster were
  ignored and the first free-space query scanned the whole FAT.
- **Writing:** FatFs rewrites the sector only while it knows the free count, which it learns from a valid sector
  or a free-space query (`f_getfree`). The firmware never asks, so on a unit the sector was never rewritten: it
  kept its signature and a free count that went stale whenever Enaga wrote files (on a card from mkfs.fat, 129,021
  free still recorded after three clusters were taken), which other systems then trusted. After a query (the card
  tool's `free`), the rewrite put the signature at 498 (bytes 500-501 = 55 AA, in the reserved area) and zeros at
  508. With the fix the count is known from mount, so each sync after an allocation writes a correct sector: one
  more sector written per sync.
- **Fix:** 508 (ff.c, marked "Enaga:"). `tests/test_fsinfo.py` formats a FAT32 image with mkfs.fat, so FatFs is
  not graded against itself: a free count only FSInfo knows is trusted, and after a write the sector has the
  signature at 508, nothing in the reserved bytes, the count three clusters lower, and fsck.fat finds no fault. Both
  tests failed before the change. The card tool rebuilds by itself (its folder is keyed on the sources' hash).
- **Windows' mount:** it read 15,412 sectors (7.9 MB) each time on the 3.6 GiB card, about both FATs, which fits a
  driver scanning for free space past an FSInfo it does not trust. Not established: Windows may scan anyway, and
  the copies were made by Windows itself, which writes a correct sector. To check on the unit after Enaga has
  written to the card with this build.

### The code review's fixes (2026-11-25)

Two reviews of the code at db18911 (`build/review/findings.md`, 14 findings with probes on the emulator, and
`analysis.md`, a second pass over the whole tree: 33 more, suspicions, drift) were fixed on `review-fixes`, the
firmware here and the SDK, DSP library and tools on `review-sdk`, merged into it. What changed for apps and users:
- **The data folder is the package's folder** (`/ENAGA/DATA/<folder under /ENAGA/APPS>`), as api.md and
  getting-started always said; the code used the display name. An app whose title differs from its folder finds
  its old data under the title's name and must move it once.
- **Starting:** set_busy and open_menu from init() stand; an init() that fails, or a constructor or init() that
  faults, gives back what it took (files, input, clock, LEDs) and drops the app rather than the kernel; a large
  package no longer trips the watchdog (the loader calls `enaga_loader_progress` every 64 KiB); the boot record
  stays STARTING for 2 s after a start from the menu (the load ran inside the pass, and an unsigned difference
  with the pass's earlier ms made it RUNNING at once; AUTO OFF had the same underflow with pad events, which could
  switch the unit off at a pad press).
- **Crashes** reset the input route and the clock in the next pass; transport events queued for a stopped app are
  dropped; the exception record is per app; `fatal("")` still shows the crash page.
- **Settings** are saved however their page is left (F1+POWER, power-off) and read again after USB DRIVE.
- **Files:** paths of 256 bytes are refused (one byte too many reached the request); a save renames a NAME.TMP left
  as the only copy before reusing the name; 8 files and 8 streams fit together (`FF_FS_LOCK` 24); unaligned
  transfers bounce 16 sectors a command (a 46-byte WAV header made a stereo recording go one sector a command,
  below its rate); removing the card unmounts before the callbacks; a card changed while USB DRIVE is open is
  initialised for the computer and reported changed, never mounted by FatFs under it.
- **MIDI clock:** DIN follows MIDI IN like USB; Song Position is parsed per port and only one port's clock is
  followed at a time; a pause clears the last clock time (the 11.5 s counter wrapped into one bogus interval);
  more than 32 ticks to catch up are given over the next blocks instead of lost to the app; after CONTINUE the
  internal clock waits for FB to leave the DIN queue, since F8 jumps it. A SysEx whose F7 fills a chunk ends there.
- **USB:** the OUT ring's level added where it subtracted (its saw-tooth doubled); the target went 144 -> 176 frames
  to keep the old margin at 1000 ppm, which the test showed. The debug port answers a 32-word PEEK whole and keeps
  four waiting requests. `timer_ms` masks interrupts itself.
- **SDK, DSP and tools** (review-sdk's six commits): sample loops at any rate (ping-pong by modulo, forward loops'
  cubic taps wrap), `Smoothed` settles, Inf/NaN in float WAVs read as 0 and NaN out of an app is silence, `wav`
  parse bounds and an 8-192 kHz Loader, Settings out-of-range numbers and no save after a failed load, ui cursor
  and INT_MIN edges, FileBrowser roots with a slash, the stand-in host's midi_send and clock, `usb_debug.py`'s
  log reading and argument checks, the DSP library rebuilt on a new compiler, objects named by their whole file name.
- **Tests:** `test_lifecycle.py` (11 cases, each failing on main and passing here), plus cases in test_midi,
  test_usb_debug, test_dsp, test_ui, test_host_test, test_sampler and test_sdk.
Left open, in Open items: the SCSI stall question (on usb-drive-speed), the SPLOOP flag, and the smaller items
listed there. Not taken up: the reviews' suspicions without a trigger (C2-C14), and the release-process notes
beyond what Open items records.

### The DSP library's speed (2026-11-26)

The owner asked for the libraries to be as fast as we can make them.
- **`tools/bench.py`** and `tests/apps/bench`: every block function on 64-frame blocks, and the inline functions in
  an app's own loop, timed with TSCL on the emulator. The library is built once by cl6x and once by GCC, and the
  two columns are printed side by side. The emulator models no caches, so the figures compare with each other only.
- **The sample player** (`runtime/dsp/sample.c`): it worked out every frame's loop wrap, tap clamping and end
  check, which kept both compilers from pipelining it. That cost about 10,000 cycles a 64-frame block under either.
  `player_run` now finds how many frames from the position need none of that and plays them in a loop that only
  interpolates and steps; the frame at a boundary takes the old path. The output is the same bit for bit. A host test plays
  3,000 random samples against the old code kept as a reference: loops of both kinds and empty ones, both
  directions, rates from 0 to 10^6, uneven blocks, the loop switched off mid-way. Five of `player_run`'s bounds,
  each loosened in turn, failed that test. `render_add` mixes each channel in a loop of its own.
- **The hard-synced sine:** cl6x could not pipeline it (two sines a sample in the loop that follows the restarts).
  Under cl6x it now runs in three passes: phases, both sines, then the corrections. GCC is faster with the one
  loop and keeps it. `ENAGA_DSP_SELECTS` selects cl6x's branch-free forms under any compiler, and
  `test_dsp.py` now runs the host checks in both forms, which until now GCC never compiled.
- **A held envelope and a smoother at rest** fill the block. The envelope check sits outside the stepping loop's
  function, because inside it GCC's code for the moving envelope lost 18 %.
- **test_synth's cl6x / GCC comparison** now runs the chorus at depth 0. The chorus sweep runs from the app's
  start, and the test lines the two captures up at their first sound. With the new code the cl6x build's first
  sound came two blocks later, so its chorus was out of step and the samples differed in the last bits, though
  neither changed path ran in that test. The two builds had been starting in the same block by luck.
- **Tried and dropped:** GCC flags (the best set, `-fsched-pressure`, gains 2 %; dropping `-funroll-loops` loses
  19 %). `-fmodulo-sched` gives no SPLOOP on float loops (see Open items), and the selective scheduler crashes
  GCC. cl6x's `--opt_for_speed=5` changes nothing over `-O3`. Writing clamp and floor_int branch-free for GCC
  leaves the iterations serial.

Cycles for 64 frames, cl6x / GCC, before and after:

| Item | Before | After |
|---|---|---|
| Sample player, mono, any rate | 9,896 / 10,767 | 950 / 3,397 |
| Sample player, stereo | 13,608 / 13,967 | 1,212 / 6,075 |
| `render_add`, stereo | 15,664 / 17,527 | 1,860 / 6,955 |
| Synced sine | 7,220 / 7,179 | 2,203 / 7,179 |
| Envelope, held | 1,134 / 1,874 | 112 / 133 |
| Smoother, at rest | 917 / 930 | 96 / 111 |

### Enaga's own share of the audio block (2026-11-26)

On the unit, Enaga's share of every block was about 13,000 cycles, 3 % of the budget (first unit session); on the
emulator, with an app that does nothing, it was 7,027. Timing the interrupt in parts showed that most of it was
two loops: converting the received words to float (about 1,800 cycles) and converting the output back to words
with clipping and the NaN check (about 4,800); the clock, the call into the app, USB audio, the level and the cache
operations together took about 400.
- **The output conversion** (`to_word` in `kernel/audio.c`) now works on the float's bits with shifts and masks:
  no float instruction and no branch. It gives the same words as the float form for all 2^32 bit patterns (checked
  on the host against the old expression), and `test_output_words_are_the_samples_clipped` checks the build on
  the emulator with edge cases and random patterns (with the NaN mask removed, it fails).
- **`audio_isr` is unrolled** (`optimize("unroll-loops")`). The firmware is built without `-funroll-loops`, unlike
  apps, and GCC overlaps nothing between passes of a loop with float in it, so the input conversion took about
  14 cycles a sample. Unrolled, it takes 3.
- Result on the emulator: 7,027 to 2,644 cycles a block. Not yet measured on the unit.
- **Also found, not changed:** the firmware's and the app runtime's `memcpy` copy a byte at a time (6 cycles a
  byte). A word-wise version copies 512 aligned bytes in 451 cycles instead of 3,162. GCC turns some loops in app
  code into `memcpy` and `memset` calls, including in the synth's audio path, but the synth's worst case stayed
  at 29 % with the fast version, so its copies are small. The runtime's `memset` is already pipelined (about 1
  cycle a byte).
- **On the unit** (2026-11-26, build 9cc86011, `~/smpltrek-debug/drive-overlap`): `audio_cycles_last` read ten times
  with USB DRIVE open, so no app: 5,774-5,905 cycles (most 5,780) with the unit's audio disabled in Windows, and
  9,620-9,773 with Windows streaming to and from it (USB audio's share, about 3,850). The first unit session's
  13,000 had no USB audio and was worked out from the CHECK load page, so the comparison is rough: 2.2 times less,
  against the emulator's 2.7. `audio_cycles_peak` read 16,501 and 23,019 (since start-up, transients included).

### The DSP library prebuilt by cl6x (2026-11-26)

The owner asked whether the SDK could ship the DSP library compiled by cl6x, then to set it up. GCC's build of the
block functions is 2-12 times slower than cl6x's (tools/bench.py), and most developers have only GCC.
- **Linking:** the cl6x archive needs only `__c6xabi_fixfu` and `__c6xabi_llshl` from outside itself, and GCC's
  libgcc defines both, so nothing of TI's run-time library is linked. Its relocations are absolute and
  PC-relative only (no data page pointer, which apps do not set up); it has only code, constants and jump tables
  (no writable data); every function of `dsp.h` takes pointers and scalars and returns `float`, `int`,
  `uint32_t` or nothing. All 21 structs of `dsp.h` have the same size, alignment and field offsets under both
  compilers: `test_dsp.Layout` asserts GCC's 158 numbers under cl6x (a wrong one fails).
- **Licence:** the only TI headers the library includes are the stdint typedefs, so it holds no TI code. CGT
  8.5.0's licence ("TI Text File" for the compiler, BSD-3-Clause for the RTS) grants rights over TI's software and
  claims nothing over what it compiles; its narrowest condition, use only with TI devices, holds anyway (C6748).
  The 8.3.x releases were under TI's TSPA instead, so the release pins 8.5.0.
- **TI's download:** https://dr-download.ti.com/software-development/ide-configuration-compiler-or-debugger/
  MD-vqU2jj6ibH/8.5.0.LTS/ti_cgt_c6000_8.5.0.LTS_linux-x64_installer.bin needs no login (43,933,713 bytes, SHA-256
  772511aa92dc36bd32622aad754c08797cefd8973bfd6c7bc1ceeb784955b37c from TI's page) and installs with
  `--mode unattended --prefix DIR` in 2 s. On GitHub's runners: branch `ci-cl6x` (from origin/main, pushed with the
  owner's permission) ran `.github/workflows/dsp-cl6x.yml`, run 45879715154, which passed in under a minute. Its
  objects had the same machine code as a local build and differed only in a tag cl6x makes up per compilation
  (8-9 bytes of the symbol table).
- **No debug information:** with it, the objects carry the build machine's paths (the owner's user name among
  them). `--symdebug:none` drops it with the same code (TI's strip6x would drop the symbol table too).
- **How it ships:** `build_app.prebuilt_dsp_library` compiles the library with `--symdebug:none` and archives it
  with GNU ar (`D`, deterministic), refusing an archive that needs more than `__c6xabi_*` helpers or holds a path
  of the machine; it writes `sources.txt`, the SHA-256 of each library source and header. `make_sdk.py` puts both
  in `runtime/prebuilt/` when cl6x is installed, and `--prebuilt` (the release workflow) makes that required. The
  release workflow installs CGT 8.5.0 from TI's download, pinned by its SHA-256 and cached.
- **Which library an app links** (`build_app.dsp_choice`, said on the tool's last line): built by cl6x when cl6x
  is installed; else the prebuilt archive, while the sources match `sources.txt`; else built by GCC (an edited
  library). `ENAGA_TI_CGT=none` takes GCC, never the prebuilt archive (`paths.TI_DISABLED`).
- **Tests:** `test_sdk_prebuilt.py`: the SDK's build tool without cl6x links the prebuilt
  archive, and the synth and sampler packages are byte-identical to the repository's cl6x builds; with a library
  source edited, the synth's is byte-identical to the GCC build. Both need cl6x on the machine running the tests;
  CI runs no tests.

### The build in the firmware (2026-11-26)

Which build is on a unit was the person's word: the version string is the same for every build, and the image's
hash is known only on the computer. `firmware/build.py` now compiles in `ENAGA_BUILD`, the commit's short hash with
`+` when anything compiled into the firmware (`firmware/`, `loader/`, `include/`) differs from the commit, tracked
or untracked, or `unknown` outside a git checkout. It shows as the debug port's `BUILD` status line (after
`VERSION`), the boot log's first line (`ENAGA 0.3.0 d0eb6c1`) and the STATUS page's header (`0.3.0 d0eb6c1`, in
place of `ENAGA 0.3.0`). A `+` build says only "this commit and changes", so unit builds still note the image's
hash. A release is built from its tag's clean checkout and carries that commit; a local build of the same commit
gives the same bytes, so the check of a release against a local build still holds. HELLO's answer is unchanged.
Tests: test_usb_debug's status (`BUILD` equals build.py's `build_id`), test_e1's boot logs.

### Recording to WAV files (2026-11-26)

Apps could already record through a stream (`Stream::create`, `write` in `audio`, `wav::header`, `close`), but
nothing showed it and each app had to convert, size and finish the file itself. Three additions:
- `enaga_float_to_pcm` (DSP library): floats to any WAV format `parse` reads, x 2^(bits-1), rounded and saturated,
  8-bit unsigned, infinity and NaN as silence: the exact reverse of `enaga_pcm_to_float`, so a sample read and
  written back is unchanged (host test: every format, at an odd address, the extremes, saturation, NaN).
- `wav::Writer` (`wav.hpp`): `create(path, format, ring, ring_bytes)`, `write(in, frames)` from `audio` (or the main
  context, faster than real time), `write_bytes`, `close()` with the header's final size; `frames()` and
  `frames_lost()`. A full ring takes as much of a write as fits, which can cut a frame (24-bit stereo is 6 bytes,
  the ring a power of two): the Writer keeps the frame's other bytes and writes them first next time, and drops
  whole frames otherwise, so the file is whole frames in order. `tests/apps/writer` keeps a 4 KiB ring full
  through both write paths (test_streams): every frame whole and in order, as many as `frames()`; with the tail
  logic removed the test fails.
- `examples/recorder`: OK records the input to `/RECORD/TAKEnnn.WAV` (the first free name), F1 the format between
  takes (16-bit, 24-bit, float), VALUE the monitor (off at first: the built-in mic and the speaker would feed
  back), meters, the take's length, frames lost; `stop()` closes a take still running. In the SDK.
  test_recorder_example: a known pattern on the emulator's input, recorded in each format, every sample checked;
  a take cut by switching off is a whole WAV file.
- CHECK's REC page (sixth): STEP 1 records 5 s of a 24-bit test signal (triangles, heard) through `wav::Writer`,
  reporting frames written, lost and the ring's peak; STEP 2 plays it back through a stream and checks every sample;
  STEP 3 records the input and estimates the delay between its channels by correlation at -2..2 samples. On the
  emulator: 240,000 frames, none lost, ring at most 3 %, 0 bad, and `IN LAG -1`, which is how the channel timing
  question above turned up (the recorder's test found the right channel a frame ahead). Checklist step 23.

### Version 0.4.0

`VERSION`, `ENAGA_VERSION`, `bcdDevice` (0x0040) and the getting-started version go to 0.4.0; ABI_VERSION stays 0,
so apps are rebuilt. Tagged v0.4.0 at 7487bbf and released by the workflow (run 45914932068), its first run with
TI's compiler installed: the SDK carries `runtime/prebuilt` (cl6x 8.5.0.LTS). Checked from the downloads: every
checksum; the SmplTrek image byte for byte the local build of 7487bbf; the sampler and recorder built from the
SDK and toolchain alone, with no cl6x, identical (bar the name field) to the repository's cl6x builds, the build
tool saying it linked the prebuilt library. The release page has a written description.

### High speed: the desk study (2026-11-26)

USB work step 3, before any code. What is known, what it takes, and in what order.

**What is known.**
- The unit does high speed: in session 6 the core chirped and Windows ran it at high speed (POWER.HSENAB is on
  after reset), and the original firmware's card-reader mode runs at high speed, as a drive alone with CPPI DMA.
- TinyUSB's MUSB driver handles it: it sets HSENAB when built for high speed (`TUD_OPT_HIGH_SPEED`) and reports the
  speed at each bus reset; the device stack answers GET_DESCRIPTOR for the device qualifier and the other-speed
  configuration through `tud_descriptor_device_qualifier_cb` and `tud_descriptor_other_speed_configuration_cb`.
  Enaga forces full speed in three places: `tusb_config.h` (`OPT_MODE_FULL_SPEED`), `usb_init`'s
  `TUSB_SPEED_FULL`, and `enaga_usb_phy_start` writing POWER = 0 (HSENAB off). `bcdUSB` is already 0x0200.
- The emulator settles high speed at bus reset (HSMODE reads 1, `usb_state()["speed"]`) but runs all traffic under
  full-speed rules: no 125 us microframes, no 512-byte bulk packets, no microframe intervals.
- Windows' UAC1 driver (`usbaudio.sys`) documents nothing about high speed; one report (OSR community) says it
  needs isochronous bInterval 4 (1 ms) there. Its UAC2 driver (`usbaudio2.sys`, Windows 10 1703 and later)
  supports high speed; macOS and Linux have both classes.

**What high speed needs.**
- Descriptors for both speeds, chosen by `tud_speed_get()`: bulk endpoints 512 bytes at high speed (64 at full
  speed), isochronous bInterval in microframes (2^(bInterval-1) of 125 us), a device qualifier, and the other
  speed's configuration. A high-speed device must still work at full speed (USB 1.1 hubs and hosts).
- The FIFO budget (4 KiB, dynamic; EP0 64 bytes):

  | Endpoint | High speed packet | FIFO |
  |---|---|---|
  | EP0 | 64 | 64 |
  | MIDI in, out (single-buffered) | 512 | 1,024 |
  | Drive in, out (double-buffered) | 512 | 2,048 |
  | Audio to the computer, 8 ch 24-bit, every microframe (7 frames, 168 B), double | 256 | 512 |
  | Audio from it, 2 ch 24-bit, every microframe (42 B), double | 64 | 128 |
  | Total | | 3,776 |

  It fits, so the drive need not re-enumerate as a device alone (the earlier guess), provided audio goes every
  microframe (bInterval 1). Every 1 ms (bInterval 4) eight 24-bit channels are 49 x 24 = 1,176 bytes, over the
  1,024 a high-speed isochronous packet may carry: high-bandwidth endpoints (two transactions a microframe),
  2 KiB FIFOs doubled, no room.
- Audio packets per microframe: `usb_audio.c` moves packets on each SOF in the USB interrupt (1 ms); at high speed
  the SOF interrupt comes every microframe (8,000 a second). At 3-5 us an interrupt (`USB_ISR`'s figures) that is
  2.5-4 % of the CPU while a stream runs. The rate matching (OUT resampled to its ring, IN 47/48/49 frames) carries
  over with 6 frames a microframe, 5 or 7 when the ring drifts.
- The audio class: UAC1 at high speed with bInterval 1 is untested on Windows and reported to need 4, which rules
  out eight 24-bit channels. UAC2 is the standard route: a clock source entity, sampling frequency by CUR / RANGE
  requests on it, an interface association descriptor. TinyUSB's UAC2 class moves packets through transfers
  finished in the main loop (about 850 passes a second), too slow for 8,000 packets a second, so Enaga's own
  driver would speak UAC2 (descriptors and requests), keeping its packet moving in the interrupt. UAC2 also works
  at full speed, so one class for both speeds. Windows before 10 1703 has no UAC2 driver.
- USB DRIVE at high speed: bulk at 512 bytes is no longer the limit; the SD card is (about 7,600 KiB/s reading and
  2,000 writing on the unit) and the CPU's FIFO copies (PIO). Expected roughly 2 MiB/s writing and 4-7 reading,
  against 0.9 / 1.0 now; CPPI DMA later if the copies show.

**Order proposed.**
1. High speed with MIDI and the drive only (the audio interfaces left out of a spike build, or kept at full
   speed): descriptors for both speeds, 512-byte bulk, HSENAB. Measure USB DRIVE at high speed on the unit.
   Needs the emulator's high-speed traffic first, or goes straight to the unit with the debug port.
2. UAC2 in `usb_audio.c`, stereo each way, at both speeds; packets every microframe at high speed.
3. Eight channels to the computer, two from it (USB work step 4).

**For the emulator agent:** high-speed traffic once HSMODE is set: SOF every 125 us (the SOF interrupt each
microframe, FRAME counting 1 ms frames), 512-byte bulk packets, isochronous endpoints serviced every
2^(bInterval-1) microframes with up to 1,024 bytes, and the host enumerating as a USB 2.0 host does at high speed
(GET_DESCRIPTOR device qualifier, other-speed configuration). PING / NYET for bulk OUT is optional.

### High speed: the spike (2026-11-26)

Branch `high-speed-spike`. Step 1 of the order above, with the plan decided after the desk study: UAC1 at full
speed, UAC2 at high speed (later), and a USB SPEED setting.

- **USB SPEED** (FULL, HIGH; FULL by default while high speed has no audio): `settings.c`, applied by
  `usb_set_high_speed`. Read before `usb_init`, so the first connect is at the chosen speed; a change afterwards
  disconnects for 300 ms and connects again (`usb_poll`), and the computer enumerates afresh. The menu reloads
  `SETTINGS.TXT` after USB DRIVE, so a computer's edit to it applies then.
- **TinyUSB built for high speed** (`tusb_config.h`): `dcd_connect` sets HSENAB only when the setting allows and
  clears it otherwise (Enaga's change, through the port's `musb_dcd_high_speed_allowed`); `enaga_usb_phy_start`
  still writes POWER = 0 first. MIDI's receive buffer is 1 KiB, since a receive is armed only with a whole packet's
  room (512 bytes at high speed). At full speed nothing else changes: TinyUSB writes MIDI straight from its buffer
  into the FIFO (the dedicated-FIFO path), so its transfer size never depended on the endpoint buffer size.
- **Descriptors:** the full-speed configuration is unchanged. At high speed: the AudioControl interface listing
  MIDI streaming alone, MIDI (two cables, 512-byte bulk) and the drive (512-byte bulk), no audio. The device
  qualifier, and the other speed's configuration (type 7, a copy of the other one) at both speeds.
- **FIFOs at high speed:** MIDI single-buffered (512 each way), the drive double (1 KiB each way), with EP0 3,136
  of 4,096 bytes, leaving 960 for UAC2's audio (the budget wants 640). Through the port's `musb_dcd_double_packet`
  (Enaga's change to `dcd_edpt_open`), which keeps every bulk endpoint double-buffered at full speed.
- **Debug port:** STATUS gains `USB_SPEED HIGH`, `FULL`, or `-` when not configured.
- **Tests** (`tests/test_usb_high_speed.py`): the high-speed configuration and FIFOs, the qualifier and the other
  speed's configuration at both speeds, MIDI to the unit at high speed, and the setting changed on the SETTINGS
  page reconnecting at high speed and saved. The rest waits for the emulator: its host sends and accepts bulk
  packets of 64 bytes at most, so packets from the unit (MIDI out and the debug port send up to 512 at high
  speed) fail as babble, and the drive's 64-byte packets end a 512-byte endpoint's transfer early. Full speed's
  tests pass unchanged.
- **For the emulator agent** (in addition to the desk study's request): at high speed the host must send and
  accept bulk packets of up to 512 bytes (the endpoint's wMaxPacketSize), as `usb_enumerate` now caps them at 64.
- **On the unit** (checklist step 24): USB SPEED HIGH on a rear port; check the speed (`USB_SPEED`), MIDI and the
  debug port, then time a copy to and from USB DRIVE with the `USB_DRIVE_...` lines; back to FULL, audio returns.

### High speed on the unit (2026-11-27)

Checklist step 24, on Windows 11 (build 26200), build 1842a5a; `~/smpltrek-debug/high-speed/FINDINGS-high-speed.md`
on the user's machine. **High speed works.** 100 MiB copies, each read back matching the source's hash:

| Copy | Port | Write MiB/s | Read MiB/s | Mount s |
|---|---|---|---|---|
| Full speed, audio off | rear (AMD 15B7) | 0.909 | 1.016 | 8.1, 7.9 |
| High speed | rear | 2.993 | 6.940 | 1.7, 1.7 |
| High speed, again | rear | 2.809 | 6.938 | 1.7, 1.7 |
| High speed | front (AMD 43FC) | 2.967 | 6.976 | 1.7, 1.6 |

- `USB_SPEED HIGH` after USB SPEED HIGH; Windows re-enumerated with no prompt or warning (the mass storage
  interface becomes MI_02, a new disk instance, `wpdfs.inf` installed once). The audio endpoints left and came
  back with FULL (one under a new endpoint ID); MIDI's devices kept their IDs. The debug port's large packets
  (`screen`, `log`) work at high speed. No eject failed; `USB_DRIVE ERRORS`, `CRASH`, `USB_MIDI_LOST` and SD errors
  0 throughout (66 `status` runs).
- **The card is now the limit, not USB.** Reading, `R SD_MS` is 11.9 s of 14.4 (the card gives about 8.4 MiB/s at
  the 23 MHz data clock, `mmcsd.c`); writing, `W SD_MS` is 28.3 s of 33.4 (about 3.5 MiB/s, the card's busy
  time). Faster still would mean the card's high-speed mode (CMD6, 46.5 MHz) or longer multi-block writes; not
  planned.
- **The interrupt during high-speed writes:** `USB_ISR MAX_US` rose to 327-347 us (5-8 at full speed; 15 while
  reading), 4.0 s of interrupt time in a 33 s write (12%). The OUT path reads 512-byte packets from the FIFO in the
  interrupt, several per entry when they back up (`OUT_BACKLOG` +174,000). Harmless now (no audio at high speed),
  but **for UAC2:** an interrupt that long spans almost three microframes; look at it before audio and the drive
  share high speed (the USB DRIVE page stops the app, but USB audio keeps running).
- `USB_AUDIO_IN UNDERRUNS` rose at each speed change or replug (0, 101, 754, 1082) and at no other time: the host
  stopping the stream at the disconnect. `LATE` stayed 0.
- `SD SLOW 375 MS` and `378 MS` in the log during the full-speed mounts, as before.

### UAC2 stereo at high speed (2026-11-27)

Branch `uac2`. Step 2 of the high-speed order: USB audio at high speed as USB Audio Class 2.0, stereo each way,
48 kHz, 16 bits (24 bits waits for the channels' step); full speed keeps UAC1 unchanged.

- **The configuration at high speed:** three functions. MIDI in an interface association (AudioControl 0, a UAC1
  header listing MIDI streaming 1, as MIDI 1.0 requires), UAC2 in another (AudioControl 2 with protocol 0x20, a
  clock source 1: internal, fixed, frequency and validity readable; USB streaming 2 -> line 3, line 4 -> USB
  streaming 5; streaming interfaces 3 and 4, PCM in 2-byte subslots), then the drive (5). With interface
  associations the device class is 0xEF / 2 / 1 at high speed; at full speed it stays 0 (the qualifier gives the
  other speed's). Endpoints 0x03 (adaptive) and 0x83 (asynchronous) at 28 bytes every microframe; their FIFOs
  32 bytes doubled, 128 in all, within the 960 left.
- **`usb_audio.c`:** the interface numbers and packet size follow the speed found at SET_CONFIGURATION (TinyUSB
  calls the drivers' reset before it records the bus reset's speed, so not there); it also takes the UAC2
  AudioControl interface and answers the clock's requests: CUR 48,000 (4 bytes), RANGE one subrange, validity 1,
  a SET taken and another rate logged. Packets still move on SOF in the interrupt, now 8,000 a second: 6 frames,
  5 or 7 to follow the computer, the IN ring's average over 256 packets (32 ms, as at full speed). The FIFOs are
  sized from the endpoint descriptors.
- **The interrupt's length:** TinyUSB's handler re-checks for endpoint interrupts that came in while it worked.
  At high speed the host refills the drive's freed FIFO half before the CPU has read the other, so one interrupt
  ran a whole 8 KiB transfer: 330-350 us on the unit (log "High speed on the unit"), past two SOFs. The port's
  `musb_dcd_int_pending` now stops reporting after 40 us; what is left stays pending in the wrapper and interrupts
  again at once, SOF first. The emulator's host does not get ahead of the CPU (the longest interrupt there is
  9 us), so the unit must show it (checklist step 25).
- **A first token:** at high speed a host may ask the IN endpoint in the microframe of SET_INTERFACE, before the
  first SOF loads a packet; that underrun is no longer counted late (the end of a recording logged L1).
- **Tests:** the emulator now models high speed (125 us microframes, 512-byte bulk, isochronous intervals; the
  emulator agent's work, uncommitted in its tree on 2026-11-27). `test_usb_audio`, `test_usb_drive` and
  `test_usb_debug` run at both speeds (a subclass with USB SPEED HIGH on the card): the UAC2 descriptors and
  clock requests, the loop through the app, a computer clock 1000 ppm fast and slow, a heavy callback, stopping,
  unplugging; a 512 KiB drive write and read with both audio streams running and no packet lost; the debug port's
  STATUS, screen and log in 512-byte packets.
- USB SPEED stays FULL by default until the unit has passed step 25. (It passed; HIGH is the default since
  2026-11-27, the user's call: the drive three to seven times faster, at the cost of audio on computers without
  UAC2, which set FULL.)

### UAC2 on the unit (2026-11-27)

Checklist step 25, Windows 11 (build 26200), build b7f905c, rear port; `~/smpltrek-debug/uac2/FINDINGS-uac2.md` on
the user's machine.

- **High speed passes.** Windows binds the UAC2 function to `usbaudio2.inf` (matching `USB\Class_01&SubClass_00&
  Prot_20`) with no prompt; 2 channels, 16 bits, 48 kHz both ways; MIDI (still under `wdma_usb.inf`, interface 0)
  and the drive (interface 5) as before; nothing with a warning. Recording CHECK's 750 Hz tone, playing 440 Hz to
  the unit, and both at once, 60 s each: no glitch, no gap, `LATE`, `UNDERRUNS` and `OVERRUNS` unchanged.
- **Beside a drive copy:** 180 s of playing and recording at once with a 100 MiB write and read in the middle:
  the only glitches are the tone stopping (USB DRIVE stops CHECK) and starting again; no counter moved. The write
  ran at 2.65 MiB/s and the read at 6.77 (2.99 / 6.94 without audio); the read-back matched. **`USB_ISR MAX_US`
  64 during the write** (327-347 before the re-check limit), 20 during the read: the fix holds.
- **Full speed: no recording while playing.** Recording alone and playing alone were clean (one recording had two
  small glitches 83 ms apart, no counter change; not seen again). Played and recorded at once, the recording got
  nothing until the playing ended; trials showed it whichever stream starts first, with one duplex stream, and
  across two processes. The unit sent IN packets every frame throughout. Open item.
- `USB_AUDIO_IN UNDERRUNS` rose only at the speed changes (the host stopping the stream at the disconnect), as
  before; the end of every high-speed recording logged `USB AUDIO IN L0 U0`. No `USB REQ` lines: Windows asked
  nothing the unit refused. The audio endpoints are different Windows devices at each speed (`Line (3- ...)`,
  `Line (4- ...)`).

### USB outputs (2026-11-27)

Branch `usb-outputs`. USB work step 4 as the user put it: 18 channels to the computer, the app's mix and eight
stereo outputs, and stereo from it, 16 bits, at high speed. Performance first (the user).

- **API** (proposed and agreed the same day; `docs/api.md` "USB outputs"): Main is the app's `out`, as before.
  `enaga::usb::send(out, stereo, frames)` (audio context) adds a block to Out 1-8; sends to one Out add up, an Out
  with none is silent, clipped at +-1.0. `enaga::usb::outputs()` is 8 while a computer records at high speed, else
  0. Two functions appended to `enaga_host_t`; the C++ wrappers check `host().size`, so an app built with them runs
  on older firmware (no-ops). ABI version unchanged. The PC test host: no computer (outputs() 0).
- **Descriptors:** the UAC2 IN path's cluster is 18 channels with no spatial positions, named by strings 4-21
  ("Main L" ... "Out 8 R"); 252-byte packets (7 frames of 36 bytes) every microframe. Its FIFO is 256 doubled, 512
  of the 960 left; the path from the computer is unchanged (stereo, 28 bytes). One endpoint for all 18: the core
  has four besides EP0, so eight stereo devices on the computer were never possible. Full speed keeps UAC1 stereo.
- **The ring:** 9 words a frame, a stereo pair a word (Main, then Out 1-8), so a packet is a straight copy of
  whole words into the FIFO: 54 writes a microframe (63 at 7 frames). At full speed only Main is written and sent.
  `usb_audio_write` writes whole blocks (the ring a multiple of the block, the head moving a block at a time).
- **The conversion** (each block, in the audio interrupt, after the app): 18 x 64 samples. The codec's bit-level
  conversion (`to_word`, branch-free, about 3 cycles a sample in `audio_isr`'s unrolled loop) ran at 13-14 a
  sample here: GCC left the loop rolled on one side of the CPU, ignoring `optimize("unroll-loops")` on a helper
  (and with the loop inline in `usb_audio_write`, the attribute hit an internal compiler error in
  `reorg_emit_nops`). Unrolled by hand four frames a pass, 11,575 cycles; with the conversion as C674x SPTRUNC
  (float to int, which saturates in hardware: the clipping, checked by the test app's +-1.5 Out) and the hand
  unroll, **3,455 cycles a block with all eight Outs sent (0.7 % of the CPU; 15,791 at first)**. NaN now gives
  full scale on USB rather than silence (to the computer only; the codec keeps `to_word`).
- **The packets** (each microframe, in the USB interrupt): the copy is 54-63 FIFO writes; the emulator does not
  time peripheral accesses (320 cycles there), so the unit measures it. STATUS gains `USB_AUDIO_COST`: the last
  and peak cycles of the block's conversion and of a packet's copy since the recording started. If the copy is
  dear, EDMA can do it (the CPU then writes a few PaRAM words a microframe instead).
- **Tests:** `tests/apps/outs` (Main 0.6 and a counter; Out k at k x 0.05, Out 1's right the counter, Out 5 never
  sent, Out 6 at +-1.5, Out 8 sent as two halves) and `UsbOutputs` in `test_usb_audio`: the 18-channel
  descriptors and names, every channel's level over 0.5 s (24,000 frames, none lost, the counters in step and
  aligned across Main and Out 1), clipping, sums, silence, `outputs()` going 0 -> 8 -> 0 with the stream; at full
  speed Main alone and `outputs()` 0. The stereo tests read Main out of the 36-byte frames at high speed.

### USB outputs on the unit (2026-11-27)

Checklist step 26 on Windows 11, build 6b534af (findings kept outside the repository).

- **When a stream started, all 18 channels were right in every frame:** three 60 s recordings and one of 120 s
  (WDM-KS, 16-bit), every level as the test app sets it (negative levels one LSB lower: the conversion rounds
  down), the counters in step and Out 1's equal to Main's, `LATE 0`, no underruns; also while playing to the unit,
  and beside a drive copy (write 2.87 MiB/s, read 6.75, `MAX_US` 65: as with stereo). Full speed: stereo as before.
- **Cost:** `WRITE` 3,576-4,285 cycles a block (0.7-0.9 %), peak 5,050; `LOAD` 869-905 cycles a packet (2.4 us
  every 125 us, about 1.9 % of the time), peak 1,211. The USB interrupt averages 4.7 us while 18 channels record
  (3.0 with stereo). No case for EDMA.
- **31 of 54 starts at high speed were dead:** Windows gave up after 0.8 s; a USB capture showed the unit's
  packets as babble, two of every four microframes, from the first to the last. In streaks, never during a stream
  that started well. Cause: Windows starts a recording with alternate settings 1, 0, 1 within 2.3 ms and asks for
  nothing until the last. The SOFs between load both halves of the double-buffered FIFO; alternate setting 0 left
  them there, and TinyUSB's flush on the next 1 repeats FLUSHFIFO only while TXPKTRDY reads 1, which with double
  buffering means both halves full: one packet stayed. The stream then ran with a stale packet ahead of every new
  one, the state unit session 6 showed is babble. The emulator does not show the babble (its double send needs both
  halves free of ISOUPDATE) but does show the packets left (2 after alternate setting 0). Fix: stopping the IN
  stream flushes until FIFONOTEMPTY clears (`flush_in`); test `test_a_stream_started_twice_in_a_row` at both
  speeds. Whether the full-speed "no recording while playing" item shares this cause is worth checking.
- **Windows' shared mode cannot open it** (open item): WASAPI shared, MME and DirectSound refuse 18 channels; only
  WDM-KS and WASAPI exclusive work. Microsoft documents shared mode as limited to eight channels.
- **Smaller:** the OUTS test app drew nothing, so the menu's picture stayed and the unit looked hung; it now shows
  a line. USB SPEED read FULL at the start because the last session had saved it (as meant). `USB_AUDIO_COST`'s
  peaks reset at each stream start, so read 0 between streams (as meant).

### Stereo beside the 18 channels (2026-11-27)

The user's choice after the open item on shared mode: the UAC2 IN interface gets two streaming alternate settings,
1 stereo (Main, front left and right, 28-byte packets) and 2 all 18 channels (252), so programs on Windows' shared
mode get a normal stereo device and those that open the device themselves get Main and Out 1-8. Stereo first, as
the ordinary case. The input terminal's cluster stays 18; each alternate setting's AS_GENERAL gives its own (UAC2
allows a stream's cluster to be a subset). One FIFO, sized for the largest (256 doubled, as before):
`uac_open` now allocates once per endpoint, not once per endpoint descriptor. `outputs()` is 8 only on
alternate setting 2, and the Outs are neither converted nor sent on 1. TinyUSB acknowledges a SET_INTERFACE that
a class driver declines (an alternate setting beyond those listed), so it is left at that. Tests: the stereo and
18-channel cases run the whole UAC2 suite each (`UsbAudioHighSpeed`, `UsbAudioHighSpeedAll`), and
`test_stereo_at_high_speed` checks Main alone, `outputs()` 0, and a switch straight to 2.

### Stereo and the restart fix on the unit (2026-11-28)

Checklist step 27 on Windows 11, build 326be66 (findings kept outside the repository).

- **The two formats work as hoped:** the Sound control panel's recording device has its Advanced tab again (2
  channels, 16 bit, 48 kHz, the only format), and WASAPI shared, MME and DirectSound record stereo (the unit is
  asked for alternate setting 1). WDM-KS records 18 channels (`O8`) or stereo, whichever it is asked for; WASAPI
  exclusive initialises with 18 or 2 (PortAudio still refuses 18, judging by the 2-channel mix format).
- **The PC blue-screened once** (`0x10D`, WDF_VIOLATION, with usbaudio2 in the dump) as a WDM-KS 18-channel
  recording started while the audio engine was already streaming the stereo format (some program had been
  recording from the unit since it started). Not repeated; afterwards no 18-channel start was made while a stream
  ran (104 starts, no further crash). Before it, a WASAPI probe's exclusive 18-channel `Initialize` had switched
  the interface to 2 and back twice under the running stereo stream, and the stereo then arrived damaged (packets
  of 4-28 bytes instead of 24, babble, about 58 % of the frames); after the reboot stereo was clean. Microsoft's
  driver lets a second client move the interface to another alternate setting under a running stream: open item.
- **Dead starts are not fixed:** 54 of 104 18-channel starts dead, in streaks, with the same babble two
  microframes of four from the first packet to the last, and the same SET_INTERFACE 2, 0, 2 within 2 ms in good
  and dead starts alike. Emptying the FIFO at the stop changed nothing, so the stale packet was not the cause.
  With USBPcap capturing, 21 of 22 starts were good (29 of 82 without), which points at timing. A good start's
  first packets: one, two empty, then one every microframe; a dead one's: empty, one, two empty, then babble.
- **Cost:** `WRITE` 3,548-4,684 cycles a block; `LOAD` read 1,287-1,302 after 18-channel starts (869-905 in step
  26; read between streams, so the last packet's). The USB interrupt averages 4.8 us at 18 channels, 3.0 stereo.
- Steps 6-8 (60 s, play and record, full speed) were not run: the brief stopped at dead starts.

### Feeding the IN FIFO: a diagnostic (2026-11-28)

The suspicion after step 27: the host's IN token arriving while the SOF interrupt is still loading the packet.
At 18 channels the load is 54 words (about 4 us), at stereo 6 (under 1); the token's place in the microframe is
the host's and holds for a stream, which would make a start good or dead as a whole, in streaks, and change with a
capture driver in the path. The emulator shows the two phases: there the SOF finds the FIFO empty at stereo (the
token came first) and one packet waiting at 18 channels. Also possible: the load writes TXCSRL as `TXPKTRDY`
alone, which writes 0 to FIFONOTEMPTY, a write-0-to-clear bit (Linux's MUSB driver writes those bits back as 1).

So a build where the debug port chooses how IN streams are fed (`usb_debug.py in-mode N`, taken at each stream
start, high speed only; STATUS `USB_IN_MODE`): 0 as before; 1 the load leaves the write-0-to-clear bits alone; 2
a packet waiting at the SOF is let go first, the load waiting up to 40 us for the microframe's token; 3 as 2,
single-buffered. And two measures of the last stream of 0.5 s or more: `USB_IN_AT_SOF` (what each SOF found:
the FIFO empty, one packet, both halves) and `USB_IN_WAIT` (modes 2-3: average and longest wait, timeouts). Test
`test_every_in_mode_streams` at both speeds; debug protocol 3. Owed on the unit (checklist step 28).

### Feeding the IN FIFO on the unit (2026-11-28)

Checklist step 28 on Windows 11, build 32dc9e2 (findings kept outside the repository). 25 one-second 18-channel
WDM-KS starts per mode in each of two rounds (0-3, then 3-0):

- **Modes 2 and 3 (the load after the microframe's token) had no dead start in 100 each**, then 20 quick starts,
  60 s of 18 channels, the same while playing, and stereo shared and WDM-KS, all clean. Modes 0 and 1 had 22 and
  25 dead of 50 (mode 0 clean in round 2, which streaks allow). So the cause is the load overlapping the token,
  not FIFONOTEMPTY's write.
- **`USB_IN_AT_SOF` did not tell good starts from dead ones:** nearly every SOF found one packet waiting in both
  kinds (the token after the interrupt's start); dead starts never had EMPTY below 18, good ones often 0-5.
- **In mode 2 the SOF found both halves full in nearly every microframe and the core still sent one packet a
  token, cleanly.** This contradicts the emulator's rule (from unit session 6) that two packets ready leave
  together as babble (relayed for smpltrek-re: one packet a token).
- **The cost of waiting:** the USB interrupt took 9-9.7 us against 4.9, `MAX_US` 48, `AUDIO_LOAD_PEAK` up to 104;
  and with stereo recorded while playing the token came later than 40 us after the SOF, so the wait timed out in
  nearly every microframe (44 us an interrupt, a third of the processor).
- **Full speed (modes not applied):** recording while playing still delivers nothing (open item), and a recording
  with nothing playing lost 2.77 s of 30 in two bursts, every other 1 ms packet, though the unit counted one each
  millisecond (new).

### IN loads on the endpoint's interrupt (2026-11-28)

Mode 4, now the default: the load after the token without waiting for it. The C6748's core interrupts when
TXPKTRDY goes from 1 to 0, which for a full double-buffered FIFO is a packet leaving, so the IN endpoint's transmit
interrupt now loads the next packet into the half just freed, about 125 us before the next token. The SOF loads only
into an empty FIFO, to start (the load then frees the other half at once, whose interrupt fills it). The wrapper's
bit for the endpoint is taken in `musb_dcd_int_status` / `musb_dcd_int_pending` before TinyUSB sees it
(`usb_audio_tx_isr`); the core's TX enable for it is set only while a mode 4 stream runs. Mode 4 applies at full
speed too (2 and 3 do not), where the same overlap may be behind the lost packets. Two interrupts a microframe
(about 2.5 us each on the emulator). The modes stay selectable (`in-mode`) until the unit has shown 4 (checklist
step 29). The tests pass on an emulator sending one packet a token; on the current emulator 35 of 41 USB audio tests
fail on its double-send rule.

### The IN load on the unit, and the diagnostic removed (2026-11-28)

Checklist step 29 on Windows 11, build 26095be (findings kept outside the repository), mode 4:

- **Every 18-channel start good: 50 of 50 ten seconds apart, 20 of 20 back to back**, and the four long streams
  after them; every channel as the test app sets it. The SOF found the FIFO full in 95-99 % of microframes.
- **Cost:** 3.0 us an interrupt, two interrupts a packet (about 15,400 a second at 18 channels): 4.65 % of the time
  while 18 channels record, 6.19 % with playing too, about 20 % more interrupt time than loading on the SOF and
  40 % less than waiting for the token. `MAX_US` 15 (66 beside a drive copy, as before). Shared stereo while
  playing, mode 2's worst case, was 3.0 us an interrupt.
- **Clean:** 60 s of 18 channels with and without playing, 30 s of shared stereo while playing, WDM-KS stereo, and
  60 s of 18 channels beside a 100 MiB drive copy (2.91 MiB/s).
- **Full speed:** neither fault of step 28 showed, in mode 4 or mode 0 (two rounds each): recordings while
  playing got audio throughout, and without playing no packet was lost. So they come and go, or something else
  in these builds mattered; not answered.

So the load on the endpoint's interrupt stays, at both speeds, and the diagnostic goes: modes 0-3, the debug
port's IN_MODE (protocol 4) and STATUS `USB_IN_MODE`, `USB_IN_AT_SOF` and `USB_IN_WAIT`. Test
`test_packets_load_on_the_endpoints_interrupt` (two interrupts a packet, no late packet) at both speeds.

### Two recording devices (2026-11-28)

The user's choice after step 27's blue screen: stereo and 18 channels as two streaming interfaces, two recording
devices on the computer that may run at once, instead of alternate settings of one. The 18 channels keep Main as
their first pair, so a DAW records the mix and the stems from one device, sample-aligned (a DAW usually opens one
input device; two Windows devices need not line up).

- **Descriptors (high speed):** the UAC2 function has interfaces 2-5: AudioControl, audio out (3), stereo to the
  computer (4, endpoint 0x83, 28 bytes) and all 18 (5, endpoint 0x84, 252 bytes); the drive moves to 6. Each
  stream has its own line input terminal with a cluster as its own (2 channels front left and right; 18 without
  positions, named as before) and its own USB streaming terminal, both named by a string ("Main" 22, "Multitrack"
  23) so the computer can tell the devices apart. Full speed is unchanged (stereo, endpoint 0x83).
- **One IN ring, two readers:** `usb_audio_write` writes Main always and Out 1-8 while the 18 channels stream; each
  stream has its own tail, priming and level (`struct in_stream`), loads its packets on its own endpoint's transmit
  interrupt (the wrapper's bits 3 and 4, `usb_audio_tx_isr`), and logs its start and end (`USB AUDIO IN ...`,
  `USB AUDIO IN18 ...`, each with its own L and U counts). A block is not written while a running stream's ring is
  full, as before. `outputs()` is 8 while the 18 channels stream.
- **Cost:** nothing more while one device records. Both at once add the stereo stream's loads and interrupts
  (about 4 % of the processor by step 29's figures; on the emulator 12,000 interrupts in 0.5 s for 8,000 packets,
  some serving both). FIFO RAM: endpoint 3 now 64 bytes, 4 512; 3,776 of 4,096 bytes in all. Endpoint 4 was the
  core's last.
- Tests: `UsbAudioHighSpeedAll` runs the UAC2 suite on interface 5 and endpoint 0x84; `test_stereo_and_eighteen_at_once`
  starts the 18 under a running stereo stream, stops and restarts the stereo beside it, and checks both whole.

### Two recording devices on the unit (2026-11-29)

Checklist step 30 on Windows 11, build 3f2dd9c (findings kept outside the repository). No blue screen.

- **Both devices record, alone and at once, in either order, with and without playing:** 50 of 50 and 10 of 10
  Multitrack starts good, 20 of 20 while Main recorded, starting one never disturbed the other. Beside a drive copy
  (2.77 MiB/s, `MAX_US` 65) both kept their streams.
- **Cost:** Main alone 3.2 % of the time (15,800 interrupts a second at 2.0 us), Multitrack alone 4.6 %, both 6.1 %
  (22,400 a second: interrupts serve both), 7.5 % while also playing. `AUDIO_LOAD_PEAK` 74.
- **Windows names both "Line (Enaga SmplTrek)"**, ignoring the terminal and interface strings, and made the newly
  seen Multitrack its default recording device. Multitrack also works in shared mode (an 18-channel float mix
  format): the eight-channel limit did not hold for a device Windows had no stored format for. Both hang off the
  one audio function (`MI_02`); MME and DirectSound list both as 18 channels.
- **Gaps, new:** now and then 24 frames (four packets) go missing and Windows puts 14 zero frames in their place;
  a capture shows two consecutive babbles on the endpoint. So the core occasionally sends both halves in one
  packet. Main alone worst (about one every 2-3 s, also with WDM-KS), Multitrack about one a 20 s, Main beside
  Multitrack rarely; some within 10 ms of the other stream's start or stop. None at full speed, none counted by
  the unit. Step 29's build had none in its stereo and 18-channel recordings.

### Two devices: a diagnostic of the gaps, and telling them apart (2026-11-29)

Two suspects for the gaps, both about where a load falls in the microframe. A load at a microframe's very end,
where ISOUPDATE then releases both halves at one SOF; or a load delayed past the next token, the overlap of step
28 made rare. ISOUPDATE served loading on the SOF; with the FIFO kept full the host takes the older packet either
way (step 28). So the debug port chooses it (`usb_debug.py isoupdate 0|1`, protocol 5; off by default, taken as a
stream starts), and STATUS `USB_IN_LOAD MAIN` / `ALL` count each stream's interrupt loads by when they come after
the SOF's interrupt (six 25 us bins, the last 125 us or later, and the latest). Test
`test_with_and_without_isoupdate`.

Telling the devices apart: Multitrack's input terminal is now a digital audio interface (0x0602), not a line,
since Windows names by terminal type; and the streaming interfaces carry the names as interface strings. Whether
Windows then names them differently, and which it makes the default, is for the unit (checklist step 31).

### The gaps were ISOUPDATE (2026-11-29)

Checklist step 31 on Windows 11, build e15f1a2 (findings kept outside the repository):

- **ISOUPDATE off: no gap in 625 s** (365 s of Main, 260 s of Multitrack), including both at once, both while
  playing, and 20 Multitrack starts during one Main recording (all good). **On: 22.5 gaps a minute on Main alone,
  2.5 on Multitrack**, last session's shape. Cost the same either way: Main 3.2 % of the time, Multitrack 4.7 %,
  both 6.8 %, both while playing 7.7 %.
- The load times did not tell the settings apart: about 99 % of interrupt loads came within 25 us of the SOF's
  interrupt and about 1 % 125 us or more after, under both. So the core lets both halves go at one SOF now and
  then when it holds packets for it, whatever the load's moment; without holding, it sends one a token.
- **Names:** Main is "Line (Enaga SmplTrek)" and now Windows' default recording device; Multitrack is "Digital
  Audio Interface (Enaga SmplTrek)". The interface and terminal strings appear nowhere. MME cuts Multitrack's name
  to 31 characters, "Digital Audio Interface (4- Ena".

ISOUPDATE now stays off for IN streams, at both speeds, and the diagnostic is gone (the debug port's ISOUPDATE,
protocol 6; STATUS `USB_IN_LOAD`). `test_packets_load_on_the_endpoints_interrupt` checks it off. smpltrek-re's
emulator now sends one packet a token with both halves ready (its merge `usb-iso-one-packet`), and the suite passes
on it. Full speed without ISOUPDATE is tested on the emulator only.

### Atomics on bytes and halfwords, and GCC's compare-and-swap (2026-11-27)

`std::atomic<uint8_t>` and `<uint16_t>` read-modify-writes compiled but failed to link: GCC's C6000 back end does
only 32-bit words inline (in a branch's delay slots, where the C674x takes no interrupt) and calls libatomic's
`__atomic_*_1/_2` and libgcc's `__sync_*_1/_2` for narrower types, and neither is linked. The runtime now has them
(`runtime/runtime.cpp`): a 32-bit compare-exchange of the aligned word holding the value, retried if anything in
the word changed, so a neighbouring byte written meanwhile is kept. Defined under other names with asm labels, as
GCC treats the library names as builtins. Loads, stores and test-and-set were already inline and atomic; 64-bit
read-modify-write still has no library (`__atomic_*_8`).
- **GCC's compare-and-swap was miscompiled.** Its pattern (`*sync_compare_and_swapsi`, `config/c6x/sync.md`)
  wrote the comparison's predicate into operand 2, the expected value, which it declares only as an input; its own
  scratch predicate (operand 4) went unused. Wherever the allocator kept the expected value in that register, the
  code after the swap compared the 0/1 predicate with the loaded word: a compare-exchange loop on a 32-bit atomic
  then never ended (unless the value was 0 or 1). `exchange` is built from the same pattern and was correct only by
  allocation luck. The runtime's first narrow atomics hung on it on the emulator. Fixed by
  `tools/patches/gcc-13.3.0-tic6x-cas-predicate.patch` (the predicate into the scratch), applied by
  `build_tic6x_gcc.sh`; the release workflow's toolchain cache key covers `tools/patches/`, so the next release
  builds and packages the patched compiler. Toolchains of v0.4.0 and earlier have the bug.
- **No effect on existing code:** the firmware and all five examples are byte-identical built by the old and new
  compiler, and identical with and without the runtime's additions (`--gc-sections` drops what an app does not
  use).
- **Test** (`test_atomics.py`, `tests/apps/atomics`): every operation's result, wrapping, compare-exchange's two
  outcomes, the `__sync` forms and the neighbouring bytes at every offset in one context; then `audio()` and the
  main loop race on a byte and a halfword counter (fetch_add, and a compare-exchange loop) for 1.2 million main-side
  and about 31,000 audio-side updates: none lost. The control, a plain 32-bit counter raced the same way, loses
  thousands. A plain increment loop turned out to be atomic by accident (GCC fits the load, add and store into the
  loop branch's delay slots, and a pending branch holds interrupts off), so the control's read and write straddle
  a call to straight-line code.

### The screen in a browser (2026-11-29)

A web page that mirrors the unit's display and works its controls over the debug port, with no firmware change:
`tools/screen/index.html`, served on localhost by `tools/screen/serve.py`, since Web MIDI with SysEx needs a secure
page.

- **The client** (`tools/screen/debug_port.js`) keeps the protocol's rule that a new request cuts short the answer
  under way. Requests queue and go one at a time, input ahead of any screen still waiting. A screen is complete
  when rows 0-127 have all come. The client has no timers: the page ticks it each animation frame, and the test
  ticks it on emulated time.
- **The page** finds the debug port as `usb_debug.py` does: HELLO to each Enaga output, debug-looking names first.
  Inputs that don't answer are closed again, so the app's MIDI port stays free for other programs. It then polls
  the screen whenever nothing else waits. That is about 20 frames a second on a unit (a screen took 50 ms in
  session 6), with no added load on the unit beyond answering.
- **Input:** keys held as long as the button or key is held; F1 + POWER for the menu; knobs on the mouse wheel;
  pads with a velocity. Everything is let go when the page loses focus or closes.
- **Tests:** `test_screen_page` runs the client under Node against the firmware on the emulator, relaying its
  SysEx: hello, whole screens, the queue order, a refused POWER, the menu opening, a knob, and the last screen
  equal to the display. The page itself was checked in headless Chromium against a stand-in port: it connects,
  draws, and sends clicks, keys and wheel turns. The user tried it on a unit (2026-11-29).
- Later, if the frame rate matters: a debug command sending only the rows changed since the last screen, packed.

### The compiler: a float-to-double conversion's late half (2026-11-30)

[Hako](https://github.com/chalkwalk/hako), a firmware platform for the Sonicware ELZ_1 (the same C6748), found it with
GCC 15 as a music clock running 5000 ticks a second (its `toolchain/gcc-c6x-dp2-cost.patch`); GCC 13.3 has the same
code. SPDP (float to double) and RCPDP, type "dp2" in the C6x back end, write their result's high register a cycle
after the low one, and the scheduler gave dp2 no latency against a later write of the same register, as it gives
MPY2. So it could write that register again in the very next cycle, two writes of a register in one cycle,
undefined on the C674x (seen: `[a1] spdp a4,a5:a4` then `[!a0] mvk 0,a5`, the -1.0 on the other path mixed with
the converted value), or put the conversion in a branch's last delay slot, where the late half lands in the code
branched to.

- **Found here:** of 600 small functions converting floats beside branches (`tests/test_toolchain.py`), built with
  the app flags, GCC 13.3 got 3 wrong at -O2, none at -O1, -O3 or -Os. Enaga's firmware, its GCC-built libraries
  and every app built by the tests had none (the firmware has no conversion at all); TI's prebuilt DSP library has
  conversions in last delay slots, scheduled knowingly by its own compiler.
- **Fix:** `tools/patches/gcc-13.3.0-tic6x-dp2-cost.patch` gives dp2 MPY2's two cycles; `build_tic6x_gcc.sh`
  applies it. `tools/check_dp2_slots.py` finds both patterns in a disassembly (a dp2 instruction whose high
  register a single-cycle instruction writes in the next cycle, CALLP's nops counted; or one in a branch's last
  delay slot); `test_toolchain` builds the 600 functions at each level and checks them, and the firmware and the
  apps built. Patched: none.
- **Apps built with the v0.4.0 toolchain** may carry it if they use doubles; the next release ships the patched
  compiler (and its patch in the source archive, `package_toolchain.py`).

### Apps from the computer, and tests on the unit as scripts (2026-11-30)

Two things [Hako](https://github.com/chalkwalk/hako) does (`hako run`, `hako test`), done Enaga's way.

- **Sending an app** (debug protocol 7): APP_BEGIN carries the package's header and size, stops the running app
  and checks the header against the app window; APP_DATA brings the rest in order, the payload straight into the
  window as `load_path` reads it from the card, the icon aside; APP_END checks the CRC and installs the package as
  `/ENAGA/APPS/<folder>/APP.ENA` (written as `APP.NEW`; the old one becomes `APP.OLD` until the new one has its
  name, and goes back if the rename fails or, after a power cut between the two, when the apps are next looked at;
  so a failed write leaves the old app), starts it, or both. The start waits for `apps_service`, the next pass, since an app failing in init()
  leaves for the kernel loop, not in the middle of an answer. Started from memory, an app has no folder and no boot
  record, so it doesn't start again at power-on; installed and run, it starts from the card as from the menu.
  `load_path` is split so both paths share `start_loaded`. Binary data goes 7 bytes to 8 (Hako's encoding), 256 a
  message: the synth (156 KB) in about 1.3 s at full speed and 0.8 s at high speed on the emulator (an upper bound:
  the test relays every 5 ms).
- **Where:** `usb_debug.py run` / `install` and `Client.send_app` (which waits for STATUS to say the app runs, or
  raises the unit's reason); the screen page's "Send an app" (Run, Install, Install and run), from Chrome on any
  computer. Tests: `SendApps` (from RAM, installed, installed only, the refusals), and the page's client sending
  one to the firmware (`test_screen_page`).
- **Tests on the unit as scripts:** `tools/unit_test.py` runs `tests/unit/*.py`, each `run(u)` with steps, checks,
  log and STATUS waits, input, screenshots and `u.run_app`; a transcript and `results.json`. First scripts: the
  basics (greeting, STATUS, a frame), sending apps, and the crash test app's six failures with Enaga recovering
  each time (test_e1's cases, on the hardware). `test_unit_scripts` runs them all on the emulator; `unit_card.py`
  stages them with the runner, `usb_debug.py` and the apps as `build/unit-card/unit-tests/`. The emulator's debug
  transport moved from the tests to `tools/emulate.py` (`EmulatorTransport`) for this.
- **On a unit:** not yet; the next session can start with `python unit_test.py` in `unit-tests/`.

### Tests on GitHub, and the code review's small leftovers (2026-11-30)

- **Tests on pull requests:** `.github/workflows/test.yml` runs `tests/run.py` on pull requests and pushes to main,
  with smpltrek-re checked out at a pinned commit (`SMPLTREK_RE_REF`, bumped when the tests need a newer
  emulator). The toolchain and TI's compiler come from the release workflow's caches (same keys). The emulator
  disassembles with its own repository's `tools/tic6x`, so the job links Enaga's there. A missing tool makes tests
  skip rather than fail, so the job fails on any skip but one: `test_toolchain`'s check of what was built, which
  finds nothing in the empty folder `tests/run.py` gives each file. Tried locally against a fresh clone at the
  pinned commit: 36 of 36 files pass; GitHub has not run it yet. A release runs it too: `release.yml` calls it
  as a reusable workflow (`workflow_call`), and its build and publish job waits for it (`needs: tests`), so a tag
  on a commit that never went through main is still tested.
- **Apps beyond the menu's 24:** `apps_scan` counts every app folder and keeps the first `max`; with more than 24
  the menu says `24 OF n APPS SHOWN` under its title (unless another message is showing) and logs it
  (`test_apps_beyond_the_menus_24_are_counted`, 26 copies of TONE).
- **SYNC IN's minimum interval:** an edge within 50 ms of the last one counted is ignored (bounce, a glitch); 50
  ms is 600 BPM at 2 pulses a beat, twice `TEMPO_MAX`. The original firmware takes at most one edge a millisecond
  (its 1 ms Clock, smpltrek-re HW-31). `test_sync_in_edges_closer_than_50_ms_are_ignored`: a burst of four
  pulses 5 ms apart counts once.
- **One version number:** `VERSION` in `firmware/build.py` is the only place; the build passes `ENAGA_VERSION`
  and `ENAGA_BCD_DEVICE` (USB's bcdDevice, 0xJJMN) to the C code, and kernel.h refuses to build without them.
  The tests take it from `build.VERSION` too, and `test_usb` checks bcdDevice. The README's and
  getting-started's versions are still edited by hand at a release.
- **Open items tidied:** unit session 6 moved here as a log entry (above, before 0.3.0); the finished USB work plan,
  USB DRIVE's speed, the TinyUSB port and the prebuilt DSP library's first release taken out.

### Faults Enaga runs into for the app, card loops, update's time, pointer checks (2026-11-30)

- **A fault while Enaga runs for the app is the app's.** Until now only a PC inside the app window was; a jump to
  nowhere, from the app's own code or through a callback it gave Enaga, faulted outside the window and took the
  kernel crash screen. `exception.c`'s `app_context()` now also blames the app when the exception came in its
  start-up or stop (`app_busy`), in a main-loop call to it (`app_calling`, set by `APP_CALL` around update, draw,
  events, SysEx and the file callbacks, host functions they call included), or in its audio callback with no
  other handler nested (`irq_active` 1 and `audio_in_callback`). A handler nested over the callback, or the main
  loop's own work while an app runs, is still Enaga's. On this chip a bad data pointer does not trap, so the
  faults in question are bad code pointers. The emulator stops at a fetch from unmapped memory (what the chip
  does there is not known), so the tests put an SWE at an unused Enaga address and point there: the crash app's
  STEP 7 (a file load whose callback is that address), 8 and 9 (a jump from update, from audio), and a kernel
  fault through Enaga's pad callback with an app running, still the crash screen. The first three fail without
  the change.
- **Card work feeds the watchdog only for 5 s of one call to the app** (`watchdog_feed_card`, `WATCHDOG_CARD_MS`,
  measured from `app_call_start`, which `APP_CALL`, the start-up and `stop()` set). An app looping on the card in
  update was never dropped; now it is, 6 s at most after the call began (the crash app's STEP 10, saving in a
  loop: running at 4.5 s, dropped by 6.5). Outside calls to the app, and for the file service's queued work,
  card work feeds as before. 5 s is about 38 MB read or 10 MB written at a unit's card speeds; api.md says so.
- **update(ms) gets the time as it is called.** It got the pass's `ms`, taken before input was polled; OK in the
  menu starts the app during that polling, so its `init()` read a later `ms()` than its first update was given.
  The menu test app logs `UPDATE MS BEFORE INIT` if that happens (it did, before the change).
- **Pointer checks in a debug build:** `build_app.py --checks` compiles the app's own sources with
  `-fsanitize=null,alignment -fno-sanitize-recover=all`; GCC's tic6x back end instruments them and calls
  `__ubsan_handle_type_mismatch_v1_abort`, which the runtime gives (`fatal("NULL POINTER app.cpp:15")`, or
  `MISALIGNED`). `test_checks` (its own app): both checked reads stop the app with the line; unchecked, a
  misaligned read goes on (the emulator stops at a null read, which the chip does not). The SDK's unaligned-safe
  helpers (`<enaga/bytes.hpp>`) and api.md's note on null reads were already in (E4, the SDK), so that open item
  is closed with this.

### More scripts for the unit, and test_toolchain building what it checks (2026-11-30)

- **test_toolchain** checked the firmware and apps for dp2 slots only if they had been built already, and
  `tests/run.py` gives each file an empty folder, so it always skipped and CI never checked them. It now builds the
  firmware, the examples, the template and CHECK itself (35 s); CI fails on any skip at all.
- **Scripts in `tests/unit`:** `menu` (F1 + POWER pauses TONE, whose STEP 1 note then doesn't come, and resumes
  it), `settings` (MIDI CH up and down in one visit saves nothing; a change is saved, then put back, either way
  round if it was 16), `synth` (pads, a held chord, no overrun), `check_app` (CHECK's AUDIO tone, LOAD with 64 synth
  voices over 10 % and no overrun, PANEL, CARD's three measurements, judged on a unit only, MIDI's one message out,
  REC's 5 s recorded with none lost and played back with no wrong sample or underrun), and `crash_recovery`'s card
  loop (STEP 10; 7-9 need a poke the debug port lacks). All pass on the emulator; `test_unit_scripts` runs them in
  about two minutes beside the other files.
- **Found on the way:** the emulator's 4 MiB card was too small for CHECK's 4 MiB test file (now 32 MiB for the
  scripts); `unit_test.py` run in a checkout kept packages built from older sources in `build/unit-tests/packages`
  (it now clears that cache each run); and a key sent while an app holds the main loop gets no answer until the
  app is dropped (the script expects that for STEP 10).

### The site: seawaffle.github.io/enaga (2026-11-30)

The user's decisions: a site at seawaffle.github.io/enaga, Docusaurus (as Hako's), owner docs written fresh, and a
central app catalogue built from source. The look came out of three drafts (the first rejected as looking
generated): the screen's 16 greys, warmed, as the whole palette (light takes its ground from the top of the ramp,
dark from the bottom), teal from the unit's arrow keys for links and main buttons, Geologica, and only real screens
from the emulator.

- **website/**: Docusaurus 3.9 (`npm ci`, `npm run build`), baseUrl `/enaga/`, broken links fail the build. The
  guide: What Enaga is; for owners, Install, The menu and settings, Get apps, Copy apps by hand, USB, Going back,
  FAQ; for developers, Your first app, Testing without a unit, The debug port, Adding an app to the Apps page.
  `docs/*.md` stay the developer reference, linked from there. `tools/site_screens.py` takes the screenshots
  (128 x 128 PNGs, shown with square pixels) on the emulator.
- **Connect** (`static/connect/`): the unit's screen live on a drawing of the panel, each control where
  smpltrek-re's emulator panel places it (its coordinate table, copied, and its way of placing by centre in panel
  units), keys, knobs (drag, scroll, push) and pads from the mouse or the keyboard (the keys `tools/screen` uses),
  apps sent to try or install, the screen saved as a PNG. It uses `tools/screen/debug_port.js`, which the build
  copies in (one client, still tested by `test_screen_page`), through `static/shared/unit.js` (finding the debug
  port, in words for an owner). The plain pages share the docs' look and theme choice (`static/shared/site.css`,
  `site.js`, Docusaurus's `theme` key).
  **Double-size screen**, a checkbox here and on the Try page (`panel.js` `bigScreen`, one remembered choice for
  both), keeps the screen's bottom right corner where it is, so it covers only the jacks and gain knobs drawn for
  orientation and rises out of the panel's top; every control stays clear.
  **The unit's yellow** (2026-12-21, both pages): a checkbox drawing the screen's greys as shades of the display's
  yellow, RGB 230, 255, 66 at full brightness (the median lit colour in 133 photos of a unit, hue 68)
  (`shared/site.js` `EnagaScreen`, localStorage `screen`, one choice for both pages; Connect's PNG takes it too).
  `tools/video.py --yellow` does the same with ffmpeg's colorchannelmixer (`YELLOW`). The grey stays the default, as
  the frames are greys 0-15 everywhere else.
  **Screen only** (2026-12-17, `panel.js` `screenOnly`, both pages): the screen alone on black, as large as the window
  allows (the smaller of its width and height), for watching or recording a performance. The screen's well moves into
  a layer over the page and back, since the panel is a size container (`container-type`), which would hold a fixed
  child inside it. Esc or a corner button, shown while the mouse moves, ends it; the keyboard plays on meanwhile.
  **The Try page's VOL knob** (2026-12-17, `panel.js` `volume`, given by `try.js` only): the page's own volume, a
  Web Audio gain between the app and the speakers, 0 to 1 in twentieths, the gain the level squared (the middle about
  -12 dB), remembered for the next visit. The app hears nothing of it, as the unit's VOL is analogue. On the Connect
  page it stays drawn and inert: the sound there is the unit's.
- **The catalogue**: `catalogue/<FOLDER>.json` per app (the five examples to start with), its source an in-repository
  path or a repository and a pinned commit. `tools/catalogue.py check` validates and starts each on the emulator
  (`test_catalogue`, so pull requests run it); `site OUT` builds every app for the newest three releases from
  v0.4.0, each with that release's own build_app.py from `git archive` of its tag and this checkout's compiler, and
  writes `index.json`, the packages and each app's screen. The **Apps** page (`static/apps/`) lists them, offers
  each release's download, and sends the unit's matching build, after checking its size and SHA-256, to try or
  install. Packages are served from the site itself, so no cross-origin fetch is needed. 0.4.0 speaks debug
  protocol 2, so units on it get downloads only; sending needs protocol 7.
- **Publishing**: `.github/workflows/site.yml` builds the catalogue (toolchain, cl6x and the emulator, as the tests
  do) and the site, and deploys to Pages, on pushes to main that touch the site, the catalogue or the examples;
  `release.yml` starts it after publishing a release, so that release's builds appear. Pages has to be switched to
  GitHub Actions in the repository's settings first.
- **Left open**: apps that need data files on the card (sample packs) can't install from the browser, since
  protocol 7 sends one package; the Connect panel's layout is the emulator's, not checked against a unit; the
  old `tools/screen` page stays for use without the site.

### The backstop, instead of the hardware watchdog (2026-11-30)

The user's decision: Enaga is to hand the chip over to the original firmware from its menu (an owner switching
between apps and the stock instrument, as [Hako](https://github.com/chalkwalk/hako)'s STOCK does). The hardware
watchdog (branch `hw-watchdog`) rules that out: once armed, only a chip reset stops TIMER64P1, and the original
firmware uses TIMER64P1 itself (its codec PLL trim). So that branch is not merged, and hangs with interrupts off are
caught another way.

- **The route** (`kernel/irq.c` `irq_exception_route`): the interrupt controller's exception combiner sends an event
  whose EXPMASK bit is clear to the CPU's exception input (EXCEP), and the CPU takes an external exception with
  TSR.GEE and TSR.XEN set whatever GIE says. `exceptions_enable` now sets XEN. The event is TIMER64P2's (25,
  `hal/timer.c`), in the dual 32-bit unchained mode TIMER64P0 already uses, counting to 500 ms of its input (believed
  186 MHz).
- **Restarted by the tick:** every 10 ms tick restarts the count (`backstop_timer_restart`, counted in
  `backstop_kicks`). So the event comes only once the tick has stopped for 500 ms: never in normal running, and when
  it comes it is a hang, never resumed. The exception path (`exception.c` `backstop_tripped`):
  - an app's hang (PC in the app window, or Enaga running for the app) drops the app as `APP HUNG, IRQS OFF`, short
    enough for the status page's 21 characters, which shows `E` for EFR's EXF (bit 30) beside the PC;
  - Enaga's own is the crash screen, `INTERRUPTS OFF`.

  500 ms is under the main-loop watchdog's 1 s, so an app hung with interrupts on is still that watchdog's.
- **The first version resumed,** and smpltrek-re's emulator agent suggested this one. Its event came every 250 ms
  and `nmi_entry` checked the tick's time-stamp and returned with B NRP when it was fresh. That depended on the chip
  taking the external exception only where the code could be resumed (NTSR.IB clear), which the manuals don't
  promise. With the restart there is nothing to resume, and `nmi_entry` is fault-only again, as on main.
- **Two things found on the way.** Interrupt entry clears TSR.XEN, so `isr_common` sets it again: handlers, the
  app's audio callback among them, are covered too. An exception taken in a handler saves XEN off in NTSR, and
  `exception_resume` restored that into the kernel loop: after an app failed in its audio callback, no later hang
  would have been caught. It now sets GIE, GEE and XEN in NTSR and clears INT, as the kernel loop is main context.
  GIE matters for the backstop's own drop, since the app that hung had cleared it.
- **STATUS** `BACKSTOP ON KICKS <n>` (debug port, `usb-debug.md`): about 100 a second while armed.
- **Stopped** (`backstop_stop`) by the crash screen and the switch-off, which wait with interrupts off on purpose,
  and to be stopped before a hand-over to the original firmware. `fault()`'s waits come before it starts.
- **What it doesn't catch,** where the hardware watchdog would have: the CPU stalled on a bus access that never
  completes, a hang in the exception handler (NMIE is off there), code that rewrites the interrupt controller or
  TIMER64P2. And it can't restart a unit that has locked up completely. The crash screen waits for POWER as before.
- **Tests:** smpltrek-re's emulator models the exception combiner and external exceptions since c80389c (asked for
  in `build/briefs/BRIEF-emulator-external-exception.md`); all 38 files pass on it, as they did on a stand-in model
  in a scratch copy before it landed. The tests:
  - every tick restarts the timer and nothing fires, with the app and its audio running;
    `test_boots_without_card_and_runs_audio` counts every interrupt entry exactly;
  - the crash app's STEP 11 (from `hw-watchdog`: GIE cleared, a loop) is dropped about 500 ms after the last tick,
    with the tick stopped meanwhile, and the kernel loop and the restarts go on;
  - after an exception in the audio callback, an injected hang with interrupts off is still caught;
  - injected Enaga code with GIE cleared ends on the crash screen, which then waits a second with no second crash;
  - `crash_recovery` on the unit has STEP 11.
- **On the unit:** checklist step 32.

### Unit session 7 (2026-12-01)

Run by a Windows agent alone (the person at the unit only flashed and restarted), branch `unit-session-7`, build
255d868: the backstop and the PRU experiment on main's firmware. Findings: `~/smpltrek-debug/session-7`.

- **Passed:**
  - baseline: the backstop on, 1.0005 kicks per 10 ms;
  - `unit_test.py` (94 of 95 checks);
  - CHECK's REC, twice: `WROTE 240000 LOST 0`, `PLAYED 240000 BAD 0`, no underrun;
  - RECORDER's takes in 24-bit and float, valid files;
  - USB DRIVE, with the debug port answering throughout;
  - SETTINGS, WIDGETS' pad map, FILES with `KICK_(1).WAV` drawn exactly, knob speed-up, the synth's PATCH page;
  - full-speed USB audio: no lost packet in 2 x 30 s, and the tone whole in 3 x 30 s recorded while playing. Both
    full-speed open items are not seen on this build;
  - the Connect page over Web MIDI (Edge through Playwright): connected, screen live at 30 frames a second, a click on
    STEP 1 played the tone, Try it sent and started TONE.
- **The backstop fired on STEP 11 and Enaga recovered, but called it `CPU EXCEPTION`:** EXF is EFR bit 30, not
  bit 1, which the brief to smpltrek-re had wrong, so emulator and firmware agreed and the tests passed. Fixed
  (`EFR_EXF`). smpltrek-re's emulator has the same fix (c05efee, merged 5e52503), and on it all 38 files pass
  again, the backstop's hang tests and `crash_recovery` among them. No backstop exception at any other time in the session.
- **PRU, STEP 1:** the PRU runs, `1000MS` three times, so its clock is 186 MHz as believed. It reads SYSCFG, PSC and
  GPIO, and writes and reads TIMER64P3. HOST1CFG reads `00700001`, bit 0 set, which the TRM's map calls reserved.
- **PRU, STEP 2 works:** a PRU holds the DSP in local reset, sets HOST1CFG, and the DSP starts there. STEP 3 and 10
  lit green and the unit switched off 3.3-3.5 s after OK, as the target program does.
- **PRU, STEP 3 froze:** USB went 0.43 s after OK (the teardown reached USB0), the screen kept the PRU app's last
  frame, no logo, no LED, POWER dead. A power cut recovered it, and with it the PRU's record was lost. Not yet known:
  whether the teardown finished, whether the boot ROM runs after a local reset at all, and whether HOST1CFG's bit 0
  matters for it.
- **Remarks to follow up:**
  - one debug-port TURN of 20 doesn't speed a knob up, while 20 TURNs of 1 do, and 20 TURN requests back to back got
    one answer;
  - USB SPEED reconnects as soon as LEFT or RIGHT changes it, before OK;
  - WIDGETS' NAME page and RESET dialog hold the page keys;
  - `crash_recovery` STEP 10 leaves `/SAMPLES/LOOP.BIN.TMP`, and FILES lists non-WAV files;
  - text cut at the right edge (CHECK REC's hint, LEVELS' hint, long file names);
  - message bars cover the line below them;
  - after a USB DRIVE eject the status reads `CARD OK` and the menu keeps `USB DRIVE EJECTED`;
  - three audio overruns during the crash cases.
- **The brief copied a `SAMPLES` folder over the card's own,** replacing the owner's `KICK_(1).wav`. Briefs now must
  not write into existing card folders: test files go in a folder of the session's own.

### Unit session 8 (2026-12-02)

Branch `unit-session-8`, build 3d4c99f: the backstop with EFR.EXF at bit 30, and the PRU experiment's second round.
The person at the unit pressed POWER on cue and reported the LEDs. Findings: `~/smpltrek-debug/session-8`.

- **The backstop passes (checklist step 32):** `crash_recovery` 48 of 48, and STEP 11 by hand gives `APP HUNG, IRQS
  OFF` in the log, in `status` (`EFR 40000000`) and on the status page (`C0400820 E 000`). Kicks rise at 100 a
  second throughout.
- **PRU, STEP 4 (the teardown, then the DSP started in DDR) works:** USB gone 0.55 s after OK, STEP 4, 5 and 6 lit
  (too quickly to see one by one) and the unit switched off 2 s later. So the teardown finishes and a local reset
  into DDR runs after it, as STEP 2 did in session 7.
- **PRU, STEP 3 and STEP 5 (the DSP started at the boot ROM) never restart,** with the teardown or without it, POWER
  held or not. Six runs, each needing a power cut. With `status` asked every 0.2 s: the DSP runs normally while the
  PRU waits, and stops within 0.1-0.3 s of the POWER press, when STEP 4 lights. With POWER never pressed, the wait
  ran out after 19 s (not the 30 s estimated: a read takes about 127 ns) and the reset came anyway, with the same
  result. No logo at any point. Windows drops the ports about 63 s after the DSP stops; a listed port is not a
  sign that the unit is running.
- **So POWER was not the cause, and the teardown isn't either.** What differs between the steps that work and the
  ones that don't is the target: Enaga's code in DDR runs after a local reset, the boot ROM doesn't. The ROM's first
  word is a valid branch (`B .S2 0x00700020`, from session M1's read of `00000412`), so the address is right. The
  likely cause, not yet tested: a local reset restarts the CPU but leaves the cache configuration as it was, and
  Enaga makes all of L2 cache (L2CFG 4). The ROM expects L2 as RAM, as after a power-on (L2CFG 0), for its own data
  and stack. The next round would start the DSP at a stub in DDR that puts the cache registers back to their reset
  values and then branches to the ROM, with a control that doesn't, and the PRU lighting an LED at each milestone
  it can see from outside: the stub ran, the ROM turned SPI1 on to read the flash, the bootloader arrived in DDR.
- **Also seen:** the menu said `PRU DID NOT START` at the first switch-on, which by Enaga's record means the PRU app's
  last start, at the end of session 7, didn't reach 2 s of running (decision 2, as designed; why it didn't is not
  recorded).
  `crash_recovery` again left 3 audio overruns, 690 USB-out overruns and 2 USB-in underruns.

### The Apps page lists what authors publish; folders up to 31 characters (2026-12-03)

The user's decision: authors publish apps without anyone at Enaga acting, the download comes from the app's own
repository, and the page says plainly that apps aren't reviewed. So the catalogue of 2026-11-30 (above: entries in
this repository, every app built from source for each release) is replaced:

- **An author's repository** has the topic `enaga-app`, `enaga-app.json` at the top (`tools/enaga_app.py` has the
  format and the checks; one repository may list several apps) and GitHub releases carrying each app as
  `<FOLDER>.ENA`. The SDK's template has the manifest and a workflow that builds with the named release's SDK
  (`tools/release_app.py`) and attaches the packages on a version tag. A thumbnail PNG in the repository is optional
  (256 KiB, 16-1024 pixels a side); without one the page draws the package's icon.
- **The page's job** (`tools/catalogue.py site`, in `site.yml` every six hours, on pushes and after a release)
  searches the topic, reads each repository's latest release (never a pre-release), checks the manifest at its tag,
  each package (header, size, CRC, name as the manifest's) and thumbnail, and copies them into the site: the
  Install and Try it buttons read the package in the browser, which GitHub's release storage doesn't allow from
  another origin. Download links go to the author's release. What fails is left out, with the reason in
  `index.json`'s `skipped`. Removal is a pull request to `catalogue/blocklist.json`. A folder two repositories use
  stays with the older repository; Enaga's own (`enaga-app.json` here: Synth and Sampler, attached to each Enaga
  release by `release.yml`) come first. The job needs no toolchain, cl6x or emulator.
- **Which releases**: the manifest's `enaga` (the SDK it was built with; `release_app.py` refuses another SDK) and
  every later release, among the newest three from 0.4.0, whose `build_app.py` has the package's `ABI_VERSION`.
  That needs the app interface to mean something before 1.0, so `abi.h` now says: the host table only grows at
  its end, and any other change raises `ENAGA_ABI_VERSION`. Between 0.4.0 and 0.5.0 it only grew (`usb_send`,
  `usb_outputs` at the end), so 0 stands.
- **Tests**: `test_catalogue` against a GitHub in memory (what is listed for which releases, the icon for a missing
  thumbnail, another interface, eight kinds of refusal, folder conflicts, Enaga's own first), Enaga's and the
  template's manifests following `VERSION`, and `release_app.py` building packages the checks accept; `test_sdk`
  publishes the copied template with the SDK's own `release_app.py`.
- **Folders up to 31 characters**: the 8 was left from FatFs without long names (on since 2026-11-18). The firmware
  already allowed 31 (`APPS_FOLDER`, 32 bytes; the data folder's 48-byte buffer fits `/ENAGA/DATA/` and 31). Now the
  docs, the manifest check and the Connect page say 31, capitals, digits, `_` and `-`. `test_usb_debug` installs an
  app in a 31-character folder: it runs, `LAST.TXT` records it, and its data folder takes its name.
- **Not done**: older versions of an app for older releases of Enaga (the page reads only the latest release);
  apps with data files still can't install from the browser.

### 0.5.0 (2026-12-03)

Branch `release-0.5.0`: `VERSION` 0.5.0 (with Enaga's and the template's `enaga-app.json`, which the tests hold to
it), the guides' SDK commands and the README's status line. The release notes are now a file reviewed on the branch,
`docs/release-notes/v0.5.0.md`, which `release.yml` publishes when the tag has one (the old fixed text otherwise).
What was tested on a unit and what only on the emulator is in the notes. The toolchain needs nothing by hand: the
release builds it from `tools/build_tic6x_*.sh` and `tools/patches/` (the dp2 patch included), cached by their
hashes. Tagging and pushing are the user's.

### The logo; "users" for the site's other audience (2026-12-03)

The user's choices: a shima enaga in pixel art, in three-quarter view with the face turned to the right, so the
tiny black beak sits inside the white face (side-on, it stuck out past the head and vanished on the black screen).
The black tail has white outer feathers for the same reason. Two drawings: a 32 x 32 one with a 2 x 2 near eye
and the 16 x 16 cut with both eyes one wide and two tall. They live in `tools/logo.py` in the icon.txt alphabet,
which writes the site's header logo and home-page logo (SVG, outlined in grey 3 for the light theme, as drawn for
the dark one), the favicon (`img/icon.png`: renamed from favicon.png, which browsers had cached with the old E) and the README's icon beside its title. Each is shown at a whole multiple of its pixels. The unit doesn't
show the logo yet; the design canvas also has a 16 x 16 wordmark for it (the bird, then ENAGA in 5 x 7 letters).

The site now says "users" for people running Enaga and its apps and "developers" for people writing apps, never
"owners": the "For owners" section is "For users", under `/docs/users/`. The old `/docs/owners/` addresses, live
for a few hours, are not redirected.

### Actions on Node 24; the site's deploy in a job of its own (2026-12-03)

GitHub runs actions written for Node 20 on Node 24 now, with a deprecation warning. Every workflow, the template's
included, moves to the current releases, all on Node 24: checkout v7, setup-node v7, cache v6, upload-pages-artifact
v5, deploy-pages v5. Site's deploy failed twice on a push to main with "No artifacts named github-pages" right
after a successful upload in the same job, while runs started by hand deployed; `site.yml` is now a build job and
a deploy job that needs it, as GitHub's own Pages workflows are.

### The clock gave a tick past the next MIDI clock's (2026-12-03)

`test_clock`'s following-MIDI-clock case counted 193 ticks after 48 clocks (at most 192) once any 239 KB was added
to Enaga's BSS. Not the test: when the tempo matches the clock's exactly, the position creeps up to just under the
next clock's tick (`cap`), and `clock_block` decides with two float calculations. `room = (cap - whole) - frac` is
exact at that size; the tick loop's `d = next_tick - (whole + frac)` adds `frac` to `whole` first (191 + 0.78666:
a float there resolves to about 0.000015), so `d` came out a little small. With `avail` just under `room` the capped
path was skipped, and the rounded `d` was under `avail`, so tick 192 went out before clock 49. Whether a clock
lands on that boundary depends on where it falls against the audio blocks, so interrupt timing (and with it the
memory layout) decided it. The loop now also stops at `cap` when following an outside clock.

### Quick wins from an outside review (2026-12-04)

A review of the code (static reading only) listed tasks; these are the small ones.

- **`memcpy` moves words.** The firmware's (`hal/libc_min.c`) and the app runtime's (`runtime/runtime.cpp`) copied a
  byte at a time. Both now copy aligned words, four a loop pass, when the two addresses are equally aligned, with
  the head and tail by bytes (a misaligned word access rounds the address down on this chip). GCC doesn't use the
  non-aligned load for packed words, so a copy between differently aligned addresses stays byte-wise.
  `no-tree-loop-distribute-patterns` keeps GCC from turning the loops back into a call to `memcpy`.
  `tests/test_memcpy.py` calls both on the emulator for every source and destination offset 0-7 against lengths
  0-40 and longer, checking the bytes around the copy too. 512 aligned bytes: 3,156 cycles before, under 1,000
  now (the test's limit).
- **UART1 receive trigger 8 bytes** instead of 1. The review expected an eighth of the interrupts. It's a third: the
  MCU's 3-byte messages come about 240 us apart, longer than the receiver's character time-out (four character
  times, 86 us), so each message ends in a time-out interrupt. On the emulator, which models the time-out, with
  the panel stream on: 4,194 interrupts a second against 12,582, main-loop passes 4,888 against 12,766, every byte
  and message kept, no overrun. `test_the_panel_stream_takes_one_interrupt_a_message` (test_e1.py). Fewer would
  need reception by EDMA. Run on a unit with EDMA: unit session 17 (below).
- **Compiler notes for developers** in `docs/api.md`: cl6x 8.5.0's `-O3` miscompile of float bit comparisons
  through `memcpy`, and GCC 13.3's internal compiler error at `-O2 -funroll-loops` with the `optimize("O1")`
  attribute as the workaround. The GCC crash reproduces with this toolchain on every run, on an app's source with
  its workaround taken out; no reducer was at hand, so it isn't reported upstream yet.
- **Release notes for app authors** were already covered: each release's notes have a "For app developers" section
  since 0.5.0. Since the review batch, `docs/release-notes/next.md` collects them as changes land, to be renamed to
  the tag at the release.
- **`test_usb_audio.py` in four files.** Its full-speed, high-speed, all-18-channels and outputs classes ran as one
  file, 322 s of the suite's 404 on a fresh worktree, so `tests/run.py` waited on it. Now `test_usb_audio.py`,
  `test_usb_audio_high.py`, `test_usb_audio_all.py` and `test_usb_outputs.py`, the same 42 tests; the subclasses
  import their base as a module so its tests aren't collected twice. The longest is 107 s, and the whole suite 141 s
  on 16 cores. `UsbOutputs` also gets the emulator-and-toolchain skip that sat above another class.

### API decisions before 1.0 (2026-12-04)

An outside review listed four things that are cheap to change now and fixed from 1.0. Decided with the owner:

- **The knob pushes are numbered like `on_encoder`'s knobs**: `ENAGA_KEY_PUSH_A`-`D` = 0-3, `PUSH_VALUE` = 4. The
  panel's switch word has B at bit 0 and A at bit 1; `keys_scan` swaps the two, so every key word in the firmware
  (events, remote keys from the debug port, the menu) uses the new numbers, while the emulator's `key_input` and
  `docs/hardware.md`'s table stay in switch bits. `usb_debug.py`'s and the Connect page's key names follow.
  `ui::ParamPage` and the synth now take knob = key - `PUSH_A`.
- **Limits raised:** 16 open files and 16 streams per app (from 8; FatFs's `FF_FS_LOCK` 24 to 40, the same 8
  spare), 64 keys in an app's `Settings` (from 32), and `wav::Writer` frames up to 128 bytes, 32 channels of 32 bits
  (from 32 bytes). Tests: one more than each limit is refused (`test_lifecycle`, `tests/ui/host.cpp`), and a
  32-channel float file is created while 33 channels is `not_wav` (`tests/apps/writer`).
- **`ENAGA_ABI_VERSION` 1.** The renumbering changes what an already-built app receives, so by `abi.h`'s rule the
  number goes up: apps built for 0.5.0 show `APP ABI MISMATCH` until rebuilt (the users' FAQ says what to do), and
  the Apps page offers only builds with the running release's number.
- **Heavy start-up goes to a background worker** (the review's E7), not a longer `init()` allowance or progress
  reporting: one cooperative worker per app, which also serves long jobs later. Next on the list.
- **The version rule stays as in 0.5.0:** the exact ABI version, and a host table at least as long as the app was
  built for. After 1.0 the table only grows at its end, so newer firmware runs older apps, and an app built newer
  than the firmware is refused.

### The background worker (2026-12-04)

The review's E7, with the owner's choices: `enaga::worker::start(user, job)`, `yield()` and `running()`; a job
winds up for up to 0.5 s when its app stops; it pauses while the menu is open.

- **One job at a time, on its own 256 KiB stack** below the kernel's (`link.ld`: `_worker_stack_top` and
  `_worker_stack_bottom`; the room under both stacks is still asserted). The app's heap is unchanged.
- **Where it runs:** the kernel loop's `idle`, when the app is running, the menu closed and no file work queued,
  becomes a slice of the job (`worker_slice`, kernel stage 9). `worker_yield` returns at once within the 1 ms slice
  and otherwise switches back. So it never runs inside `update`, `draw` or an event, and the app needs no locks.
  Interrupts land on the job's stack as on the kernel's (the 16 KiB gap included), which is why it is as large.
- **The switch** (`worker_switch` in `start.s`) is at a call boundary: A10-A15, B10-B14 and B3 go into a 64-byte
  frame above SP, SP into a save word, and the other side's frame comes back. A new job's first frame returns into
  `entry`, which calls the job and, once it returns, switches back for good.
- **As the app's code:** a slice sets `app_calling`, so a fault in the job drops the app (`exception.c`) and card
  work in it gets the 5 s cap. A job that doesn't yield stops the passes that feed the watchdog: `APP NOT
  RESPONDING` after 1 s, through the usual `apps_fatal`, which restarts the kernel loop on its own stack and so
  abandons the job's. `apps_drop` and `release_app_state` forget the job.
- **Stopping:** `apps_unload` calls `worker_wind_up` before `stop()`, with the app still current (the job may use
  the file service): `yield` returns 0 and slices continue, the watchdog fed between them, until the job returns or
  0.5 s pass. A job that ignores it is dropped, and `stop()` runs as before.
- **Stack overflow:** 16 guard words at the bottom of the job's stack, checked after every slice: `APP WORKER STACK`.
  An overflow runs into the free room under the stacks first, so it is caught before it reaches Enaga's data.
- **Cost:** the CPU no longer sleeps while a job runs. With no job, nothing changes (the `idle` is as before).
- **Tests** (`tests/test_worker.py`, an app made per case): two seconds of work with over 1,000 updates meanwhile,
  no audio overrun and a second start refused; a job that never yields dropped by the watchdog; the wind-up before
  `stop()` and a job that ignores it; the job paused with the menu open; a fault in the job; 320 KiB of stack.
  On a PC, `runtime/host/host.cpp` runs the job to its end inside `start`.

### Sleeping at IDLE (2026-12-04)

The review's E8, unblocked by the emulator's model of the megamodule's power-down (smpltrek-re 892f581).

- **PDCCMD's MEGPD** (`0x01810000`, bit 16) makes the kernel loop's `IDLE` power the megamodule down until the next
  interrupt (SPRUFK5A 9.2.5). `sleep_setup` sets it at the end of start-up. With the tone example the emulator has
  the megamodule asleep 95 % of the time; what that saves in current is for a unit to say (hardware.md step 42).
- **The cycle counter stops meanwhile** (SPRUFE8B 2.9.14.3), and was Enaga's only clock. So time that spans a
  sleep now comes from `wall_cycles`: TIMER64P0's count, the same timer as the 10 ms tick, scaled to CPU cycles
  (16.16, accumulated, so its u32 wraps like the cycle counter's). The timer counts `PRD12 + 1` a period (SPRUH79C
  ch. 29), so PRD12 is now 239,999 (it was 240,000: a tick 10.00004 ms long), and a count lower than the last
  reading has passed the period once. The tick reads `wall_cycles` itself, so no period goes by unread unless
  interrupts are off for over 10 ms. Until `sleep_setup` (which runs after the tick's interrupt is on) `wall_cycles`
  follows the cycle counter. `timer_init` measures the timer's input against the cycle counter over 10 ms (24,000
  kHz on the emulator), so the believed 24 MHz can't skew time; the log's third line says what it measured
  (`CLOCK 24000 KHZ`). If the timer doesn't count, `wall_cycles` is the cycle counter and the megamodule stays on
  (`CLOCK TSC`).
- **TIMER64P0's own count, not another timer** (asked of the emulator agent, smpltrek-re d1941f3): it needs no
  timer Enaga didn't already use, the emulator models it, and it runs from the oscillator (PLL0_AUXCLK), so no PLL
  change moves it. The first version used TIMER64P1 free-running; that would work (stock never arms its watchdog,
  only runs it as a 64-bit counter to trim the codec PLL while USB audio streams), but it is the only timer with a
  watchdog mode. TIMER64P0's 34 half isn't modelled (it would read 0 without an error); TIMER64P3 runs from the
  PLL. The stock hand-over (branch `stock-switch`) already stops TIMER64P0; it should also put PDCCMD back to
  `0x0000FFFF` before the jump.
- **What moved to `wall_cycles`:** `timer_ms`; the clock's timestamps (MIDI clock and SYNC intervals, the SYNC
  pulse, the clock time-out), taken in interrupts that may be the first thing after a sleep; USB audio's frames
  since the last packet or block; USB DRIVE's gap statistics. Waits, loads, the watchdog and the app-call limits
  stay on the cycle counter: they never span a sleep, or measure only running time on purpose.
- **Tests:** `test_the_megamodule_sleeps_and_time_keeps_up` (the megamodule asleep over 30 % of 3 s, `timer_ms`
  within 2 ms of the board's time); with `wall_cycles` on the cycle counter it keeps 45 ms of 3,000. Two tests that
  passed by a hair needed margin, nothing in the firmware: the debug port's hold test (the client's clock leaves
  out time spent in USB transfers, so its last HELLO came up to 1.25 s before the wait ended) and the sampler
  example's quick knob turn (1 ms phases, faster than the main loop samples the encoders, now 3 ms).
- CI's emulator moves to b884200, the first with the model.

### The caches: a staggered heap and the emulator's cache probe (2026-12-04)

The review's E1. An app's reverb cost about 40 points of load on a unit and 4-5 on the emulator: its eight delay
rings were 64 KiB apart (one way of L2), so every write head fell in one four-line set. The emulator's data cache
model (smpltrek-re 35dd995, an observer that charges no cycles) now shows such cases without a unit.

- **The heap staggers blocks of 16 KiB or more** (`runtime/runtime.cpp`): each leaves a free block of 1,920 bytes
  (15 L2 lines, 30 L1D lines) in front of it, which smaller allocations can use; with no room for the gap, first
  fit as before. 34 blocks of 64 KiB in a row start in different L2 sets. Picked over staggering only the DSP
  library's buffers or an explicit helper (the user, 2026-12-04): it covers `new` and `malloc` too and needs no
  change in apps. It can't help rings carved from one block; docs/api.md says how to offset those.
- **The probe is the emulator's model, not cachegrind** (the user, 2026-12-04): the app's real compiled code, heap
  and the chip's own allocation rules (L1D allocates on reads only, which cachegrind doesn't model).
  `tools/emulate.py --cache CYCLE` prints misses per audio frame by function (`build/emulate/cache.txt`);
  `Emulation.cache_start()`, `cache_counts()` and `cache_text()` do it from Python.
- **Enaga's effects**, measured with the synth example: the whole firmware and app at 0.45 L2 misses an audio
  frame (`reverb_chunk` 0.12, `stereo_delay_chunk` 0.13, `audio_isr` 0.13). Reverb's 11 L1D misses a frame are
  stores (L1D doesn't allocate on a write); its L1D load misses are 0.84, about one a ring per new line. Nothing
  needed changing. The docs' budget is 2 L2 misses an audio frame.
- **Tests** (`tests/test_cache.py`, `tests/apps/rings`): eight 64 KiB rings worked on every sample, carved from one
  block, take 16 L2 misses an audio frame; the same from separate `new`s take 0.46 (each ring starts a new line
  every 32 frames), and their start addresses fall in eight different L2 sets. With staggering off the test fails
  (all eight in one set). And the synth example stays under the budget.
- **Not measured:** what a miss costs on the unit (the model counts, it doesn't price), so the budget is a guide,
  not a load figure. A unit reading of the rings app's load, together against apart, would price it.

### Load figures for apps (2026-12-04)

The review's E5: one block's load misleads (it rises in plateaus that follow the steps), so apps built their own
averaging guards. Three host table entries at the end (ABI version unchanged: the table only grows):
`audio_load_average` (smoothed over 256 blocks, 0.34 s, a block counting at most four budgets so a stall can't swamp
it), `audio_load_max(reset)` (the highest since the app started or last reset it: a guard reads and resets it each
update) and `audio_overruns` (since the app started). The bookkeeping is a small function called from the audio
interrupt: inlined there, GCC 13.3 stopped with its C6x `emit_nop_after` internal error. The menu's status page shows
LOAD as average, peak and overruns; the debug port's status has a new last line, `AUDIO_LOAD_AVERAGE` (appended to
`AUDIO_LOAD_PEAK` it broke the unit scripts that read that line as a number). Tested by `tests/test_load.py` with an
app whose callback work is set, tripled, then far over budget for 20 blocks.

### Build tooling: an object cache, subfolders, per-file flags, a loop report (2026-12-04)

The review's E4. Every build compiled every file, and `emulate.py` rebuilt the firmware in each process; an app's
scenario suite compiled it 28 times for 14 scenarios until it wrapped Enaga's tools in its own cache.

- **`tools/objcache.py`**, shared by `build_app.py`, `host_test.py` and `firmware/build.py`: a compile is skipped when
  a key file beside the object matches the whole command, the compiler's identity (path, size, mtime) and a SHA-256
  of every file the compile read, from the compiler's own dependency list (GCC `-MD`, cl6x `--preproc_dependency`
  with `--preproc_with_compile`). Keyed on content, not times, so a checkout or copy that touches files costs
  nothing. A skipped compile leaves the object as it was, so cached builds are byte-identical (tested against a
  build into an empty folder). The firmware: 5.6 s fresh, 0.27 s cached. Its `ENAGA_BUILD` define is in every
  command, so a new commit (or the `+` of a change) recompiles it all; fine for a 5 s build.
- **Subfolders**: sources found recursively, but `build/`, `tests/` (host tests, each its own program) and hidden
  folders; objects named by path (`dsp/filter.cpp` -> `dsp__filter.cpp.o`); the app's folder on the include path.
  `host_test.py` finds them the same way.
- **Per-file flags** in the app's `enaga-app.json` entry, `"build": {"gcc": {...}, "cl6x": {...}}`, by file path or
  `"*"`. The manifest is found in the app's folder or above it, up to a repository's top or Enaga's (Enaga's own
  `enaga-app.json` lists its examples). Unknown file names stop the build. `enaga_app.check_manifest` checks the
  field's shape for the catalogue.
- **`--loops`**: cl6x keeps its assembly (`--keep_asm`) and the report reads its SOFTWARE PIPELINE INFORMATION
  blocks: the loop's line, `ii`, iterations in parallel, or the `Disqualified loop:` reasons.
- **Tests:** `tests/test_build_tools.py` with `tests/apps/subfolders` (a header in a subfolder, a `*.ti.c` with one
  loop cl6x pipelines and one with a call it can't, a per-file `-D`).

### DSP library additions (2026-12-04)

The review's E6, from what an app wrote for itself:

- **Envelope hold** (`ENAGA_ENV_HOLD`, the shape's `hold` in steps, `EnvelopeShape::make` with `hold_s`): full level
  for the hold after the attack peaks. A block with a hold to start or under way is stepped one by one (the hold is
  a short stretch at 1); the branch-free loop is unchanged otherwise. The new enum value goes at the end, so the
  others keep theirs.
- **Sustain 0 ends the envelope**: idle, level 0, where the decay settles within 1e-4 of 0 (also a sustain turned to
  0 while held). Before, it parked in the sustain stage and never reported idle, so voices weren't freed. Outputs
  change only there: the last 1e-4 (-80 dB) of the tail becomes 0.
- **`EnvelopeShape::from_tau`** and **`SvfCoefficients::from_q`**: `make` takes times to 1 % and resonance 0-1, a
  trap for code written from time constants and Q.
- **`Wave::square`**: plain, no PolyBLEP and no DC removed (sub-oscillators, LFO-like uses, chiptune); `sync_add`
  plays it as the pulse. **dt 0 holds the phase**: the selects form computes the PolyBLEP's terms with `inv_dt`
  but picks them only inside the region `t < dt`, empty at 0, so an `inv_dt` of 0 or infinity is harmless (tested for
  every wave).
- **int16 samples**: `enaga_sample.data16` (half the memory of float, for long samples), `Sample::allocate(..., int16)`,
  `wav::Loader::load(..., int16)`. The player has int16 twins of its two inner loops and the edge path; the result
  matches the float twin to 2e-6 (host test, all loop modes, mono and stereo). `ui::Waveform` shows float only.
- **Struct changes** (`enaga_envelope_shape.hold`, `enaga_envelope.held`, `enaga_sample.data16`, each at the end): C++
  code that aggregate-initialises them with the old field count now fails `-Wextra -Werror`
  (`missing-field-initializers`); the bench app was one. The DSP API is provisional until 1.0; the release notes say so.
- **Left for a decision:** a faster `enaga_envelope_render` (the recurrence bounds it) would round differently and
  change every app's output, so it needs a new function or a decision before 1.0; and a player for long files as a
  loaded head followed by a stream, a bigger piece of work than the rest.

### A richer stand-in host for PC tests (2026-12-04)

The review's E14: an app wrote its own fake host for what Enaga's lacked. `runtime/host/host.cpp` now has a card
in memory (files by upper-cased path, the path as given kept for listings, folders as a set, Enaga's write areas
and path rules, `ENAGA_FILES_OPEN` handles, `NAME.TMP` read when `NAME` is missing), asynchronous requests in a queue
the test runs (`run_files`, so a test sees an app between a load's start and its end), failure injection
(`fail_card`, `remove_card`, `starve_streams`) and ticks placed on a frame (`place_tick`). The card stays out until a
test puts one in, so existing tests that expected `ENAGA_FILE_NO_CARD` are unchanged. Streams copy at once rather than
through the app's ring: the ring's timing is Enaga's to test on the emulator. Tested by `tests/test_host_test.py`
(`CARD`: the files API, `wav::Loader` pumped to its end, a list, a recording with its header and its playback, a
starved stream, failures, a cancelled read, a placed tick), plain and under the sanitizers.

### Update notices on the Apps page (2026-12-08)

Roadmap step 5: the Apps page didn't say when an installed app had a newer build. It now asks the unit which apps
are installed and marks each listed one as up to date or as having a newer build, with **Update** in place of
**Install**.

- **What identifies a build:** the package header's payload CRC-32 (`crc32`, at offset 28). It's in every package
  already, the unit reads it from a 64-byte header with no checksumming of its own, and it changes whenever the code
  does. `app_version` was the other candidate, but `build_app.py` sets 1 unless told, and nothing ties it to the
  release tag the catalogue lists. A package rebuilt from the same source by another toolchain gets another CRC and
  reads as newer, which is acceptable for a notice.
- **The debug port's `APPS` (13, protocol 9):** `"<crc> <folder>/<name>"` a message, then an empty one, like STATUS.
  The folders are scanned when the request comes (`apps_scan`, up to 48) and each header read as its line goes
  (`apps_package`), in the main loop, as FILE_INFO does. `usb_debug.py apps` and `DebugClient.apps()` read it.
- **The catalogue** gives each build its `crc32`, read from the package it copies (`tools/catalogue.py`).
- **The page:** on connecting to protocol 9 or later it asks once, compares by folder (without regard to case, as
  FAT does) against the build for the unit's Enaga, notes "Installed on the unit, and up to date" or "a newer build
  is here", says how many have newer builds, and after an Install records the new CRC. Older firmware: no notes.
- **Tests:** `test_usb_debug.py` (`APPS` names TONE3 with its CRC; HELLO says 9), `test_screen_page.py` (the page's
  client parses it), `test_catalogue.py` (the index's `crc32`).

### Refusals that name the app (2026-12-08)

Roadmap step 5. When an app on the card wouldn't start, the menu said the loader's words (`APP ABI MISMATCH`,
`APP CRC ERROR`, `APP INIT FAILED`), which name no app and tell a user nothing to do. `apps.c` now builds the
message from the app's folder, as the menu lists it, and what to do: `NAME NEEDS AN UPDATE` (the package's ABI is
older than Enaga's), `NAME NEEDS NEWER ENAGA` (newer), `REINSTALL NAME` (truncated, a bad header, a CRC that fails,
an entry that fails), `NAME TOO LARGE`, `NAME FAILED TO START` (`init()` returned false), `NAME MISSING`.

- **The folder, not the package's display name:** it's what the menu's list shows, so the user can find the line.
- **Long names run off the screen's 21 characters,** as `NAME DID NOT START` always has; wrapping would push the
  menu's list down for one line of text. Folder names are short in practice.
- **Apps sent from the computer keep the loader's words** (`APP INIT FAILED`, `APP CRC ERROR`): they have no
  folder, and the computer side, which knows which app it sent, shows the refusal itself (the debug port's 7F
  answers are unchanged).
- Tests: `test_menu.py` (`OLD NEEDS AN UPDATE` at boot and when chosen; `NEW NEEDS NEWER ENAGA`, `REINSTALL CUT`) and
  `test_lifecycle.py` (`BAD FAILED TO START`). The users' guide has a table of them (menu page), and the FAQ entry is
  reworded.

### The library widens: EQ, flanger, phaser, tremolo, saturator (2026-12-08)

Roadmap step 3.2's first set, the ones a stock-style effects rack needs most. Each is a cl6x-built block function
(`runtime/dsp/effects.c`) with a C++ class, except the EQ, which is C++ over the existing biquad cascade.

- **`Eq`:** four cookbook biquads a channel as two `enaga_biquad_cascade` calls, the fastest form the library has
  (674 cycles a pair). Its own C function would only have repeated the cascade. A band at 0 dB is very nearly the
  identity (within 5e-5), so a flat EQ costs its cycles but does nothing audible.
- **`Flanger`:** the chorus's chunked form, but feedback needs each chunk's writes to come from reads of earlier
  chunks, so chunks are 16 samples and the delay never falls under 18 samples (0.4 ms at 48 kHz). The reads take
  one sample off the delay, since a read before its sample's write is already a sample old: the impulse test
  caught that the first version came out one sample late (the chorus has the same lag, which nothing depends on).
- **`Phaser`:** first-order all-passes in transposed form, coefficients from tan(pi f / rate) at control points
  every 16 samples, stepped in between. The control points count across calls, and their steps are kept in the
  state, so the output is the same whatever the block size (the tests check blocks of 17 against 64, bit for bit).
  Feedback from the chain's output means each sample must pass every stage before the next sample starts, so the
  loop can't be turned inside out. What helped was taking the branch and the loop over stages out of the sample
  loop: one copy of the sample loop for each stage count, the stages written out by macro, so cl6x pipelines the
  sample loop (8,426 to 5,714 cycles at 4 stages, emulator).
- **`Tremolo`:** one loop; spread 0.5 is the auto-pan, whose channel gains add to 2 - depth at every sample.
  `shape` scales the sine and clamps it, which squares it off with no branch.
- **`Saturator`:** tanh with a bias; makeup scales so full scale stays full scale; a 10 Hz DC blocker takes out what
  the bias shifts. One loop with the blocker's recurrence in it didn't pipeline (10,401 cycles); two passes, the
  curve then the blocker, take 4,091. No oversampling: that would cost a filter pair a channel; the docs say so.
- **Costs (emulator, cl6x):** EQ 2,900, flanger 4,241, phaser 5,714 (4 stages) / 7,674 (8), tremolo 1,422, saturator
  4,091, each stereo a block; in `tests/apps/bench`, so B1 times them on the unit next session.
- **Tests** (`tests/dsp/host.cpp`, `new_effects`): the EQ's response against its biquads' product at five
  frequencies; the saturator's level, symmetry, DC and dry mix; the tremolo's crest, trough, auto-pan sum and
  square shape; the phaser's all-pass level, a notch where two stages meet, bounded at full feedback; the flanger's
  impulse and echo; every effect the same in blocks of 17 and 64 and in place.

### The library's second set: auto-wah, tape, pitch shifter, multiband, stretch player, FFT (2026-12-11)

The rest of roadmap step 3.2, all block functions built by cl6x with C++ classes, tested in `tests/dsp/host.cpp`
(`effects_2`) for what each should do, for the same output in blocks of 17 and 64, and in place.

- **`AutoWah`:** a peak follower on the louder channel and a TPT state-variable filter. The cutoff is set at
  control points every 16 samples, counted across calls as the phaser's, and held between them; the envelope
  moves little in 16 samples and the held coefficients pipeline. The band-pass is scaled by k so it peaks at 0 dB
  at any q: a wah's resonance shouldn't make it louder. 3,583 cycles, stereo.
- **`Tape`:** tanh (level kept as the saturator's), then a line read before it is written at a delay wandering by
  two sines (wow 0.6 Hz, flutter 6.3 Hz), a one-pole high cut and white hiss. Sines rather than random wander keep
  it simple and the depth exact (the test measures 20 cents from the zero crossings). The first version put the
  sines and the curve in one loop, which cl6x couldn't schedule (11,066 cycles); split, 6,499. The hiss takes one
  random draw a sample, its two halves swapped for the right channel.
- **`PitchShifter`:** the classic two taps half a window apart on one delay line, sliding at 1 - ratio a sample,
  crossfaded with sin² and cos² so each is silent where it jumps. The tap's position is a 32-bit phase, so it wraps
  without a branch. Good for live sound; not formant-preserving, and it smears transients as any of its kind.
- **`MultibandCompressor`:** fourth-order Linkwitz-Riley crossovers as pairs of Butterworth biquads, through the
  cascade function. An LR4 low-pass and high-pass sum to the second-order all-pass at their frequency, so the low
  band goes through that all-pass at the upper crossover and all three bands line up: at ratio 1 the sum is flat
  within 1 % (tested at six frequencies). Three compressors are most of its 18,111 cycles.
- **`StretchPlayer`:** WSOLA over two `enaga_sample_player`s as grains, so every sample format, the interpolation
  and the loop come from the player. A grain starts every half grain; its start may move ±192 frames to where 64
  points (every second frame, channels summed) best match what the other grain is reading then (normalised
  cross-correlation). The first grain starts half-way through its window at full gain, so playing starts at once.
  The search's region is filled with the format chosen outside the loops, and the dot product keeps four sums so
  the adds overlap: a grain's block went from 66,484 to 32,500 cycles. That block is still 6.6 %; spreading the
  search over the blocks before it would flatten it, if an app needs that.
- **`Fft`:** a real FFT as a complex one of half the size, then split. Radix 2, its tables (twiddles and the
  bit-reversed order) on the heap. Two things got it from 38,567 to 20,831 cycles at 1024 points: each stage loops
  over the twiddles or over the groups, whichever is longer, and the split loop walks k up and size / 2 - k down
  with two restrict pointers, which cl6x then pipelines (it couldn't schedule the indexed form). The butterflies
  are bound by loads and stores (ii 5); 64-bit loads would need cl6x-only code, which the library hasn't had.
- **Costs** (emulator, cl6x, a block): auto-wah 3,583, tape 6,499, pitch shifter 4,661, multiband 18,111, FFT 5,373
  (256 points) and 20,831 (1024), stretch 5,076 (32,500 in a grain's block). In `tests/apps/bench` for B1 on the unit.

### A streamed long-file player: `wav::StreamPlayer` (2026-12-08)

Roadmap step 3.1's second half. The benchmark's stock-sized app streamed its 44.1 kHz file through two
`Resampler`s, 51,778 cycles a block of its 239,005 at 10 x 4: the resampler is a load-time design (128 taps an
output). Apps needed a player for long files that converts the rate cheaply.

- **The conversion is `SamplePlayer`'s,** run on a sliding window of the file: the cl6x-built 4-point cubic, the
  same frame for frame (the PC test checks it bit for bit against `SamplePlayer` over the whole file, at six rates).
  A window of `64 x max_rate + 8` frames holds a step's taps; each step reads from the ring what the next 64
  outputs need, renders, and drops the frames behind the position but one (the history tap). The player's
  `enaga_sample` points at the window and its `frames`/`end` are set to what the window holds each step, so
  `player_run`'s fast path covers every frame. A new C function would have duplicated that code; the struct's
  fields are public and documented, so the C++ class drives them.
- **The frames a step may play** are those whose taps the window holds (positions below `have - 2`, and below the
  file's end once it's in), counted with a double division: the C674x has double hardware, and a 64-bit integer
  division is a library call.
- **A dry ring waits rather than skips:** the step plays what the window holds and the rest of the block is
  silent. Inserting silence into the window would have shifted the file; skipping would lose it. So a slow card
  shows as a gap, and `underruns()` counts blocks cut short.
- **Started from the main context:** `ready()` arms the player once the stream is full. Audio reads before then
  would count underruns and stutter. Main-context calls that change the window (`seek`, `close`) clear `armed_`
  first, behind a signal fence: the audio interrupt can preempt the main context but not the reverse, so once the
  store is done no render touches the window.
- **The header is read in the background** (`File::read`, like `Loader`), so `open` costs the main loop nothing; a
  file of more than two channels plays its first two, split frames from the ring wait in a carry as in `Writer`.
- **Cost:** 3,500 cycles a block for 16-bit stereo 44.1 kHz to 48 kHz (`tests/apps/player`, emulator, 7 at once):
  the interpolation, the format conversion and the ramp, with the C++ glue small. B4 gets three runs through it for
  the unit's figure (8 players; with 4 recordings; with the callback at 80 %); its files gained a 44.1 kHz WAV
  header in their first 44 bytes, so their size and the raw runs are unchanged.
- **Tests:** `tests/test_stream_player.py`: on a PC (`tests/host/stream_player.cpp`: exact at its own rate, the
  same as `SamplePlayer` at six rates, a dry ring, seek, the end, mono, four channels, errors, closed while
  opening), plain and under the sanitizers; on the emulator (`tests/apps/player`: a 24-bit file through a 16 KiB
  ring checked sample for sample, its 6-byte frames split by the ring; seven converted files timed; a seek).

### USB outputs in the stand-in host (2026-12-08)

An app developer asked to test a Multitrack app's Outs on a PC; the stand-in host answered `usb_outputs` 0 and
dropped every send. `set_usb_outputs(n)` sets what `usb_outputs` answers, and while it is above 0 the sends are
kept as `usb_audio_send` keeps them: Out 1-8 only, the block's first send to an Out sets it, later ones add.

- **Blocks:** adding up only within a block means the host has to know where a block ends, which it can't see: the
  test calls the app's code, not Enaga's interrupt. `end_usb_block(frames)` ends one, and `render()` calls it after
  each block, so tests through `render()` need nothing more. Inferring the end (from `clock_ticks`, or a second send
  to the same Out) would have been wrong for apps that don't read the clock or send twice on purpose.
- **Each ended block adds `frames` frames to every Out,** silence where nothing was sent, a short send padded and a
  long one cut. So every Out has the same length and lines up with `render()`'s output frame for frame, as on the
  computer, where the 18 channels arrive together.
- **Not clipped,** unlike Enaga, so a test can measure what would clip, as with `render()`'s output.
- `usb_sent(out)` includes the block under way, so a test that calls `audio()` once can look without ending it.

Tested by `tests/test_host_test.py` (`USB`), plain and under the sanitizers.

### Input timed in audio blocks on the emulator (2026-12-04)

The review's E9: an app's two builds rendered the same music shifted in time, chased as a miscompile, because
scripted inputs were timed in cycles. Measured with `tests/apps/blocktime` and a copy whose `audio()` takes 150,000
cycles more: a press at a fixed cycle reached the light build two blocks after the heavy one.

- **Why:** the keys are sampled every 6 ms (`KEYS_SAMPLE_MS`, as the original firmware), at the first main-loop pass
  6 ms after the last sample; passes follow interrupts, so the sampling phase drifts with how long the audio
  interrupt runs. Stopping at the audio interrupt (the review's suggestion) isn't enough on its own: the press still
  waits for the next sample, up to 4.5 blocks.
- **`Emulation.key_at_block` / `turn_at_block`** (and `--key KEY@bN`, `--turn E:D@bN`): run to the entry of the
  interrupt that computes block N - 1 (`run_to_block`, one entry at a time, since a coarse run can end inside a
  heavy interrupt), set the input, and have the pass after that interrupt take it: for a key, `keys.c`'s
  `sampled_ms` moved 6 ms back (and for a release `open_once` set from `debounced`, as a second open sample would);
  for a knob, the detents added to `encoder_count`. Test harness only: it writes those firmware variables, and the
  test fails if they are renamed. The first try, injecting just after the interrupt ended, was a block late two
  times in three: the main loop's pass starts as the interrupt returns and polls the keys first.
- **`delivered_block`** in each input's record, from watching `last_keys` / `encoder_last` in 2,000-cycle steps: the
  block the app got it for. A pass under way when the interrupt comes (a frame drawn every 50 ms) delivers it a
  block later, as on the unit; the record says so.
- **Tests** (`tests/test_block_input.py`): presses at three blocks reach both builds in the asked block and the two
  render the same 20,000 samples from the first sound on; a turn; the command line, and its refusal to mix cycles
  and blocks.

### A PC sampler on the unit (2026-12-04)

The review's E12: profiles came only from the emulator, which charges nothing for a cache miss. `firmware/kernel/profile.c`:
TIMER64P3 (unused, and modelled like TIMER64P2) interrupts on CPU interrupt 5 (event 86, T64P3_TINTALL, mapped at
`irq_init`) and records IRP into 8,192 words until full. CPU interrupt 5 is let into the app's audio callback with the
other nesting ones, so the app's audio code is sampled where it runs; Enaga's own handlers run with interrupts off,
so their time shows at the address they return to. The default interval, 1,013 us, is no multiple of the audio block,
so the samples drift through it. The debug port's `0E PROFILE` (protocol 8) starts, stops and reports it (running,
count, the buffer's address, capacity, interval); the samples come back through PEEK, which already allows DDR, so no
bulk command was needed. `usb_debug.py profile` maps them to functions from the ELFs given (its own ELF reader, so
the SDK needs no nm), C++ names through c++filt when one is at hand. Tests (`tests/test_usb_debug.py`, `Profile`):
an app spinning a third of each block shows 20-45 % of its samples in its `audio()`, the rest mostly `kernel_loop`;
the interval holds to 2 % against emulated time; a full buffer stops the sampler. On a unit: unit session 17 (below).

### SPI0 switched off (2026-12-04)

The review's E13, its SPI0 part (the USB part was dropped: the stock firmware also starts USB0 at boot). The
bootloader reads the NOR flash through SPI0 and leaves PSC0 module 4 on (the emulator's bootloader run); Enaga never
uses the flash, so `main` puts the module in Disable (clock gated, state kept: `psc_disable`, beside `psc_enable`)
right after `device_detect`. The saving is small and unmeasured. `test_the_flash_controller_is_switched_off` starts
from the module on, as the bootloader leaves it. **For the stock hand-over** (branch `stock-switch`): stock may count
on the bootloader having left SPI0 on (it writes its settings block there), so the hand-over should enable PSC0
module 4 again before the jump, beside putting PDCCMD back.

### UART1 by EDMA (2026-12-04)

The review's E3, step 2, now that the emulator models the UARTs' EDMA events (smpltrek-re d8175ff; CI pinned at
d1941f3). From `uart1_irq_start` on, UART1's receive event (EDMA3_0 event 12, FCR DMAMODE1 at trigger 1) moves each
byte into an 8 KiB ring through PaRAM set 12, relinked from set 68 (audio has 0, 1 and 64-67) so it goes round; no
completion interrupt. `uart1_poll` reads up to the channel's destination address after `cache_inv` over the new
bytes; the ring was written back and invalidated at the start so no dirty line from the BSS zeroing can land on the
EDMA's bytes. The FIFO is drained and DMA mode set straight after, inside one character time (21.5 us), so the first
level rise is the event's (the model, like the manual's 30.2.9, raises it on a rise to the trigger only).

- **On the emulator, with the panel stream on, over 1 s of the tone example:** interrupts 850 against 5,044 on main
  (UART1's 4,194 gone; what is left is the audio block's 750 and the tick's 100), main-loop passes 850 against
  4,871, and the megamodule asleep 95 % against 91 %. Every byte and message kept, no overrun
  (`test_the_panel_stream_comes_by_edma`). Pads now reach the app at the next audio block's pass: within 1.33 ms.
- **A fallback, for the unit:** if bytes wait in the FIFO while the ring stands still for 5 ms, the event is switched
  off, the receive interrupt at trigger 8 takes over, and the log says `UART1 DMA FAILED`
  (`test_the_panel_stream_falls_back_to_the_interrupt`, which switches the event off under it; a few bytes are lost
  in the 5 ms). The 5 ms is timed with `wall_cycles`: the first version used the cycle counter, which stops while
  the CPU sleeps, and with the UART's interrupts gone it sleeps nearly all the time, so it never fired.
- **Limits:** a main loop held up for more than the ring's 650 ms loses the oldest bytes unseen (the parser
  resynchronises at the next status byte; the interrupt's ring held 80 ms). Untried on a unit: hardware.md step 44.

### Data files with an app (2026-12-04)

The review's E11 and the user's own request: the Apps page installed `APP.ENA` alone, so an app with a sample pack
or starter projects packed them into its binary. Decisions (the user, 2026-12-04): the files are **release assets**
the manifest lists, and on an update **only missing files are written**, so a user's edited copy is never replaced.

- **`enaga-app.json`**: `"files": [{"path", "asset", "source"?}]`, the path inside `/ENAGA/DATA/<folder>/` (plain
  ASCII, FAT-safe parts, no `.`/`..`, the whole card path under 200 characters), the asset a release asset's name.
  With `source`, a file in the repository, `release_app.py` copies it to `dist/` and the template's workflow
  attaches all of `dist/`. Limits chosen here (not asked): 64 files, 16 MiB each, 32 MiB an app, to keep the Pages
  site well inside its 1 GB.
- **The catalogue job** downloads each asset, checks the sizes, copies it to `builds/data/<FOLDER>/<sha256[:16]>`
  and lists `{path, file, size, sha256}` under the app's `files`, as it does packages (GitHub's download servers
  don't serve the browser from another site).
- **The debug port, protocol 8**: `FILE_INFO`, `FILE_BEGIN` (size, CRC-32, path), `FILE_DATA` (256 bytes at a time,
  as `APP_DATA`), `FILE_END` (`firmware/kernel/card_files.c`). Only under `/ENAGA/DATA/<folder>/` with a package-name
  folder; written to `/ENAGA/RECEIVE.NEW` (never a name beside the file, which may be someone's) and renamed to
  `<path>` once the size and CRC match, the old one aside as `/ENAGA/RECEIVE.OLD` until then, so a transfer cut
  short leaves no half file. `FILE_BEGIN` stops the running app first (status `RECEIVING FILES`), since the files are its
  own. `usb_debug.py push`, `Client.file_info`/`send_file`; `debug_port.js` `fileInfo`/`sendFile`.
- **The Apps page**, on Install: for each listed file, `FILE_INFO`; if it isn't there, fetch the copy, check its
  SHA-256, send it; then the app as before. Try it writes no files. The list shows "With N data files (size)".
- **Speed:** a round trip per 256 bytes, about 100 KB/s like app sending; an 8 MB pack takes over a minute. Batching
  several chunks per answer would be the next step if packs grow.
- **Tests:** `test_usb_debug.DataFiles` (a file in several chunks, replaced, empty; every path outside the data folder
  refused; a wrong CRC leaves nothing; the app stopped), `test_screen_page` (the page client sends one), and
  `test_catalogue` (the manifest's checks; files copied; a missing asset and an oversized app skipped).

### The logo on the splash and the Enaga menu (2026-12-04)

The user asked for Enaga's logo on the start-up splash and in the Enaga menu's top bar. `tools/logo.py` now also
writes `firmware/include/logo.h`, the same art as the site's (white, uncropped of nothing but its margin), and
`gfx_art` draws it. The splash: the large bird (31 x 26) centred at y 14, ENAGA and the version under it, the
start-up stages from y 70 as before. The menu: a third size drawn for it, TINY (11 x 9), in the 9-pixel title bar at
the top left, ENAGA and the version beside it and the rule from there to the right edge; everything else stays where
it was. The small bird (15 x 14) reached into the line below; of three 8- and 9-pixel drafts the user picked the one
that keeps the tail and the branch. Also: the profiler's test got its own app folder
(`tests/apps/profile_spin`), since `test_block_input` builds `blocktime_heavy` at the same moment in the parallel
suite and one of them read the ELF mid-link.

### The enaga command (2026-12-04)

The user found the tools hard to tell apart (23 scripts in `tools/`, some for app developers, some for work on Enaga).
`./enaga` (a Python launcher; `python enaga` on Windows) and `tools/enaga_cli.py`: one command, decisions the user
made: for both audiences, a script at the top rather than a pip install, and the scripts kept (CI, tests and habits use
them) with the docs moving to `enaga`.

- Each command runs one script with the rest of the arguments (`enaga build --help` is build_app.py's help), so
  nothing is duplicated. `enaga` alone lists them in three groups, making apps, a unit on USB, working on Enaga, with
  the script each runs. The SDK (`make_sdk.py` ships `enaga`, mode 755, and `enaga_cli.py`) lists the first two;
  the repository is told apart by `firmware/` and `tests/run.py`.
- Its own: `new` (the template copied, `enaga-app.json`'s folder and name from the new folder's), `doctor` (the
  compilers, python-rtmidi, and in the repository the emulator and Node, each with what it is for), `send`/`install`
  (an app folder is built first; the install folder defaults to the app's name).
- `enaga test`: an app folder given, or the current folder an app, runs its PC tests (host_test.py); otherwise in
  the repository the suite (tests/run.py, with its file-name filters). The first version ran the suite from inside
  an app folder in the repository; caught trying it.
- Docs: README, getting-started (the SDK on PATH, `enaga doctor`, `new`, `build`, `install`), api.md and usb-debug.md
  use it. The site's developer guides wait for the release: they describe the 0.5.0 SDK, which has no `enaga`
  (noted in docs/release-notes/next.md).
- Tests: `tests/test_cli.py` (the list, each command's script, `test`'s choice, new + build) and `test_sdk.py`
  (the SDK's own copy: executable, app commands only, new + build from the extracted SDK).
### The stock firmware from the menu (2026-12-03)

STOCK FIRMWARE, a line in the Enaga menu on a SmplTrek, starts the original firmware and brings Enaga back when it
is switched off, with no power cycle: the PRU experiment's STEP 15 (branch `pru-experiment`) made into a feature
(`firmware/kernel/stock.c`; the PRU interpreter in `firmware/pru/`, assembled by `tools/pru_asm.py`). The user's
decisions: a menu line, not an app or a start-up chord; the app stops when its page opens; any number of update
files in `/STOCK` on the card, chosen from a list; Lofi-12 XT and CyDrums firmware as well as SmplTrek's (the same
board), official or palette-swapped; the settings that Lofi-12 XT and CyDrums save in the SmplTrek's settings block
documented, not warned about on the unit; each firmware checked on the emulator by starting, using and leaving it.

- **The page** lists the `.bin` files in `/STOCK` by the version in each one's header, named from Enaga's table
  (`known` in stock.c; the 13 versions of the three devices are all different, so a palette-swapped file, whose
  family word says SmplTrek, is still named for what it is). A version not in the table is listed dim with NO; a
  file that isn't an update, by its name. OK on a known one reads only its SYSTEM part (SmplTrek's files before
  3.0 carry 25 MB of content first) and checks it: its CRC with any of the three devices' seeds, its sections
  between the read buffer and the stub, and the CRC-32 of its sections the table's for that version (a palette
  swap changes only the family word and the two CRC fields). Then the bootloader copy's code is summed against
  BOOT 1.0.17's, and the page says to hold POWER. Each listed file and each problem is logged.
- **The bootloader copy:** an app's memory covers the bootloader's place in DDR (0xC7000000), so Enaga copies its
  loaded sections into its own BSS at start-up (239 KB), only when the entry's first word is BOOT 1.0.17's (one
  read, so start-up isn't slowed elsewhere). The full sum waits for the page.
- **Where the way back goes:** the stub and the bootloader stash moved from 0xC1700000 (free in 3.2.174) to
  0xC3000000. Each of the 13 firmwares under smpltrek-re's `firmware/` was run on its emulator with everything
  outside its sections marked: only five leave 0xC1700000 alone, and 0xC2DBD000-0xC3400000 is free in all of
  them (Lofi-12 XT and CyDrums load at 0xC24-0xC2D million and use 0xC3400000 or 0xC3C00000 up). None writes the
  shared RAM, where the PRU's script is, and all let go of the power hold 2.02-2.08 s into POWER, as 3.2.174 does.
- **The hand-over** is STEP 15's (Hako's teardown, PINMUX8's power nibbles, the interrupt selectors), with the PRU's
  script built and started at the end, just before the jump: 3 s, then the power hold watched; on its drop with
  POWER held, the keeper on, the DSP held, STEP 14's light teardown, the release at the stub. No LEDs or watch, as
  in the experiment; after 20 s the PRU stops the keeper, so a return that fails doesn't keep the unit on, and
  Enaga stops it as it starts and logs BACK FROM STOCK FIRMWARE.
- **Tests** (`tests/test_stock.py`): StockPage, with made-up update files (the line only on a SmplTrek, the app
  stopped, the list, each problem); StockRoundTrip, local only (BOOT 1.0.17's dump and Sonicware's files): all 13
  official files and two palette-swapped ones through the menu, started, keys pressed (CyDrums with its card
  content: without it, BLANK MEDIA), switched off, Enaga back, nothing written at the stub or in the PRU's script.
  It needs an emulator change (smpltrek-re's reserved-low policy can't be ended mid-run, and Enaga's backstop
  unmasks an exception after the firmware has handed back); until then it skips and says why. With the change,
  on a scratch copy: all 15 pass. Sound isn't checked: with no project loaded these firmwares play silence from a
  clean start too.
- `test_clock` failed with the 239 KB copy in the BSS: a real clock bug the layout exposed (fixed on main, b09c831).
- **Not yet:** a unit (session 17 is staged with the PRU app, not this). The users' page: website/docs/users/stock.md.

### stock-switch rebased onto main (2026-12-04)

For the bundled unit session 17. Rebased onto main at 55a24d2 (one conflict in `main`: `stock_boot` and the new
`psc_disable` of SPI0, both kept). The hand-over now also puts back what main added since: `profile_stop()`
(TIMER64P3), PDCCMD to `0x0000FFFF` (idle sleep), and SPI0's power module on (Enaga switches it off; stock saves its
settings to the flash and may expect the bootloader's state). UART1's EDMA event is cleared with the other events
(EECR), and stock sets UART1 up itself. `test_stock` passes on the rebased branch.

### Unit session 17 (2026-12-05)

Build `4f060a6` (branch `session-17`: the stock switch and the emulator's readings, `firmware/kernel/readings.c`).
Findings in the session's folder; the readings went to the emulator agent.

- **UART1 by EDMA (step 44):** no `UART1 DMA FAILED`, the panel's interrupt count stayed 0 through a minute of pads,
  pads and velocity as before. `uart1_overruns` read 1 and stayed 1: the FIFO overflows at every boot while
  start-up mounts the card, before anyone reads it (main.c's comment said as much). `uart1_irq_start` now zeroes
  the count after its first drain, so it counts only losses once Enaga listens.
- **Sleep and timers (step 42):** the timer input is 24.00005 MHz against the codec's clock over 60 s, the tick is
  PRD12 + 1, TIM12 runs through the sleep and TSCL stops and carries on (6.9 % of the CPU clock awake with TONE
  silent). Waking costs about 1.8 us at the tick. `UPTIME_MS` kept to the computer's clock within 2 ms in 60 s.
- **The profiler (step 43):** 4,942 and 8,192 samples, the sound clean. Most samples were in `kernel_loop`, the
  main loop asleep; the synth's DSP library functions came out as `$C$L80` and the like. Two fixes in
  `usb_debug.py`: the TI compiler's local labels (`$C$...`, typed FUNC) are left out, and its functions with no
  size (the library's static `reverb_chunk`) run to the next symbol; and a label after the kernel loop's IDLE,
  `kernel_idle`, lets the table say `(idle)`. Its samples include Enaga's interrupt handlers that woke the loop,
  which run with interrupts off (docs/usb-debug.md "Profile"). The emulator returns from an interrupt in the
  sleep to `kernel_idle` (`test_usb_debug.py` Profile: more than 30 % `(idle)`); the unit is still to show it.
- **Cache costs:** L1D hit 5 cycles, L2 18, DDR 143, a dirty eviction 201, a store miss 187. The rings app: `rings_together`
  36 % of samples against `rings_apart` 3 %, load 40 %.
- **A read of a switched-off module** (UART2) costs what a read of a running one does, from the DSP and a PRU.
- **USB off:** USB0VBUSSENSE follows the cable with the module gated; GP3[7] read 0 throughout, on wall power
  (never batteries), as "high = batteries" predicts. No meter, so no currents.
- **STOCK FIRMWARE:** SmplTrek 3.2.174 there and back twice in a row, then Enaga's own power-off. The first attempt's
  return failed because POWER was let go when the screen went dark (the page says to hold until the logo).
  Lofi-12 XT 1.5.205 crashes at once in its start-up (PC 0, from its copy-table routine), on both attempts; holding
  POWER on Enaga's crash screen brought Enaga back. Sent to the emulator agent.
- `PRU DID NOT START` on the boot menu after every power-on from the first stock round: most likely the boot record
  (`/ENAGA/LAST.TXT`) has named the PRU experiment's app as starting since the first boot after flashing (session
  16 left that app as the one to start), because it failed on this build or an app sent over USB replaced it
  within 2 s. Apps sent over USB don't write the record, so only an app chosen from the menu clears it. Not a
  fault of the stock switch; the menu opened with F1 in part F shows no boot notice, which is why it appeared
  only after a power-on.

### The caches as the bootloader left them, for stock (2026-12-05)

Unit session 17: SmplTrek 3.2.174 went there and back twice; Lofi-12 XT 1.5.205 crashed at once in its start-up,
twice (PC 0, B3 `0xC2CC2248`, Enaga's own crash page). The emulator agent traced it: the start-up's copy table
(TI's auto-init) writes a record to L1D RAM at `0x11F00000` before stock sets its own cache sizes, and Enaga handed
over with L1D all cache. The store lands in the cache's own storage, over the set holding Lofi's handler table
(`0xC2DBC5FC`), and the next call goes to 0. SmplTrek 3.2.174's record comes later and misses its table's set,
so it survives by luck; all thirteen firmwares have such a record. What the chip does with that store isn't
documented; the emulator (smpltrek-re `session-17-readings`) now stops on it, and stopped every firmware's round
trip until this change.

- `start.s` keeps MAR 128 too, beside L2CFG, L1PCFG, L1DCFG and MAR 192-199 (`cache_at_entry`, now 12 words).
- `stock_start`, after its global write-back and invalidates: L2CFG, L1PCFG and L1DCFG to those values (L2 all
  RAM, L1D half RAM, as the log's `CACHE 043 8F` shows), then MAR 192-199 and 128. L2 is clean before it becomes
  RAM; an L1 size change writes back and invalidates that cache itself.
- `test_stock`'s round trip of all 15 files passes on the stricter emulator; a failure there now shows the
  emulator's reason instead of a `KeyError`.
- To try on a unit: Lofi-12 XT 1.5.205, then SmplTrek 3.2.174 again.

### Unit session 18: every product's firmware there and back (2026-12-05)

Build `dc059b4`, wall power. SmplTrek 3.2.174, Lofi-12 XT 1.5.205 (twice), CyDrums 2.0.97 beta (twice) and 1.1.84,
then SmplTrek 3.2.174 again: all went and came back one after another with no power cycle, each return with `BACK
FROM STOCK FIRMWARE`, `CRASH -` and a clean TONE check; then Enaga's own power-off. The cache fix holds: Lofi-12 XT
started both times. Enaga was back 4.5 to 7.8 s after the second POWER hold (25 s once, when Lofi-12 XT was still
creating its first project). Lofi-12 XT showed a format notice once (CLR) and made a `Lofi-12XT` folder on the card;
CyDrums found its card content and played. Whether Lofi-12 XT or CyDrums changed SmplTrek's saved settings wasn't
inspected (nothing showed on SmplTrek's screen). The users' page now says it has run on a unit.

The boot notice explained: the apps on that card were built before ENAGA_ABI_VERSION 1, so the PRU app failed to
load at the first boot after flashing (`APP ABI MISMATCH`) and left its record at STARTING. Choosing TONE from the
menu (installed under the folder UNITTEST by a unit script) rewrote the record, the load was refused again, and the
notice became `UNITTEST DID NOT START`. A refused load leaves STARTING, so the next boot blames the app as if it had
crashed in init, instead of trying it and showing why.

### A refused app is not a start-up failure (2026-12-05)

Unit session 18: the card's apps predated ENAGA_ABI_VERSION 1, each load was refused (`APP ABI MISMATCH`), and the
boot record stayed at STARTING, so every boot blamed the app (`PRU DID NOT START`, later `UNITTEST DID NOT START`) as
if it had failed in init(). `load_path` now tells a refusal before any of the app's code runs (no file, a short or
foreign header, the wrong ABI, a short read) from a failure in its CRC, constructors or init(); a refusal records
REFUSED, which the next boot tries again, and the menu says why. `test_menu.py`
`test_an_app_refused_at_load_is_tried_again_and_says_why`.

### A faster envelope render (2026-12-06)

The review's E6 left a faster `enaga_envelope_render` for a decision, since it rounds differently and changes every
app's output; the user's decision: measure it, and replace the old one if it is better. Each step of the old one
waited for the one before (a subtract, a multiply and an add, about 16 to 19 cycles a sample under cl6x).

- **How:** a one-pole segment has a closed form: k steps of `l += c * (target - l)` take l to `l - p[k-1] * d`, with
  `d = l - target` and `p[k-1] = 1 - (1 - c)^k`. `envelope_chunks` works the block eight steps at a time, carrying
  only d (`d -= p[7] * d` a chunk), in a loop with no exit that cl6x pipelines; a second loop counts the chunks
  whose last level hasn't reached the stage's end (a segment heads straight for its target, so they come first).
  The chunk where the stage ends, and a block's last n % 8 steps, go to the old per-sample loop, so the stages
  change where `step`'s do. p comes from `p += c * (1 - p)` and `1 - p` is never formed: a first try carried
  `d *= q` with `q = 1 - p` in float and lost precision for slow envelopes (4.7e-5 off the exact curve on a
  two-second attack against `step`'s 8.7e-6).
- **Speed** (`tools/bench.py`, 64 samples, cl6x / GCC alone): attack 1,239 / 2,385 cycles to 324 / 342, decay
  1,239 / 1,943 to 331 / 358, release 1,037 / 1,036 to 336 / 336. Held sustain unchanged (116). The bench gained
  `envelope_decay` and `envelope_release`, and its initialisers the field `held` (it had not built since the hold).
- **Accuracy** against a recurrence in double (the scratch check, c from 0.1 to 1e-6, up to two million steps):
  render is as close as `step` or closer everywhere but a 30-second attack (c 1e-6: 2.7e-3 against 1.0e-3, both a
  matter of float levels moving 1e-6 a step). Decays are much closer: `step` stalls where an increment is under
  half a float step (3e-3 short of the sustain at c 1e-5), render does not (1e-4). Render and `step` differ by
  2.4e-6 at most in the host tests.
- **Tests:** `tests/dsp/host.cpp` compares render with step within 1e-5 (was bit for bit), and a new check holds a
  two-second attack and release to the exact curve within 4e-6 (`step` is 8.7e-6 and 4.6e-6 off). Two block sizes
  no longer give bit-identical output (a block starts its chunks from the stored level); the release notes say so.

### 0.6.0 (2026-12-06)

Branch `release-0.6.0`, as 0.5.0's: `VERSION` 0.6.0 with Enaga's and the template's `enaga-app.json`, the version in
getting-started, make_sdk, package_toolchain, release_app and the publishing guide, the README's status line and
usb-debug.md's sample line (protocol 8). `docs/release-notes/next.md` became `v0.6.0.md`, unwrapped to one line a
paragraph (GitHub shows a release's line breaks), with its opening, the users' part (STOCK FIRMWARE, the ABI 1
rebuild, a refused app's message, the idle sleep, data files), what was tested on a unit (sessions 17 and 18) and
the known issues carried over; a new `next.md`. The site's developer guides now use `enaga` (`new`, `build`,
`send`, `install`, `test`, `release --check`, `unit ...`; `./enaga panel` and `emulate` in the repository), and the
debug port's page lists `push` and `profile`. hardware.md steps 42-44 are marked done (session 17).

### Unit session 19: the 0.6.0 build, and two fixes (2026-12-07)

The release build (`23dbde7`) on a unit, hardware.md step 45: `unit_test.py` 7 of 7 scripts (95 checks); the synth
script's notes clean by ear, the first unit run of the eight-step envelope render; STATUS `LOAD 98 249 3` (the 3
overruns are crash_recovery's, as in session 7); SmplTrek 3.2.174 there and back, Enaga again 4.5 s after the
second hold. The brief's "outdated TONE" was `\ENAGA\APPS\UNITTEST` (display name TONE), which `send_apps` had just
reinstalled, so it ran; OUTS, still from before ABI 1, was refused, and the next boot said `APP ABI MISMATCH`
(session 18's fix, seen on a unit).

Two findings, fixed in `apps_unload`:
- **`app_name` was never cleared** when an app stopped, so after a refused load `status` said `APP TONE` with
  `APP_STATUS APP ABI MISMATCH`, and the STATUS page named it too. A drop (a crash) doesn't go through
  `apps_unload`, so the crash page still names the app that failed.
- **`<folder> DID NOT START` for an app that didn't fail.** `send_apps` installs and runs UNITTEST, and the next
  script sends an app from RAM within a second; UNITTEST was unloaded before `APPS_SETTLED_MS`, its record stayed
  STARTING, and every boot after blamed it (the notice sessions 17 to 19 saw). An app stopped cleanly before
  settling (`stop()` returned: a switch, a RAM app, USB DRIVE, STOCK FIRMWARE, a power-off) is now recorded
  RUNNING; one that hangs or crashes before settling is dropped without `apps_unload` and stays STARTING. Tests:
  test_menu `test_a_refused_app_leaves_no_app_named`, test_usb_debug
  `test_a_card_app_replaced_before_it_settled_is_not_blamed`, both failing before the fix.


### A roadmap after 0.6.0, and a capacity benchmark plan (2026-12-07)

Asked whether developers have what they need for apps as good as the stock firmware, and whether Enaga gets all it
can from the hardware: not yet. `docs/roadmap.md` sets out where things stand, six gaps (DSP headroom, card
throughput, unused chip blocks, unchecked hardware, product services, stability for users) and six steps, the
first being to measure; `docs/benchmark-plan.md` drafts that measurement (B1-B7: the library on a unit, voices, a
stock-like full workload, card streams, services, memory and DMA, and the stock engine's own cycles from
smpltrek-re's emulator, a request to the emulator agent). Items marked (decision) wait for the project owner.

### Capacity benchmark: first results on the emulator (2026-12-07)

`tests/apps/capacity` and `tools/capacity.py` (benchmark B3): the stock engine's block rebuilt from the library,
each part timed. With the library as shipped (cl6x), 10 tracks of 4 voices with 30 EQ biquads, chorus, reverb,
compressor, limiter, a resampled file and recording take 199,847 cycles, 40 % of the block's core work; voices are
about 2,065 cycles each. With GCC alone the same is 113 % and the larger sizes get the app dropped. Found on the
way: an in-place biquad is 2.8 times slower than out of place under cl6x (`bench.py` now has `biquad_in_place`),
and the resampler costs more as the stand-in feeds it than `bench.py` suggests. Tables and readings in
docs/benchmark-plan.md, "Results so far". The bench app replays its figures from `update()` for a unit, whose
log keeps only 32 lines; `bench.py` skips those lines.

### Filters in place, as fast as out of place (2026-12-07)

From the benchmark: cl6x versions a loop over plain pointers, and runs the slow version when `out == in`, which
the API allows for the biquad, its cascade, the one-pole, the DC blocker and the SVF cascade (up to 4.6 times
slower). Each now runs a `restrict` loop, and in place copies a chunk of up to 64 samples to the stack first
(`IN_PLACE` in `runtime/dsp/filter.c`), so in place costs out of place plus about 100 cycles. Same arithmetic, so
the output is bit for bit as before; tests/dsp/host.cpp `in_place()` checks in place against out of place past
the chunk. Figures in docs/benchmark-plan.md.

### The benchmark's unit session, staged (2026-12-07)

`tests/apps/cardcap` (B4: 16 files of 6 MB written to the app's own folder, then 13 runs of playback and recording
streams, three log lines each), `tests/apps/memcost` (B6: pointer chases for L1D, L2 and DDR misses, a dirty
writeback, store misses, memcpy, and TSCL against audio blocks over 5 s with MEGPD set and 5 s clear, PDCCMD put
back after and in `stop()`), the capacity app's lines cut to the log's 39 characters and its start at 4 x 4 (fits
with GCC alone), the bench app's B1 replay, and the scripts in `tests/unit/benchmark`. The dry run on the emulator
found two script faults: a size change that raised tracks before lowering voices passed through 16 x 12 and got
the app dropped (the lowering knob now turns first), and CAPACG dropped at its old 10 x 4 start. hardware.md step
46. The B4 app takes `SMALL.TXT` in its folder (1 s files, 2 s runs) for an emulator check.

### Unit session 20: the capacity benchmark on a unit (2026-12-07)

All four scripts ran (`~/smpltrek-debug/session-20`); no crash, no reboot. The stock-sized workload takes 48 % of
the block on the unit (1.33 times the emulator's figure), 10 x 12 90 %; GCC alone 79 % at 4 x 4. Four findings to
act on, in docs/benchmark-plan.md "Results on a unit": recordings at once lose frames far below the card's speed
(likely the 8 KiB drain round-robin), USB audio IN underran 12 times in 30 s of recording at 70 % load, the
resampler is 10 % of the processor for one file, and cold `memcpy` runs at 4.3 cycles a byte. B6's L1D-miss test
didn't evict its chain (to redo). TSCL stops during the megamodule's sleep (23.4 % awake with MEMCOST), for
smpltrek-re. docs/api.md's stream paragraphs now give the measured figures: 16 playback streams, two recordings
for now (the old text said eight). Also seen: STATUS's `APP` keeps a dropped app's name (the crash page wants it),
so b3_workload now checks `APP_STATUS`; `/ENAGA/DATA/APP` existed (a synth sent from RAM had saved there: every
app sent from RAM shares that folder).

### Recordings in bigger, sector-aligned pieces (2026-12-07)

Session 20's B4: four recordings at once lost most of their frames at 1,150 KiB/s in all, where one file written
64 KiB at a time ran at 2,450. The file service drained each recording 8 KiB a step (`FILES_CHUNK`), and a WAV
recording's file starts with the header's 44 bytes, so every piece began mid-sector: FatFs wrote the partial
sector apart, a single-sector write (CMD24) per piece, besides the multi-block write. Now a recording's step takes
up to `FILES_WRITE_CHUNK` (32 KiB, one cluster on a unit's 4 GB card) or a quarter of the ring, trimmed to end on a
sector boundary, so after the first piece FatFs writes whole sectors only. Playback keeps 8 KiB steps (16 streams
had no underruns). On the emulator test_streams' recording took 71 single-sector writes, from 120 (the rest are
FAT and directory sectors on its small card, now an assertion); the card-stream app's runs 243 from 1,225. A step
can now hold the main loop for about 13 ms of card time instead of 3. Whether it is enough is for a unit: the
card-stream app has three more runs (4 24-bit with 8 playing, 8 16-bit alone and with 8 playing). Also the B6 app:
its L1D-miss chase fixed (session 20's read its own chain into L1D first), and overlapped loads from L2 and DDR and
sustained stores that hit L2, which smpltrek-re's reply asked for.

### USB recording gaps under load: not reproduced, instrumented (2026-12-07)

Session 20's E: 12 IN underruns in 30 s of recording with the workload at 70 %. On the emulator the same workload
at 72 % with Main or Multitrack streaming at high speed for 6 s had none, and a model of `load_in`'s controller in
Python (drift of 0 to ±300 ppm, the block written 100 or 950 us after its start, jitter) had none in 60 s: with
`frames_since` the controller's level stays put, and a packet can only find too few frames if a block reaches the
ring about a block period late. So the cause is on the unit's side of what the emulator models. STATUS gains
`USB_AUDIO_IN_DEBUG`: blocks `usb_audio_write` skipped, packets `load_in` starved, the longest wait between two
blocks in microseconds (1,345 on the emulator at 72 %), and at the last starved packet its stream, frames
available, level, smoothed level and frames since the block. Session 21 records Main and Multitrack with the
workload at 10 x 8 and reads it.

smpltrek-re's reply to session 20 (`reply/NOTE-2026-12-07-session-20-reply.md`): the unit-to-emulator gap fits to
within 1.3 % at every size with a fitted 5.5 cycles for each store that misses L1D and hits L2 (and 0.5 for every
store); the reverb's 3.0 ratio is that cost (1,127 such stores a block). The memory app now measures that store by
burst (16, 256, 1,024 lines) and redoes the L1D-miss chase in their layout (three lines 16 KiB apart per set).
Session 20's store miss is 160.9 cycles, not 16.1 as first written.

### Unit session 21: the recording fix works (2026-12-07)

Build `1c22868`. Every B4 run that lost frames in session 20 lost none; 8 playing with 4 24-bit recordings and 8
16-bit recordings alone also lost none; 8 playing with 8 recording underran and lost a third of the recordings'
frames. B3 within 0.8 % of session 20; B6's L1D miss 18.0 cycles, overlapped L2 loads 8.1, a store hitting L2 6.3
(smpltrek-re's fitted 5.5), DDR misses don't overlap (153 each, dependent or not). docs/api.md gives the new
limits. test_usb_drive's OUT-packet bound was one short: a write's data stage can also arrive before its receive is
armed and count twice; the USB IN counters' code moved the timing enough to show it.

### smpltrek-re's reply to session 21; a program-cache reading for later (2026-12-07)

`reply/NOTE-2026-12-07-session-21-reply.md`: session 21's store (6.3 on the unit, 1.0 on the emulator) gives a
measured 5.3 cycles for a store that misses L1D and hits L2, now in `cache_report.UNIT_COSTS` with the L2 load miss
at 147. At the measured costs the emulator reads CAPACITY 4.7 to 6.2 % below the unit (it was 11 to 19 %); a
fitted 0.5 cycles a store closes the rest, whose source isn't known. Their candidate is the program cache, which
the emulator doesn't model, so the memory app gains `code_compact` and `code_large`: 4,096 dependent steps as a
short loop and as 48 KiB of straight-line code (L1P is 32 KiB), 5.0 cycles a step each on the emulator. It runs
in the next session that has room; session 22 was already under way.

### Unit session 22: the USB gaps aren't Enaga's underruns (2026-12-07)

Build `497c6b3`, CAPACITY with Windows recording (`~/smpltrek-debug/session-22`):

| Stretch | Underruns, starved and skipped counters | Gaps in the recording |
|---|---|---|
| 10 x 8 (70 %), Main | still | none |
| 10 x 8, Multitrack | still | 6 of 35 samples |
| 10 x 12 (90 %, 7 audio overruns), Multitrack | 6 starved | 304 gaps of 49 or 56 samples; the recording 15,360 frames longer than 30 s, about the gaps' zeros |
| 4 x 4 (30 %), Multitrack | still | 63 runs of exactly 7 zeros |

The longest wait between blocks stayed 2,015 us. So most gaps happen without Enaga's ring running dry; silence is
added, not put in place of sound; and the lengths are 7 or multiples of 7 (35, 49, 56). 7 frames is the long
packet the level control sends at high speed. Two candidates:
- **The long packet:** the computer may drop or zero 7-frame packets. Runs of them come when the ring catches up
  after a stall.
- **A late packet:** a packet may be loaded too late for its token. The core flags that as UNDRN, but a packet
  loaded on the transmit interrupt clears the flag (`tx_csrl = TXRDY`) before the SOF counts it as late, so LATE
  can't see it.

STATUS gains `USB_AUDIO_IN_SIZES`: per stream the packets one frame short, nominal and one long, runs of two or
more long ones and the longest, and the UNDRN flags the transmit interrupt's load found (`MISSED`). If the long
packets' count matches the 7-zero runs, the first candidate holds; if `MISSED` moves with the gaps, the second.

B6: stores that miss L1D and hit L2 cost 4.5 cycles in bursts of 16 and 5.9 in bursts of 256 or 1,024 (1.5 for a
store hitting L1D; on the emulator 2.3, 1.4 and 1.3), so short bursts are cheaper. The L1D-miss chase in
smpltrek-re's layout reads 18.0, as session 21's.

### Unit session 23: the USB gaps are late packets; the cause (2026-12-07)

Build `fa056d3`. `USB_AUDIO_IN_SIZES MISSED` matched the recordings' gaps one for one:

| Stretch | Gaps | MISSED |
|---|---|---|
| 30 % load, Multitrack | 183 | 183 |
| 30 % load, Main | 114 | 114 |
| 70 % load, Multitrack | 203 | 199 |
| 90 % load, Multitrack | 185 | 184 |
| 90 % load, Main | 107 | 108 |

The long packets didn't: there were 6 to 52 times as many.
- **What a gap is:** microframes with no packet, about 1 at 30 % load, 5 at 70 % and 7 at 90 %. The computer puts
  7 frames of silence in each, and the ring catches up afterwards with long packets. So the recordings grow
  longer than real time.
- **How often:** about six a second at every load, so not every block.
- **The cause:** TinyUSB's critical sections (its event queue in `tud_task`, `dcd_edpt_xfer` and the rest)
  disable "the USB interrupt" by masking the core's sources at the wrapper (`INTMSKCLRR`). When the audio interrupt
  came inside one, the whole app callback ran with USB masked at the source. The callback's nesting (`irq_nest_begin`
  with `IRQ_USB0`) couldn't help, and the IN FIFO ran dry for as long as the callback lasted.
- **The fix:** in `musb_enaga.h`, `musb_dcd_int_disable` also turns GIE off and `musb_dcd_int_enable` restores it.
  Nested disables keep the outer's GIE; one in a handler leaves GIE off. An audio interrupt then waits the few
  microseconds of the critical section instead of landing in it. `MISSED` stays in STATUS, so the next session can
  confirm the gaps are gone.

The emulator didn't show the gaps: its host makes no MIDI traffic, so TinyUSB rarely sits in a critical section.
Driving the debug port through it to make some was too slow to reach the condition.

Session 23's B6: `code_large` (48 KiB of straight-line code, more than L1P) 5.0 cycles a step, the emulator's
figure; `code_compact` 5.9. So sequential code shows no program-cache cost, and L1P isn't the 5 to 6 % of
CAPACITY the emulator's cache estimate leaves (smpltrek-re's reply to session 22). Their write-buffer model (about
7 entries draining one store every 6 cycles) fits the store bursts but not the workload, so the flat 5.3 a store
stands.

smpltrek-re's reply to session 23 (`reply/NOTE-2026-12-07-session-23-reply.md`): agreed, the program cache costs
sequential code nothing. `code_compact` is GCC's loop unrolled four times (32 steps a pass, 128 passes); the
unit's extra 0.8 cycles a step is either once a call (its 13 fetch packets cold after `code_large`) or about 23 a
pass (a branch target mid fetch packet). The memory app gains `code_compact_warm` (the second of two calls),
`code_compact_1k` (1,024 steps), and `branch_packed` / `branch_spread`: 4,096 steps as 512 calls of 64 eight-step
functions, packed within 8 KB or each on its own 1 KiB over 64 KiB (twice L1P). On the emulator: 5.1, 5.2, 7.5
and 7.5 cycles a step. For the next session with room.

### Unit session 24: the USB gaps are gone; calls past L1P cost (2026-12-07)

Build `1b5b26b`. Session 23's five recording stretches again, with the same app, sizes and order:

| Stretch | Gaps: session 23 | Gaps: session 24 | MISSED: session 23 | MISSED: session 24 |
|---|---|---|---|---|
| 30 % load, Multitrack | 183 | 0 | 183 | 0 |
| 30 % load, Main | 114 | 0 | 114 | 0 |
| 70 % load, Multitrack | 209 | 0 | 199 | 0 |
| 90 % load, Multitrack | 192 | 0 | 184 | 0 |
| 90 % load, Main | 109 | 0 | 108 | 0 |

- No long packet, run or underrun in any stretch; the only odd packets were 5 short ones. The recordings are now
  30 s long or one callback short, no longer longer than real time.
- `unit_test.py`: 7 of 7, 95 checks, synth clean.
- During those scripts, Main counted 1 `MISSED`, 2 underruns and 162 long packets, with `GAP_US` at 105 ms. That
  fits the crash script's hang with interrupts off, which the watchdog ends; nothing can be sent then.
- USB DRIVE read `\CyDrums` (263 files, 88.7 MB) at 6.1 MiB/s. Windows wrote each file's access date as it read it
  (hardware.md, "Mass storage").

B6 (benchmark-plan.md, "Session 24"): `code_compact` read 5.1 cycles a step, as did its warm and short runs, the
emulator's figure, so session 23's 5.9 didn't repeat. Calls to 64 functions spread over 64 KiB (twice L1P) read 10.4
against 7.5 packed, about 23 cycles a call, 6 a fetch packet. **So the program cache does cost branching code that
doesn't fit L1P,** unlike what session 23's sequential reading suggested. The emulator doesn't model it yet.


smpltrek-re's reply to session 24 (`reply/NOTE-2026-12-07-session-24-reply.md`): their cache model now has L1P. The
cost goes with the misses out of sequence, those a sequential fetch wouldn't have had coming: about 23 cycles each.
The packed functions miss L1P as often and cost nothing. CAPACITY makes about 55 such misses a block, about 1,250
cycles, so the emulator's estimate goes from 5-6 % below the unit to 4.2-4.9 %. Stock's heavy load makes 430 a block
and its code pushes data out of L2: its estimate goes from 72 % of the block to 75 %, or about 78 % if a code fetch
that misses L2 costs a data miss's 147. The memory app gains `call_packed2` / `call_spread2` / `call_packed8` /
`call_spread8` (functions of 2 and 8 fetch packets, cycles a call: a cost a call reads the same for both) and
`call_l2_hit` / `call_l2_miss` (16 copies of one function made at run time, 4 KiB or 64 KiB apart: code from DDR).
On the emulator: 35.3, 35.3, 115.3, 115.3, 60.3 and 60.3. Staged as unit session 25 (no flashing).

### Unit session 25: calls into uncached code (2026-12-07)

Build `1b5b26b`, no flash; the unit had been restarted since session 24. Memory app only (benchmark-plan.md,
"Session 25"). Calls into code L1P doesn't hold cost 16.4, 23.2 and 23.2 cycles above the emulator at 2, 4 and 8
fetch packets: a cost a call, as smpltrek-re's rule has it. Code L2 doesn't hold costs 334 cycles a call, about 311
beyond L1P's: twice a data miss. `call_packed8` reads 6 cycles a call above the emulator although its code fits L1P,
which may be a cost to long runs of sequential misses. Note to smpltrek-re: `NOTE-2026-12-07-session-25.md`, with a
check before charging 311 to each of stock's 192 L2-missing code fetches a block.

smpltrek-re's reply to session 25 (`reply/NOTE-2026-12-07-session-25-reply.md`): agreed, one charge a miss out of
sequence (23; the 2-packet functions read 16.4), and a code fetch out of sequence that misses L2 is now charged 311
more. Its model counts exactly one of each a call in `call_l2_miss`. CAPACITY makes 0.5 to 7 of those a block and now
reads 3.7 to 4.7 % below the unit at `UNIT_COSTS`. Stock's heavy load has 88 such misses a block (104 more in sequence,
not charged): its estimate is 77.7 % of its 128-frame block (80.4 % fitted), and fits the block either way.
`call_packed8`'s 6 cycles a call isn't in the model's counts; a warm reading (no `code_large` before it) would tell
whether it's the cache.

### Roadmap step 1 closed; decisions on steps 2 and 3 (2026-12-07)

docs/api.md gains "What fits in a block": unit figures for each library block function (cl6x, and the same loop by
GCC), per-sample calls in a GCC loop, the stock-sized workload at each size and by part, the card and USB costs, and
code layout for L1P under "The caches". roadmap.md records step 1 done with the limits ranked.

The user's decisions: the app interface freezes (1.0) after step 3's card and library work, card first; cl6x stays
optional, with GCC's cost stated plainly; no compatibility shims for older ABIs before 1.0 (revisited after it).

### The Try page: apps in the browser, without a unit (2026-12-09)

The user's decision: the stand-in host compiled to WebAssembly goes on the site as a Try page, before Apps and Connect
in the header. It offers every app on the Apps page, and each app there links to it.

- **The module** (`runtime/host/web.cpp`, `tools/web.py`): the app's sources, the DSP library, the stand-in host and
  the firmware's text drawing, by Emscripten. A 128-frame call of an AudioWorklet runs two of Enaga's blocks, each with
  a main-loop pass after it, so it needs no shared memory and none of the headers GitHub Pages can't send. `test_web`
  holds it to g++'s build of the same sources, bit for bit. Against the emulated unit: the tone example is exact, the
  synth about -65 dB apart, growing slowly (the g++ build differs the same way; the cause wasn't found).
- **Other people's apps** are published as C6000 packages, so their source has to be compiled: `tools/web.py
  --published`, after `catalogue.py` in `site.yml`, takes each listed app's repository at its release's tag. So the
  2026-12-03 rule that the job builds nothing no longer holds, though authors still do nothing and nobody approves
  anything. The compiling is a job of its own with read access only and no credentials kept in the checkout; it runs
  nothing of a repository but the finished module, inside WebAssembly (`tools/web_check.mjs`: five seconds of sound,
  nothing pressed), and passes on only `-D` flags. Each app has a time limit, and one that fails stays on the
  Apps page without its link (`web_skipped` in `index.json`). In the page a module can reach only what `engine.mjs`
  gives it: a log, MIDI out (dropped) and stopping.
- **Results are kept** between runs (`build/web/modules`, in GitHub's cache), failures too, by a key of the app's
  release, package, data files and recipe, Enaga's sources and tools, and Emscripten's version. So the six-hourly run
  compiles only new releases. A failed download isn't kept.
- **An app whose source isn't one folder** can't be guessed: STRATA's script merges `core`, `dsp` and `app`.
  `catalogue/web.json` names such folders. A manifest field would let authors say it themselves, but the released
  SDKs' `release_app.py` refuses fields it doesn't know, so that waits for a release.
- **The page** (`website/static/try/`) uses the Connect page's panel. `?app=FOLDER` picks an app; coming from the Apps
  page it starts by itself where the browser allows sound already, else on Start.
- **Not there**: audio input, MIDI, USB outputs, the load (a PC is many times faster), saved files between visits. A
  worker job runs to its end at once, so a long one interrupts the sound.
- **Frames**: the app draws every 50 ms, as on a unit, but the browser runs audio in batches, so some arrive 25 or
  76 ms apart.

### The emulator's compiled code in Enaga's tools and tests (2026-12-09)

`Emulation` (`tools/emulate.py`) now has the emulator compile hot guest code (its `blocks.py`), as `panel.py` already did
through `stock_ui.py`. On by default; `ENAGA_COMPILED=0` or `compiled=False` turns it off, and the argument wins over the
environment, so a test can ask for either.
- **When:** the first round at 40,000,000 cycles, then each time the total has doubled, for code entered 2,000 times or
  more, so short runs don't pay for the compiler. Checked after each slice of `run()` and each step of `run_to_block()`.
- **If the host can't compile:** one notice, and the process doesn't try again; the runs stay correct, interpreted.
- **`tests/run.py`** gives each file one host compiler at a time (`SMPLTREK_BLOCK_JOBS=1`).

**Measured** (16 cores, smpltrek-re `21ed35b`):

| Run | Off | On, empty cache | On, filled cache |
|---|---:|---:|---:|
| `tools/capacity.py`, all sizes | 79 s | 66 s | 18 s |
| `./enaga test` | 238 s | 238 s | 223 s |

`capacity.py --json` is byte-identical in all three. The suite gains little here: its longest file,
`test_sdk`, sets the total and took 206 to 231 s in all three. `tests/test_compiled.py` plays the synth both ways and compares the CPU's state, the audio, the log, the screen
and the inputs' blocks.

### The SD card by EDMA, and at high speed (roadmap step 3.1, E15; 2026-12-07)

**Why EDMA:** the CPU copied the card's FIFO in the main loop, 64 bytes at each DRRDY or DXRDY. While the app's audio
callback runs, the main loop doesn't, so the FIFO sits full (or empty) and the card's clock stops: an app that takes
80 % of each block left the card a fifth of its time. With EDMA the data keeps moving during the callback; the main
loop only starts each command and waits for it. Benchmark B4 gains four runs with the callback spinning to 80 % of
the block to show it.

**What changed (`hal/mmcsd.c`):**
- Reads and writes by EDMA in the stock firmware's sequence (hardware.md, "SD card"): PaRAM 16 and 17, 64 bytes an
  event, DMATRIG on the command, completion by DATDNE and the channel's polled TCC.
- Reads straight into buffers that start on a 128-byte line; other multi-sector reads through a 16 KiB aligned
  buffer and a copy (an app's stream rings come from its heap, 8-byte aligned). Writes straight from any word-aligned
  buffer after a write-back.
- High speed: CMD6 (0x80FFFFF1), and if group 1 switched, the clock to 46.5 MHz (CLKRT 1), kept only if the card's
  first 32 sectors read the same twice. An error at 46.5 MHz makes the next initialisation (the remount that follows
  a failure) stay at 23.25 MHz.
- EDMA that doesn't finish within 10 ms of DATDNE turns itself off for good (STATUS `SD_BUS ... DMA 0`).
- STATUS gains `SD_BUS KHZ <clock> HIGH_SPEED <0/1> DMA <0/1> DMA_READ <sectors> DMA_WRITTEN <sectors>`; the log
  says `SD 23 MHZ` once if the card stays at default speed.
- The speed check reads only 8 sectors twice: it runs at start-up, before interrupts are on, and 32 sectors twice
  delayed the first audio blocks enough for the emulator to count an overrun (test_usb_audio's heavy callback).

**On the emulator:** its MMCSD model raises the EDMA events and takes CMD6, and refuses a clock above the card's
mode; every card test passes, and test_streams checks the data went by EDMA at 46.5 MHz. Its card has no access or
programming time, so the speeds are the unit's to give (unit session 26).

**Risk on the unit:** the stock firmware's own writes go this way, so the sequence is known to suit the controller.
Unit session 2 found that a write the controller refuses leaves the card silent until it is taken out; if that
happens, the card is taken out and put back, and the previous build flashed.

### The card layout stays as it is (roadmap step 5; 2026-12-08)

**Decided (the user):** no new convention. An app keeps its own files, projects included, in `/ENAGA/DATA/<NAME>`;
`/SAMPLES` and `/RECORD` stay the folders apps share; the write rule doesn't change. Enaga doesn't read or share the
stock firmware's folders: a user who wants a sample in Enaga copies it into `/SAMPLES`. This keeps Enaga apart from
the stock firmware's files and keeps the rule simple.

### App help is a link on the Apps page (roadmap step 5; 2026-12-08)

**Decided (the user):** an optional `documentation` field in an app's manifest (`enaga-app.json`), an `https://`
link of up to 300 characters, which the catalogue copies and the Apps page shows on the app's card. No help in the
package and nothing in Enaga's menu: an app that needs to explain itself on the unit does it on its own screens.
`tools/enaga_app.py` refuses other schemes, spaces and hosts without a dot, so a manifest can't put a `javascript:`
link on the page.

### The SD card's EDMA failed on the unit; the CPU takes over (2026-12-09)

Build `d0f12bf`, flashed before session 26: USB DRIVE at about 1 KB/s with `CARD ERRORS`. STATUS had `DMA_READ 0`, 308 of
617 reads failed (-4, MMCST0 1410, 500 ms each), and nothing written since start-up. EDMA had not completed one
transfer; the 309 good reads were single sectors, by the CPU. `SD 23 MHZ` followed from it: the speed check read by EDMA.

- **Two faults.** EDMA failed (the likely cause is in hardware.md, "SD card": an event a CPU read left latched; not
  confirmed). And the fallback covered only a transfer whose data was done but whose EDMA wasn't, so this kind was
  tried again for ever.
- **Not the bootloader's settings:** the same image through the real bootloader on the emulator moves data by EDMA.
- **Why the tests passed:** the emulator raises the card's events only for a command with DMATRIG, so a CPU read leaves
  none behind.
- **Now:** ER cleared before each transfer; EDMA checked against the CPU's bytes at start-up; any EDMA fault handed to
  the CPU, the clock not blamed for it; the registers kept for STATUS.
- **Test:** `tests/test_sd_dma.py` blocks the channel (its queue's transfer controller has no power), which gives the
  unit's symptoms with the old driver, for reads and for writes.

### Unit session 26: the card by EDMA works (2026-12-09 to 10)

Build `4219aff` against `1b5b26b` (before EDMA). `SD_BUS KHZ 46500 HIGH_SPEED 1 DMA 1` all session, `SD_DMA_FAULT` nine
zeros, no card error in 9 hours, every copied file identical. Clearing ER is the only change to how a transfer is set
up since `d0f12bf`, which supports the stale-event explanation; ER itself was never read while it failed.

| B4 run | Underruns before | after | Frames lost before | after |
|---|---:|---:|---:|---:|
| 8 playing, 8 recording 16-bit | 20,650 | 0 | 1,113,688 | 0 |
| 8 `StreamPlayer`, 4 recording 24-bit | 10,474 | 0 | 199,942 | 0 |
| callback at 80 %: 8 playing | 34,246 | 0 | 0 | 0 |
| callback at 80 %: 16 playing | 148,090 | 95,417 | 0 | 0 |
| callback at 80 %: 8 playing, 2 recording 16-bit | 38,363 | 43,552 | 1,717,782 | 342,230 |
| callback at 80 %: 8 playing, 4 recording 24-bit | 41,092 | 52,520 | 3,663,474 | 2,522,559 |
| callback at 80 %: 8 `StreamPlayer`, 2 recording | 111,387 | 53,215 | 660,694 | 419,147 |

The other 16 runs were clean on both builds.

- **USB DRIVE:** 24.6 MB read in 4.04 s (from 4.21), written in 10.9 s (from 14.3). The card's share of a read fell
  from 3.7 s to 2.3 s, but USB and the computer set the read's time.
- **Still short with a heavy callback.** Not measured why. Likely: the main loop starts each card command, waits for it
  and copies the data on, and at 80 % it runs only between callbacks, so each 8 KiB read (`FILES_CHUNK`) spends most
  of its time waiting for the main loop. Bigger reads for big rings would be the first thing to try. No run was made
  between an idle callback and 80 %, so where it starts isn't known.
- **`StreamPlayer`:** 8 of them load 7.7 % of the block, about 0.8 % each, reading included.
- **New effects (B1, cl6x):** within 1 % of the emulator, except the flanger (5,217 against 4,241) and the saturator
  (4,285 against 4,091). api.md's table has the unit's figures.
- **`call_packed8_warm`** 1,157, as `call_packed8` (1,158): the 6 cycles a call over the emulator aren't a cold start.
- **The 4 audio overruns** in STATUS came with the crash script's deliberate crash and hang (3, 4 and 15 in earlier
  sessions).
- **B4 never kept its files:** it wrote whole 64 KiB chunks past the size it then looked for. Fixed.
- 7 of 7 scripts passed, the synth sounded clean, and `apps` listed every app.

### Playback reads ending on sectors, and bigger (2026-12-10)

Session 26 left streams short with a heavy callback. DMA moves the data during the callback, but the main loop still
starts, awaits and stops each card command, in the gaps between callbacks: the number of commands matters, not only
their bytes.

- **A WAV file took two commands a piece.** Its samples start 44 bytes in, so each 8 KiB read ended inside a sector, and
  FatFs read that sector apart (CMD17, by the CPU). Recordings were cured of this on 2026-12-07. B4 missed it: its streams
  began at the file's start. So session 26's "8 play at 80 %" isn't shown for WAV files.
- **Now** a playback read takes up to 32 KiB (`FILES_READ_CHUNK`; at most a quarter of the ring) and ends where a chunk of
  the file does, which keeps the following reads within one cluster, or else on a sector. A stream is ready when its
  ring has no room for another piece, since it no longer fills to the last byte.
- **Counted on the emulator,** 8 streams from byte 44 for 2 s, 16 KiB clusters: 772 read commands before, 454 with ends on
  sectors, 264 with the bigger reads too.
- **Costs:** a 32 KiB read holds the main loop for longer (about 3 ms of card time against 1), so controls, the screen and
  `update` wait longer; other streams wait longer for their turn; the aligned buffer grows to 32 KiB. FatFs never
  reads past a cluster in one command, so a card with 4 KiB clusters gains only the first part.
- **Not done:** avoiding the copy from the aligned buffer (a WAV's 44 bytes put its data off the cache lines), and FatFs's
  fast seek, which would save the FAT sector read at each new cluster when many files play.

**On the unit (session 27, 2026-12-11),** one build with the old reads, the sector ends alone, and both, 18 runs each
(`tests/apps/cardload`):

| Stereo WAV files, 256 KiB rings | Old: underruns | Sector ends | Both (kept) |
|---|---:|---:|---:|
| 8 playing, 8 recording 16-bit, light callback | 3,471 | 0 | 0 |
| 50 %: 16 playing; 8 playing with 2 recording 16-bit | 0 | 0 | 0 |
| 50 %: 8 playing, 4 recording 24-bit | 36,411 | 28,251 | 11,718 |
| 65 %: 16 playing | 16,995 | 23,757 | 18,388 |
| 65 %: 8 playing with 2 recording 16-bit | 0 | 0 | 0 |
| 80 %: 8 playing | 0 | 0 | 0 |
| 80 %: 16 playing | 86,296 | 96,086 | 52,128 |
| 80 %: 8 playing, 2 recording 16-bit | 38,780 | 46,808 | 15,019 |

- **Kept: both.** About half the underruns in five of the six runs that had any, streams ready a sixth sooner, and recordings beside
  full playback clean again. It moves no other run from failing to clean.
- **The recordings' lost frames** didn't improve with it where playback fails too: 2.3 million against 1.9 at 65 % with 4
  24-bit recordings, 0.26 against 0.30 at 80 % with 2.
- **`update` waits longer:** 14 to 19 ms at most against 6 to 10, playing under load. With recordings all three ways have gaps of
  140 to 230 ms.
- **The card's share is the limit:** at 80 % about 2.2 MB/s reaches the rings (1.8 before), of some 10 MB/s with an idle callback.
- **Decided beforehand (the user): stop here.** A card driver that runs from interrupts only if a real app needs it.
- Three runs had one peak near 91 % at a 50 % setting. Not explained; no overrun.

### The emulator's reply on session 26 (2026-12-10)

- **The EDMA failure is explained.** With the card controller raising its events without DMATRIG, as SPRUH79C says, the
  emulator fails `d0f12bf` as the unit did and runs `4219aff`. CI's emulator moves to 3271f48, which has it.
- **Costs from sessions 20 to 25 were too high:** Windows had USB audio open, and its interrupts fell in every long
  measurement. Corrected: a load that misses L2 138 cycles (was 147); a call into code L1P lacks 17 (23); the same
  missing L2 too, 297 more (311). Time with USB audio closed from now on.
- **The saturator's and compressor's extra cycles** on the unit are L1D bank conflicts, which the emulator can now count
  (`bank_conflicts`). Two buffers read together 4 bytes apart modulo 32 would avoid them: up to 194 cycles a block for the
  saturator. Not worth a change now.

### The app interface's last basics: input gain, renaming, drawing, the frame rate (2026-12-11)

Four things most apps want, added before the interface is frozen for 1.0. All are new entries at the host table's end
(`input_gain`, `file_rename`, `text_scaled`, `frame_rate`), so installed apps keep running; an app built with them needs
this Enaga or later. Checked on a unit in session 27 (below).

- **Input gain.** As drafted, but one value for both channels and no getter: the app knows what it set. The sum with
  the route's own gain is held at 119 (59.5 dB), since bit 7 of the register mutes.
- **Renaming.** Both paths must be where the app may write, and nothing is replaced. FatFs's `f_rename` moves a folder
  into itself without a word, which cuts it off from the card. Enaga refuses that by comparing the first cluster
  of each folder above the new name with the moved folder's, because a folder can be spelled several ways (case, FAT's
  short names).
- **Drawing.** Lines, frames, circles, discs and images are in `Canvas` itself, in the app, so the host table needn't
  carry them. Large text is the host's, since the font is. `gfx_scale`, which nothing used any more, is gone.
- **The frame rate.** 20 a second unless the app asks, to 60. The main loop does the drawing, and also feeds the card, so the
  extra frames stop while a stream has under half its ring left; one being kept up with stays over three quarters. A
  quarter was tried first: a starved stream passes it for a moment after each read, and the frames went on.
- **An app that wants more than this Enaga has** (its SDK's host table is longer) said `REINSTALL NAME`, which wouldn't
  help. It now says `NAME NEEDS NEWER ENAGA`. 0.6.0 says `APP ENTRY FAILED`.
- **Its cost** (emulator, a background job counting the time left): about 0.1 ms a frame for Enaga's conversion and
  0.5 ms with a simple picture drawn, so 3 % of the processor at 60 a second.

**On the unit** (session 27, `tests/apps/basics`):
- **Input gain:** smooth by ear from 0 to 40 dB and back, no click or step heard. The noise with nothing plugged in rises 48 to
  50 dB for 59.5 dB of gain, the first 12 dB adding only 4 or 5: the converters' own noise is the floor there.
- **Frame rate:** 40, 61 and 125 draws in 2 s for 20, 30 and 60. A frame takes 0.2 ms with an empty `draw`, 0.75 ms with the
  picture: 5 % of the processor at 60 a second.
- **Renaming** works on the card.

### The USB port gives no power as a host (unit session 27, 2026-12-11)

`tests/apps/usbhost`, with the cable out: host mode forced and a session started, the controller raised USB0_DRVVBUS
(STATR 1), and the PHY sensed nothing on VBUS in half a second, nor right after with the override off. The pin has no other
function on this chip, so no pin setting is in the way. So the usual way to switch the board's 5 V on does nothing; that the
board has another switch, on a GPIO, isn't excluded, but the stock firmware shows no sign of one.

**So** a USB keyboard would need its own power (a powered hub), besides an adapter and a host driver. Data as a host is untested.

### enaga video: a unit's screen and sound as a video (2026-12-10)

`tools/video.py`, for users and developers showing what an app does. No firmware change: Main by USB audio and SCREEN
requests one after another on the debug port.

- **The sound is the clock.** A block's arrival less its samples at 48 kHz is the delay; the least in every 10 s, with
  straight lines between, turns a screen's request time into a place in the sound. So the two clocks' difference and
  sound lost on the way move nothing. SCREEN copies the frame when asked, so its time is the request's.
- **Record first, encode after:** `NAME.take` holds sound.wav, screen.bin (changed frames, 4 bits a pixel, with their
  times) and clock.txt. A failed encode loses nothing. A minute takes about 7 s to encode.
- **60 frames a second,** 3 for each of an app's 20. Scaled by whole numbers, nearest neighbour.
- **WASAPI only on Windows:** a WDM-KS program has crashed Windows' usbaudio2 ("UAC2" above). Main is the Enaga input
  with the fewest channels.
- **`enaga` and Ctrl-C:** subprocess.run kills the script a quarter of a second after Ctrl-C, before a video could be
  written; `enaga` now waits for the script to end by itself.
- **Sync:** `tests/apps/avsync` clicks and flashes together and `tests/av_sync.py` measures a take. On the unit (session
  27) a flash came 34.6 to 35.6 ms after its click in three takes (median), 37.4 over ten minutes with 1.3 ms of drift, the
  sound whole: `SYNC_MS` is -35.
- **Later:** a Record button on the Connect page, for users without the command.

### Screens over the debug port: faster, and only the changed rows (2026-12-11)

Unit session 27 recorded an app whose callback takes 80 % of the block at 4.8 frames a second, where an idle one gave 31.7:
208 ms a screen. The emulator gave the same (164 to 244 ms, by how often the computer reads).

- **Why:** a pass of the main loop put at most 128 bytes into TinyUSB's buffer, and a screen is 24 KB there. Under a heavy
  callback there is about one pass a block. And each 4-byte packet went to TinyUSB by itself, 240 cycles a byte.
- **Now** two packets' worth a pass at high speed (1,024 bytes; 128 still at full speed, so MIDI waits as little as before),
  handed over 32 at a time. A whole screen on the emulator: 27 ms at 80 % (164), 6.5 idle (24).
- **`SCREEN_CHANGED`** sends only the rows that differ from the last screen, which the computer names by its number, so a
  lost answer or a second program gets whole screens again. In the session's recording of TONE being played, 7 rows
  of 128 changed in a frame that changed at all, and 12 of 13 fetches found nothing changed. An unchanged screen takes 1.1 ms.
  The Connect page uses it too. With an older Enaga both ask the old way, chosen by the protocol in HELLO's answer
  (below 10), with `UNKNOWN` as a second check. The answer alone wasn't enough: session 27's test build took `14` for
  `STREAM_READS`, answered it with no rows, and the page waited until it said the unit had stopped answering.
- **The pages log to the browser's developer console,** each line starting `[Enaga]`: the MIDI ports seen, HELLO's
  answer, timeouts with what came instead, refusals and losses (warnings), and stray messages (at Verbose level). That
  timeout line names the mistake above at once.
- **The recorder asks 30 times a second at most,** not as fast as it can: the time saved goes to the app, and it is the
  rate the sync was measured at.
- **The recording's cost to `audio`:** none to speak of. At 80 % load on the unit, 60 s of recording added no overrun; TONE's
  peak went from 3.8 to 5.0 % of the block (USB audio's interrupts), its average stayed at 1.2 to 1.5 %.

### Unit session 28: effects, code fetch, stream peaks, EDMA copies, faster screens (2026-12-11)

Build `7fe647e`, USB audio closed while timing. Every script passed; the card had no error. Figures in
`docs/benchmark-plan.md` ("Session 28"); api.md's table has the second set of effects' unit costs: within 5 % of the
emulator, except `Tape` (7,961 against 6,499) and `PitchShifter` (6,983 against 4,661).

- **Code fetched in sequence from L2 costs 6 cycles a fetch packet at least,** as the emulator's model predicted to
  the tenth. So the cost of code out of L1P is now known for calls (session 25) and for straight-line code.
- **A large app's benchmark matched the emulator** within 0.2 to 1.1 points (19.3, 21.1 and 30.6 % mean against 19.0,
  20.9 and 29.5). Its earlier run (22.1, 24.5, 34.3) had USB audio open, on an older build: the emulator puts that at
  2 to 3 points more than its own USB audio costs. Its profile, taken at 1,500 µs, aliased (8 places in the block; see
  the benchmark plan), so its 9 % in `memset` was one place, at the callback's start; the emulator gives `memset`
  0.4 %.
- **B4's peaks above their setting are the app's own stream reads,** done after the spin, through `files_stream_read`'s
  unpipelined copy (6 cycles a word, or a byte for a buffer that isn't word-aligned). Nothing outside the app.
- **EDMA copies on TC1 leave the audio alone** and cost the CPU a sixth of `memcpy`'s cycles at 1 MiB, but slow its
  own DDR use 3 to 5 times while they run. On TC0, 4 KiB transfers stopped the audio until a restart: the audio has no
  recovery from that, which matters only if something else ever shares TC0 with it in bulk.
- **Screens on the Connect page kept up** (`SCREEN_CHANGED`), and `enaga video` at 80 % load recorded 28.6 frames a
  second (session 27: 4.8) with no overrun or late packet.
- **Sync:** flashes came 42.4 to 44.4 ms after their clicks (three takes, median; 39.4 under load), against session
  27's 35; the MP4s, already corrected by 35, measured 16 and 8 ms. Within a frame at 30 a second; `SYNC_MS` left at -35.
- **B10's first run stopped the audio** because the brief's filter `b1` also matched `b10_dma`. Briefs name scripts
  exactly (`b1_`).

### Faster `memset` and `memcpy` (2026-12-11)

Unit session 28 found B4's stream reads costing about 6 per mille of the block each, through `files_stream_read`'s
own copy loop, which GCC didn't pipeline (6 cycles a word, or a byte for a buffer not word-aligned). The runtime's
`memset` was a byte loop too. (The session's 9 % of a large app's time in `memset` was an aliased profile; the
emulator gives it 0.4 % of the block, so that app gains little.)

- **`memset`** (firmware and app runtime) stores doublewords between a byte-wise head and tail, a pipelined loop of
  one `STDW` a cycle.
- **`memcpy`** copies doublewords when the two addresses are equally aligned to 8, words when to 4, else bytes. Its
  parameters are `restrict` and its loops counted: GCC pipelines them only so (without `restrict` it can't move a
  load ahead of the store before it). `no-unroll-loops` on both, since the runtime is built with `-funroll-loops`
  and GCC 13.3 crashed unrolling this `memcpy`.
- **Stream reads and writes** go through `memcpy`; `copy_bytes` is gone.
- **On the emulator,** 512 bytes: `memcpy` 180 cycles aligned to 8 (340 before), 321 to 4 (340), 1,068 misaligned
  (3,611); `memset` 111 (527). `tests/test_memcpy.py` now checks `memset` too, and the misaligned speed.
- **On a unit (session 29):** copies from DDR to DDR about 20 % faster (3,280 to 3,919 cycles a KiB, from 4,170 to
  4,570); B4's 16 streams with no spin 85 per mille, from 103. With the destination not in L1D (it was only written,
  and L1D doesn't allocate on a write), 512 bytes took 422 cycles aligned to 8, 494 to 4, 3,100 misaligned and 414 for
  `memset`: each store goes to L2 at about 6.5 cycles, so the width of the stores is what counts. `memset` was 512
  byte stores before (about 3,100), so 7 times faster. The misaligned path still stores bytes and gained nothing on
  the unit; one that loads and stores whole words, shifting the bytes into place, would.

### Input events carry their arrival time (2026-12-12)

An independent feature review asked for input timing before the 1.0 freeze. An event's `ms` was the time the main
loop read it, and the main loop can be busy for tens of milliseconds (a card read; up to a quarter of a second while
recording, api.md "Streams"), so pad hits during card work got late, bunched times.

- **Pads:** the panel's bytes come by EDMA into a ring the main loop reads (uart1.c). Now the audio interrupt notes,
  once a block, how many bytes the channel has written and the time (`uart1_mark`: a PaRAM read and `timer_ms`). A
  byte's time is that of the first mark that counted it, so within a block (1.33 ms) of its arrival. 512 marks
  (680 ms) cover the 8 KiB ring. A press takes the time its reading first crossed the press level, not the next
  report's that gives its velocity (3.8 ms later).
- **DIN MIDI:** the receive interrupt stamps each byte; a message has its last byte's time.
- **Not stamped:** keys and knobs (debounced in the main loop) and USB MIDI (TinyUSB's buffer, read in the main loop).
- **For apps:** `enaga::event_ms()`, set by the SDK's event dispatch from `ms`; the C++ callbacks had no way to see
  it. No ABI change.
- **Tests:** `tests/test_input_timing.py`, with an app whose `update` spins 20 ms: presses and notes carry times
  within 7 and 3 ms of the hit while the app hears of them up to 20 ms later. With read-time stamps both fail
  (12 ms out). B4 and B8 log each run's lag (`B4 LAG`), from the panel's continuous readings, for a unit session.
- **Not done: reading the inputs inside the card driver's waits** (`sd_wait_hook`). Pads are delivered to the app as
  they are parsed, so that would run the app's event code in the middle of a card transfer, and an app's event may
  itself use the card. A hit still sounds as late as the main loop is. Making it sound on time needs input that
  `audio()` can read directly: a decision for the 1.0 interface, after the unit's lag figures.
- **Unit session 29:** in B4's first five runs a reading waited 0.3 to 9.6 ms on average and at most as long as the
  run's longest main-loop gap: 390 ms in a run with recordings. From run 6 every reading was 682 ms late: that run's
  streams took 1.3 s to open, the main loop was away longer than the 8 KiB ring lasts, the channel wrote over unread
  bytes and `taken_total` stayed a ring behind for good. `dma_poll` now works out the count from the channel's offset
  and the last mark's, and counts bytes written over as lost (`uart1_ring_lost`); `test_input_timing.py` stalls the
  app for a second and failed by 647 ms before the fix. The lag figures with the fix are for the next session.

### Background copies on TC1 (2026-12-14)

Roadmap step 3.3. `copy_start(dst, src, bytes)` and `copy_done(copy)` at the end of the host table
(`enaga::copy::start`, `done`); `firmware/kernel/copy.c`.

- **TC1 alone:** every EDMA channel Enaga used was on queue 0 and so TC0: the audio by `audio.c`, the panel, the card
  and the screen by the reset default (B10 read all four DMAQNUM registers as 0 on a unit). A 4 KiB transfer on TC0
  stopped the audio in sessions 28 and 29; TC1 carried 1 MiB transfers beside it without a miss. Copies use channel
  30 (UART2's receive event, never enabled) on queue 1, started by hand (ESR) and polled in IPR through the global
  registers: no interrupt. TC1 (PSC0 module 2) is switched on at the first copy.
- **One transfer a copy:** whole 16 KiB rows (AB-synchronised; the index fields are signed 16 bits) from the
  destination's first 128-byte line boundary. The CPU copies the rest inside `copy_start`: under 128 bytes before,
  under 16 KiB after (about 0.15 ms at most). So the EDMA writes only whole cache lines that hold nothing else, and no
  later write-back of a neighbour's line can land on them; and one trigger covers a copy without chaining, which the
  emulator CI pins (3271f48) doesn't have. Then the source is written back and the destination's lines invalidated.
- **A queue of `ENAGA_COPIES` (8):** the next copy starts from the audio interrupt (`copy_tick`, each block) or from
  `copy_done`, whichever sees the one before finished. Copy numbers are a running count's low 31 bits, compared
  serially. `copy_done` works from `audio()`; `copy_start` doesn't (the cache work is too long for it).
- **The app's end:** `apps_drop` drops the copies waiting (`copy_forget`, from any context); `release_app_state`
  and the drop's clean-up wait for the one in flight (`copy_settle`, up to 200 ms, about 45 MiB) before the app's
  memory can be loaded over.
- **Not done:** fills (a `memset` by EDMA) and card-to-memory, which the card's own EDMA already covers.
- **Tests:** `tests/test_copy.py`: twelve sizes and alignments from 0 bytes to 1 MiB + 77, with guards on both
  sides of the destination; the refusals; nine 4 MiB copies at once (the ninth -2) finishing in order with no
  overrun (the ninth refusal only where the emulator times transfers: CI's pin completes them at once),
  `copy_done` from `audio()`; an app dropped with eight copies waiting and the next app copying. The emulator keeps
  memory coherent, so the cache handling needs the unit: a copy check for the next session.

### Unit session 30: copies stopped the audio; the output now restarts (2026-12-14)

Build `4d216f6` (main `879c570` and B11, `tests/apps/copycheck`). The audio stopped for good about 2 s into B11's
first run and stayed stopped for the session: the block count froze with no overrun, so McASP0's transmitter had
underrun once and stopped asking for words, as after sessions 28 and 29's 4 KiB transfers on TC0. It came before
B11's queue step, so in its correctness checks or timings: copies of 16 KiB to 1 MiB + 77 bytes. B8 and the scripted
checks ran without audio and measured nothing (B8's loads `0 0`, empty recordings; 5 of 7 scripts).

- **The copies arrived whole:** 24 of 24 in both runs, read straight after `done()` and again from DDR after the
  caches were emptied, with the CPU writing beside the destination meanwhile. Most ran with the audio already stopped,
  so without the audio interrupt's own cache operations beside them.
- **Figures** (cycles; the audio stopped, so nothing else running): `start()` 4,453 for 4 KiB, 489,865 for 1 MiB just
  written (1.3 ms, about a block; 456,471 from empty caches); transfers 2,295 a KiB (session 28's B10: 1,626); eight
  4 MiB copies 153 KiB a millisecond; `memcpy` 3,246 a KiB alone and 74,689 while a copy runs (session 28: 14,188);
  `memset` into DDR 1,959 a KiB from empty caches, 768 into lines L2 holds. One cache operation as the audio
  interrupt's: 911 to write back and invalidate 512 bytes just written, 343 just read, 295 to invalidate; on 64
  bytes 377, 197 and 169.
- **No EDMA fill:** a fill by EDMA would move about as fast as a copy (1,600 to 2,300 a KiB), against `memset`'s
  1,959.
- **The output restarts now.** `audio_check`, from the watchdog's 10 ms tick, restarts the transmitter alone when the
  blocks haven't moved for two ticks and no callback is running (a callback past its block is the watchdog's): the
  transmitter's serializer, state machine and frame sync into reset, the transmit event cleared, PaRAM set 1 back to
  the ring's one-word-short start, and out of reset in `mcasp_start`'s order. The receiver and the clocks, which the
  codec drives, run on. STATUS `AUDIO_RESTARTS` counts them, and each logs `AUDIO RESTARTED`. On the emulator
  (smpltrek-re `6ae190b` models the stop) the blocks stopped for 28 ms and went on (`tests/test_audio_restart.py`,
  which fails without the restart). Its capture can't show which slot each word lands in after a restart (it numbers
  slots by counting words); on a unit the codec's frame sync sets slot 0 as at power-on, to be checked by ear.
- **Next:** B12 (`tests/apps/copydiag`) runs each part of a copy on its own (switching TC1 on, small copies, 1 MiB
  cache write-back and invalidate, whole-L2 write-back, copies from empty and full caches, `memcpy` beside a copy),
  and puts each restart down to its step.

### Unit sessions 31 and 32: copies starved the audio on the bus; TC1 now has a lower priority (2026-12-15)

**Session 31** (build `6c9c7c2`: the restart, B12 `tests/apps/copydiag`). B12 ran each part of a copy on its own:
restarts followed only the steps with a real TC1 copy (1 MiB and 4 MiB: 11 restarts in 16 copies), none followed
1 MiB cache write-backs or invalidates, the whole-L2 write-back, switching TC1 on or 16 KiB copies. So it is TC1's
traffic, not the cache work. A CPU `memcpy` beside a copy ran 20 times slower (70,000 cycles a KiB against 3,250),
and a USB interrupt once took 1.2 ms. The restart worked every time (114), and a left-only tone after one was heard
in the left ear. B11's copies arrived whole, but its audio check failed: 51 restarts a run. B8: the main loop's
longest gap while recording is about 200 ms (up to 224).

Neither the original firmware nor Enaga sets the chip's bus priorities, so at run time EDMA3_0 TC0 and TC1 share
priority 0 in MSTPRI1, above the DSP's 2, and the DDR controller's PBBPR is at its reset value 0xFF.

**Session 32** (build `6e30b6f`, branch `session-32`, never merged: a debug command `TUNE` set the bus at run time; B13
`tests/apps/copybus`, 4 batches of 4 x 1 MiB and 2 x 4 MiB copies under each setting; medians, cycles a KiB):

| Setting | Restarts | `memcpy` beside a copy | Copies |
|---|---|---|---|
| at reset (three times) | 16 to 17 | 70,400 | 2,619 (1 MiB from before `start()`) |
| MSTPRI1 TC1 at 4, or 7 | 0 | 4,600 | 1.5 to 2.5 % slower |
| PBBPR 0x20, or 0x10 | 0 | 28,300, 19,900 | 2 % slower |
| TC1 RDRATE 4 (32 cycles between reads) | 0 | 5,600 | 78 % slower |
| TC1 RDRATE 2 | 16 | 70,400 | unchanged |
| the audio's transmit buffers in shared RAM | 0 | 70,400 | unchanged |

Pairs added nothing to MSTPRI1 alone. With MSTPRI1 7, PBBPR 0x20 and the buffers in shared RAM all on, B11 passed:
copies whole, no underrun, longest gap 1.9 ms, `memcpy` beside a copy 4,399 against 3,248. B8 with those three on
had longer main-loop gaps while recording than session 31 (269 to 369 ms against 145 to 224) and slower stream start;
one pass, and B8 runs no copies, so PBBPR is the suspect.

**So:** `copy.c` sets MSTPRI1's TC1 field to 4 when it powers TC1 on, below TC0 and the DSP, level with the other
bulk masters. PBBPR, RDRATE and the buffers stay as they were. The restart stays, for any other stall. The next unit
session checks B11 and B8 on this build.

### The 1.0 freeze (2026-12-15)

Two apps built on Enaga by other developers (a groovebox and a glitch sampler) were read for what the interface
lacked and what they worked around; docs/freeze-review.md sorts their findings. Decided with the user:
- `ENAGA_ABI_VERSION` stays 1. 1.x promises the binary interface and the C++ SDK's source: nothing removed,
  renamed or changed in meaning without being marked first; structures grow only at their end, and apps fill them
  by field name or `make()`. 48 kHz, 64-frame blocks, the screen and `ENAGA_APP_BASE` are fixed; limits only rise.
  Library output may improve, with parameters keeping their meaning (api.md, "Compatibility").
- Settings values to 63 bytes (`value_bytes` is compiled into apps). A plain `new` that fails stays fatal; the
  first rules teach `new (std::nothrow)`.
- A last pass over every public header (three reviews: core, UI, DSP) fixed what addition can't fix later: names
  that meant two things (`clock::sixteenth`, `max_rate`, `PadMap::light`), argument orders that swap silently
  (`music::degree`, `ui::bar`), a function-pointer type (`Param::format`), a query that acted
  (`StreamPlayer::ready`), options as bools (`Loader::load`), overloads that took the wrong numbers
  (`SamplePlayer::start(sample, frame)`), units (`Flanger`'s and `PitchShifter`'s milliseconds), the sample rate
  in `set` (`Tremolo`, `Bitcrusher`), widths (voice keys). The effect and dynamics structs' fields left the
  interface (`state()` for C code), so their sound can improve in 1.x. docs/migrating-to-1.0.md lists all of it.
- Left as they are, to be added beside in 1.x if wanted: `on_pad` (raw readings), `midi::start`, 1-based
  `step_led` and `usb::send` (the panel's numbers), the biquad's C and C++ argument orders (reordering either
  breaks silently; both are flagged).

### 1.0.0 (2026-12-15)

Branch `release-1.0.0` from `freeze-review`, as 0.6.0's: `VERSION` 1.0.0 with Enaga's and the template's
`enaga-app.json` and the publishing guide's, the version in getting-started, make_sdk, package_toolchain and
release_app, the README's status line (the interface stable, not "early software"), usb-debug.md's sample line
(protocol 10); the SDK ships docs/migrating-to-1.0.md; the debug port page says `enaga video` is in the SDK.
`docs/release-notes/next.md` became `v1.0.0.md` with its opening, the freeze's changes for developers, background
copies, the audio's restart and the Try page; the known issues add the card's clicks and pad lag (planned for 1.x)
and session 33's one unexplained audio hang. The Apps page needs no change: it already offers a build for each
release at or after the one it was built with and with the same interface number.

### Unit session 34: the 1.0.0 release build (2026-12-15)

Build `1708624`, the agent alone after the flash, about 12 minutes; every part passed, no card error, no crash,
`AUDIO_RESTARTS` 0, USB audio closed throughout.
- The scripted checks: 7 of 7, 95 checks. `OVERRUNS` went 0 to 2 during `crash_recovery`, as in session 33 (its crash
  in the audio), and not after.
- **An app built with the 0.6.0 SDK** (`examples/synth` at `v0.6.0`, 158,256 bytes, ABI 1), sent from RAM: runs,
  plays four pads with the block count growing, nothing refused or failed. The binary half of 1.0's promise, on a unit.
- B1: tremolo and bitcrusher (set-up changed) cost the same to the cycle; flanger and pitch shifter +3.7 and +4.6 %
  by cl6x, -1.4 and -1.7 % by GCC; the rest within 12 % of session 29, which one run each can't tell from placement.
- B4: 23 runs, `OVR` 0 everywhere; the three `StreamPlayer` runs (it now starts by itself) start and play, their loads
  as session 26's (76/160, 99/200). Open-to-ready times are up to twice session 26's on some runs, plain ones as well
  (run 16: 2,496 ms, session 21 had 2,714): the card and where the files lie, not the player.
- B9: 60 draws a second of a picture cost 1.8 % of the main loop over 20 a second, against 3.1 % in session 27: the
  cleared screen's `memset`. An empty screen costs what it did.
- The unit started in TONE (the last app), not the menu; the brief's B1 time and count were stale (the bench app logs
  each figure as it measures, losing some, then replays them as `B1` lines).


### The unit's own input on the Connect page (2026-12-17)

The Connect page showed only its own presses. The debug port now has `INPUT` (protocol 11): what is held on the unit
itself (keys from the panel's switch word and POWER, pads past their press level), not what the computer holds, and
each knob's raw detent count in 14 bits. Counts rather than events: nothing to queue or lose between requests, and a
page that misses a report still turns the pointer by the right amount next time (the difference, wrapping). The page
asks after each screen, about 30 bytes beside a screen's changed rows, and only when HELLO says 11 or later. Its
marks are a class of their own (`unit`), so the unit's presses and the page's don't clear each other.
`usb_debug.py input` prints the same. Checked on a unit in session 35: STEP 1, a pad and knob A seen as held and
turned.

### A review's findings (2026-12-17)

An outside review reproduced five faults on the emulator or the PC harness, and found four more by reading. Each
reproduced one now has a test that fails without its fix.

- **A recording that fills the card** kept the 44 zero bytes `stream_create` reserved: `stream_close` skipped the
  header after any error. It now writes it on `ENAGA_FILE_FULL` too (it goes over the reserve, so needs no room),
  and `wav::Writer` counts `position - buffered` once the stream has failed, what reached the card. A frame cut
  short by the full card stays in the file, past the header's size. Test: `test_recorder_example.FullCard`.
- **An app run from memory** (Try it, `enaga send`) has no folder, and every such app saved in `/ENAGA/DATA/APP`:
  a tried synth replaced another's `LAST.SYN`. Now `/ENAGA/DATA/TRY/<display name>`, apart from installed apps and
  from each other; the site no longer says nothing is written. `test_usb_debug.SendApps.test_data_folder_from_ram`.
- **The recorder example** recorded over `TAKE999.WAV` when all 999 names were taken; now it says so, and looks
  again from 1 next time. Chop had the same loop. `test_recorder_example.AllTakesUsed`.
- **Data files over USB** came in as `<path>.NEW`, someone else's file if it existed; now `/ENAGA/RECEIVE.NEW`,
  with the old file aside as `/ENAGA/RECEIVE.OLD` until the new one has its name. App installs likewise keep
  `APP.ENA` as `APP.OLD` until `APP.NEW` is renamed, and `recover()` (in `apps_scan` and `apps_start`) puts it back
  after a power cut between the two renames. `test_usb_debug.CutShortInstall`, `DataFiles`.
- **The PC harness** took a cancelled request's end off its handle's pending count, wrong once the handle was
  reused; the firmware never did. `test_host_test`.
- By reading: `wav::StreamPlayer` stopped at 2 GiB, where `files::size()` caps; past it the header's size is taken
  now (a WAV's 4 GiB). The Apps page called a different CRC a newer build; it says different, and **Replace**. The
  README's status said early development.

### Where a hung app was (2026-12-17)

When the watchdog drops an app (`APP HUNG IN AUDIO`, `APP NOT RESPONDING`, `APP STOP TOO LONG`), the line before
`FATAL` in the log is now `AT <address>`: the interrupted code's address (IRP), to look up in the app's `.elf`
(apps are linked at the address they run from). Unit session 33's one `APP HUNG IN AUDIO` left only the reason; if it
comes again, this says where. `tests/test_e1.py` checks the line for a hang in the callback, in `update` and in `init`.
An address below the app's window (under `C0400000`) is Enaga's own code, in a call the app made: look it up in
`enaga.elf`. Session 35's `STEP10` (an app saving a file over and over) stopped in `watchdog_feed_card`.

### Unit session 35: the review's fixes, INPUT, Chop, B8 with USB audio (2026-12-18)

Build `ca1df75` (1.0.0 with the review's fixes, the pad keys and `AT`), the agent alone after the flash, about 25
minutes; every part passed, no card error, no `FATAL` outside `crash_recovery`, `AUDIO_RESTARTS` 0.
- `INPUT`: STEP 1, the bottom-left pad and knob A, pressed on the unit, seen by `usb_debug.py input`.
- The scripted checks: 7 of 7. `crash_recovery` logged `AT` for each hang: `C04006F8` and `C0400534` in the app,
  `C002519C` (`watchdog_feed_card`) for the app stuck in card calls; none for `APP HUNG, IRQS OFF`, as expected.
  `OVERRUNS` 0 to 3 in part C, as sessions 33 and 34 (the crash in the audio).
- The review's fixes: an app installed twice over itself is listed once and leaves no `APP.OLD`/`APP.NEW`; a data file
  sent twice is replaced, no `RECEIVE.NEW` left; an app run from memory saves in `/ENAGA/DATA/TRY/<its name>`, and
  `/ENAGA/DATA/APP` was untouched.
- Chop (99 slices, octave paging): a take, 30 even slices, all 30 played from the pads in two banks.
- B8 (`CARDLOAD`) twice, the second with the computer playing into the unit over USB audio for 11 minutes: the same
  runs underran with similar counts, no `APP HUNG IN AUDIO` (session 33's one stays unexplained). One run started
  slower with USB audio busy (`RDY` 280 and 1803 ms; one sample each). `USB_AUDIO_OUT` counts a packet per
  microframe, about 8,000 a second at high speed; one `OVERRUNS` in the 11 minutes, none heard (the PC's player
  had no underflow). `USB_AUDIO_COST` stays 0 then: it measures the IN stream only.
- `SD SLOW 369 MS` / `370 MS` once each, on the first write after a start.
- The card's `CHECK` was built before ABI 1: the menu said `CHECK NEEDS AN UPDATE`, as it should.

### The card off the main loop (2026-12-18)

Card work ran in the main loop, so one FatFs call held the keys, pads, `update` and the screen for as long as the
card took: up to 365 ms between `update` calls with recordings running in B8 (unit session 35), and seconds for a
large `files::save`. FatFs is synchronous, and there are no threads, so the file service's card work now runs on a
stack of its own (`firmware/kernel/card.c`, the worker's switch), in rounds: a step of the neediest stream, then a
step of the queue's head, as `files_service` did. `files_service` runs rounds for its 2 ms slice a pass; when the SD
driver waits on the card (`sd_wait_hook`: the EDMA transfer, the card programming a write) and the slice is used, the
round gives way to the main loop and continues on the next pass, in the middle of its FatFs call. So the card holds
the main loop for one slice a pass, however slow it is. STATUS `CARD_PAUSES` counts the times it gave way.
- **One round at a time, finished before anything else uses the card.** Only `files_service` starts rounds. The file
  service's immediate calls, closes, card changes and the app's stop first let a round in progress end
  (`card_quiesce`, without giving way); FatFs calls from anywhere else (the menu, settings, the app loader) do the
  same through FatFs's volume lock (`FF_FS_REENTRANT`, whose lock is that wait). FatFs's long-name buffer moved to
  the stack (`FF_USE_LFN` 2), which that setting requires.
- **The app's callbacks stay in the main context.** A round records a completion or a listing's entry (at most one),
  and `files_service` delivers it once the round has ended, so the order is as before and the card's stack never
  runs app code. An immediate call that finishes a round leaves its callback for the next pass.
- **Not while the CPU moves the data.** With EDMA off (`SD DMA OFF`), the CPU empties or fills the controller's
  FIFO 64 bytes at a time; a pause there would overflow it, so the driver marks those waits (`sd_cpu_moving`).
- **A drop.** An app dropped while the card's stack was running (an exception, or the watchdog in its audio callback,
  which runs on whatever stack it interrupts) abandons the round with the stack (`card_discard`), and the file
  service resets and remounts as before. A round that was only waiting is finished first.
- **What the app sees.** Its controls and screen keep going while the card is slow; a stream's ring may stay full or
  empty for longer, since a paused write or read hasn't moved its counters yet. `wav::Writer::close` met that:
  with the ring still full at close, a frame cut short there is now counted lost (it was counted written, one more
  than the header's size).
- **Streams during an immediate call.** A large `files::save` or `read_all` still holds the main loop (it is the
  app's own call), but between its 8 KiB pieces, streams running low are topped up for up to a slice
  (`feed_streams`), and a recording's flush at close does the same for the others. `tests/apps/savefeed`: a 2 MiB
  save beside a stream through a 4 KiB ring, 68 underruns before, none now.
- **Tests.** The emulator's card answers at once, so `tests/test_card_context.py` runs the file, stream, player and
  sampler tests with `card_test_pause` set, giving way at every wait. The timing itself needs a unit: B8's `GAP` and
  `LAG`.

### Fast seek and stream_seek (2026-12-18)

FatFs was built without fast seek, so a stream opened at an offset, and a `File::seek`, walked the file's cluster
chain through the FAT, and reading on read a FAT sector at each new cluster. An app that wanted to start a long
sample elsewhere (slices, a START point) closed its stream and opened another, an immediate call that waits on the
card. Now (`FF_USE_FASTSEEK`):
- **A map of the file's clusters** (`map_clusters`, 64 words: 31 fragments) is made by a playback stream's first
  step on the card's context, and by a read handle at its first seek. Contiguous files, as cards mostly hold, need
  four words. A file in more pieces is read the old way (FatFs says the table is short; `cltbl` back to 0).
- **The stream's move is the card's work.** `stream_open` opens the file and leaves the move to `offset` to the
  stream's first step, so it no longer waits for it. `stream_seek` (new in the host table, Enaga 1.1) sets the
  target and counts the request (`seek_asked`); the stream's next step, ahead of any other stream's, moves and drops
  what the ring held (`in = out`, which is safe because `read` gives nothing while a seek waits), then counts it
  served. A second seek asked while the first waits on the card is served next; `position` counts on through both.
- **`wav::StreamPlayer::seek`** moves its open stream instead of reopening it (it still reopens a stream that failed).
- **Tests.** `tests/test_stream_seek.py` (tests/apps/seek): a file whose every word holds its offset, seeks far,
  twice in a row, past the end and back, each read where it should be, no FAT sector read between the first seek and
  the last (10 with the map left out), and `ENAGA_FILE_BAD_HANDLE` for a recording. Also run pausing at every wait.

### The card's free space (2026-12-18)

Asked for by the glitch sampler, to show the recording time left. `card_space` (host table, Enaga 1.1;
`files::space`) answers from FatFs's own count of free clusters (`fs.free_clst`), which FatFs keeps up to date as
chains grow and are removed, so the call reads a word and the answer is current to the last cluster a stream took.
FatFs doesn't always have the count: FAT12/16 and exFAT have none on the card, and FAT32's FSINFO is trusted
(`FF_FS_NOFSINFO` 0) only when valid. A count then means reading the whole FAT or exFAT's bitmap, seconds on a large
FAT32 card, so it is never made in the call: `files_mount` asks for it, and the card's context makes it
(`f_getfree`) in a round with no request waiting and no stream open, since a round making it would hold every
stream's ring. Until then the call answers `ENAGA_FILE_BUSY` (and asks again). At boot the count is made before
the app starts. STATUS has `CARD_SPACE`: the answer, and how long the last count took (`COUNT_MS`), which a unit
shows for its own card after each mount (USB DRIVE's end is one). `tests/test_card_space.py`: FAT16, FAT32 and
exFAT cards, the count as FatFs on the PC finds it, a 1 MiB file's clusters taken and given back;
`tests/unit/card_space.py` the same on a unit, against STATUS.

### Unit session 36: the card off the main loop, seeks, the card's free space (2026-12-18)

Build `c9977b6` (the card's own context, streams fed during saves, `stream_seek` and fast seek, `card_space`), the
agent alone after the flash, about 22 minutes; every part passed, no card error, no `FATAL` outside
`crash_recovery`, `AUDIO_RESTARTS` 0. The card: FAT32, 3.6 GiB, 4 KiB clusters.
- **The main loop no longer waits on the card.** B8's `GAP` (the longest wait between two `update` calls) was 3 to 7
  ms on all 18 runs, against 50 to 365 ms in session 35 on the runs that record; `LAG` (a pad hit's wait) at most 3
  to 7 ms, against up to 363. B4 likewise: `GAP` 3 to 7 ms, against up to 420 in session 34. `CARD_PAUSES` grew by
  about 115,000 in each of B8 and B4, none while idle.
- **Streams did better, not worse:** underruns and frames lost fell on every run that had them (by 10 to 50 %), and
  B8's run 8 (`P16 L650`) went from 15,632 underruns to none. One cell went the other way: B8's run 9 (`P8 K2x16
  L650`) lost 3,350 frames (70 ms of one recording, its ring full once), none in session 35; one sample.
- **Rings fill a little slower:** from open to `ready()` about 17 % longer on B4's 64 KiB rings (139 ms for 16
  streams, 118 before), a few % on others. The card now stops at each 2 ms slice for the rest of the main loop's
  pass, where it used to run to the end. Audio load peaks on the lightest runs 37 per mille against 20.
- **B12, seeks** (40 to scattered places in a 6 MB file): `Stream::seek` to `ready()` 6.8 ms on average, 9 at most;
  closing and opening at the place 12.3 ms (`open` itself 0.9 ms, as it now leaves the move to the card's context);
  seeks among eight playing streams 7.7 ms, 19 at most, with no underrun; a 4 MiB `files::save` among them 1,707 ms
  (an immediate call, so `update` waits that long), no underrun. The `REOPEN` line's `GAP` was cut off (past the
  log's 39 characters); the time inside `open` is now a line of its own (`B12 OPEN`).
- **The free space** in STATUS `CARD_SPACE` and from `files::space` agreed with Windows to the byte (free and total),
  after 11 mounts. `COUNT_MS` was 0 each time: FAT32 with a valid FSINFO, so FatFs had the count (the brief did not
  say so). The card's free space fell over the session by what its files took, so the count was not stale. A
  1 MiB save took 1,032 KiB and gave back all but its folder's 8 KiB. An exFAT card, where Enaga counts, was not tried
  on a unit.
- `SD SLOW 366 MS` / `371 MS` once each, on the first write after a start, as before. `OVERRUNS` 4 in part C
  (`crash_recovery`), 3 in session 35.

### Giving way only on long waits (2026-12-18)

Unit session 36 showed the card's context costing rings about 17 % of their fill speed (B4, 64 KiB rings: 139 ms for
16 streams, 118 before). The SD driver calls `sd_wait_hook` from the first moment of every wait, and once the slice
was used the next wait gave way, whatever it was: mostly a command answered in microseconds or a short transfer,
after which the card sat idle for the main loop's whole pass (about 0.3 ms; some 220 pauses a second). Now a wait
gives way only once it has lasted 0.3 ms (`CARD_WAIT_GIVE_WAY_TICKS`, the driver noting when each wait began in
`sd_wait_start`): long transfers and the writes a card takes its time over still give way, and the main loop runs
while they go on. Short waits run through; since FatFs reads at most a cluster per transfer (4 KiB on the unit's
card), a run of short ones could otherwise go on, so 2 ms past the slice (`CARD_OVER_TICKS`) any wait gives way. The
main loop's wait for the card is then at most about 4 ms plus one transfer. The emulator's card answers at once, so
only a unit shows the effect: fewer `CARD_PAUSES`, B4's `Ready` back near session 34's, `GAP` still a few ms.
**Reverted after unit session 37** (below): the pauses fell, the fills did not get faster, and `GAP` rose.

### Loop regions in StreamPlayer (2026-12-18)

A sampler wants a long file looped without loading it, and `Stream::seek` alone leaves a gap at each lap: a seek
refills a ring in 7 to 20 ms on a unit. So `StreamPlayer::loop` opens a second stream on a ring the app gives, at the
loop's start, and keeps it there: `fill` limits the playing stream to the loop's end (`left_`, from `read_at_`), and
when it is used up switches `cur_` to the waiting stream and, in `audio`, sends the one just left back to the start
for the next lap. The window carries straight on across the join, so the interpolation never sees it. For that,
`stream_seek` may be called from `audio` (Enaga 1.1, not yet released, so the contract could still be widened): it
writes `seek_to` and then counts `seek_asked`, and the card's context reads them in that order, so an interrupt
between its two reads only makes it seek twice. `position()` follows the join (`wrap_at_`, the window index where
the start begins). Changes from the main context (`loop` again, `unloop`) are asked by a counter and taken up at
the next `render`, as only `audio` moves `cur_`. tests: tests/host/stream_player.cpp (sample for sample round a
loop, moved, off, a seek past it), tests/apps/looper on the emulator (every sample of five laps checked in `audio`,
the loop moved in the middle of one; with the seek refused in `audio` it never comes round), and the same paused
at every card wait.

### Unit session 37: the fill change reverted, loops clean on a unit (2026-12-20)

Build `9f83dde` (the change above, loop regions, the looper saving its own file when the card has none). Run by the
agent alone after the flash, about 22 minutes; everything passed, no card error, no `FATAL` outside
`crash_recovery`, `AUDIO_RESTARTS 0`.

- **Giving way only on long waits did not help.** `CARD_PAUSES` grew 20 to 54 % less than in session 36, but B4's
  64 KiB rings were ready in 10 to 144 ms (session 36: 10 to 139; session 34: 8 to 118) and B8's `RDY` rose on 14
  of 18 runs. `GAP` went from 3 to 7 ms to 5 to 9 ms, and pad readings late by over 5 ms from almost none to up to
  337 a run on the 80 % load runs. So the short waits' pauses were not what slowed the fills; the change is reverted.
- **Where the 17 % goes is still open.** On the emulator B4 is ready as fast with 1.0.0 as with this build, run for
  run, so it needs a real card's timing. On the unit the 256 KiB rings are within 8 % of session 34 and the 64 KiB
  rings (16 KiB steps) 20 to 27 % slower: a cost per step, of about half a millisecond, would fit. Next:
  `usb_debug.py profile` during a fill on a unit.
- **Loop regions** (`unit_test.py`'s `loop_regions`): `LOOP 0 0 5 96000`, and loops of 4,800, 2,400, 1,200 and 512
  frames (down to `loop_min`, 10.7 ms) 20 laps each with no wrong sample and no underrun. On this card even the
  shortest loop allowed keeps up.
- **STOCK FIRMWARE** to SmplTrek 3.2.174 and back, the first time since session 19 and the first with the card's
  context: back 5.0 s after the second POWER press (session 19: 4.5 s), `BACK FROM STOCK FIRMWARE`, into the app
  that was running. One audio overrun as that app started.
- An exFAT card was not tried (none to hand), so Enaga's own count of free space is still untried on a unit; on FAT32
  `CARD_SPACE` again matched Windows to the byte. Seeks (B12) 1 to 3 % slower in total than session 36, the longest
  the same.

### Part of a WAV file into memory (2026-12-21)

`wav::Loader` read a whole file, so a sampler or editor could hold only what fits on the heap (about ten minutes of
float stereo, less with an app's own buffers). `load_region(path, first, frames, ...)` loads a part: the header is
read as before, then the region's start is found in the bytes already read or reached with `File::seek`, and only
the region's bytes are read and converted. The region is in the file's own frames, so it means the same with or
without conversion; a converted region starts as a file does (the resampler window has nothing before it), which
an editor loading neighbouring parts should allow for by overlapping them. `format()` and `file_frames()` keep the
last header's values, so an app can show a long file's length and choose the part. A first frame at or past the
end, or 0 frames, is the new error `bad_region` (-67), not an empty sample, so a caller's off-by-one shows. Checked
in tests/test_sampler.py (regions inside the first read, past it, after a long chunk, converted, as int16, with a
header saying 0 bytes) and the PC host's test.

### The cluster map off the open's path (2026-12-20)

Since the card left the main loop (with fast seek, in the same change), a playback stream's open made the file's
cluster map before its first read: `f_lseek(CREATE_LINKMAP)` reads the file's whole FAT chain, about a dozen sectors
for B4's 6 MB files, each a single-sector read. The emulator's card answers at once, so it showed nothing (B4 there
is ready as fast with 1.0.0 as after the change, run for run); on the unit the numbers fit it. B12 refills a 64 KiB
ring after a seek, the map made, in about 6.8 ms; session 34 (1.0.0) opened and filled one in 8; sessions 36 and 37
took 10, and 16 streams 139 to 144 ms where they took 118, about 1.6 ms more a stream. On 256 KiB rings the map
roughly pays for itself, as reading without one looks up each cluster in the FAT as it goes, so those runs moved
little. The fill-speed change before (giving way only on long waits) cut the pauses and none of this, as it would.

Now the open's move goes without the map, as reading did in 1.0.0, and a stream makes its map once its ring is
first full, in a round with no stream wanting a step and no request waiting (`map_one`), so it delays nothing. A seek
before that makes it first, as every first seek did. tests: `map_count` on the emulator, 8 for tests/apps/player's
eight streams, 2 for the looper (the playing stream's after its fill, the loop's at its first seek), 1 for
tests/apps/seek, whose seeks still read no FAT sector.

To see where the card's time goes on a unit, STATUS has two lines (docs/usb-debug.md): `CARD_MAP` (maps made, their
time in all and the longest) and `CARD_TIME` (on the card's context, in waits on the card, given way, and the main
loop's time while card work waited).

Unit session 38 (2026-12-29, build `7457e51`, flashed by the person, then the agent alone, about 20 minutes): all
passed, no card error. B4's 64 KiB rings are ready in session 34's times again (8, 15, 30, 60, 90 and 116 ms for 1 to
16 streams, against 8 to 118; session 37: 10 to 144). B8's `RDY` is below session 37's on 17 of 18 runs, its two
64 KiB runs at session 35's (63 and 120 ms); `GAP` 3 to 7 ms but for one run at 10 (session 37 had up to 8 and 9 in
B4, so within what B8's heavy runs have shown). `CARD_PAUSES` and the overloaded runs' underruns are back at session
36's: session 37's build was the one giving way only on long waits, since reverted. B12 within 3 % of session 37.

- **The maps:** 399 in the session, 2.6 s in all. Their times are wall time on the card's context, given way and
  audio's interrupts included, so they grow with the load: 3.0 ms a map in B12, 5.8 in B4, 8.2 in B8 (its runs at
  50 to 80 % audio load), the longest 24 ms. Made with every ring full, they cost no stream anything.
- **Where the card's time goes** (`CARD_TIME`, over B8's 410 s): the card itself (`WAIT - PAUSED`) 252 s, 61 %;
  FatFs and Enaga on the CPU 32 s, 8 %; the main loop while card work waited 26 s, 6 %. In B4: 45 %, 3 % and 5 %.
  So filling is bound by the card's answers, not the CPU: a faster fill would need fewer commands to the card (reads
  of many sectors at once, larger chunks), not quicker code. `RUN_US` also grows slowly with no card work (26 ms in
  10 s, each pass's round finding nothing).

### A stress run for the release (2026-12-21)

Each unit benchmark loads one thing at a time (B4/B8 streams, B12 seeks, the loop check), so none shows what an app
doing everything at once sees. tests/apps/stress does it for 5 minutes: a StreamPlayer looping half a second, a
second one seeking every 2 s, a 24-bit recording, a region load every 5 s, a 256 KiB background save every 10 s,
audio() at half the block, and a 750 Hz tone out for the computer to record over USB audio meanwhile
(tools/usb_audio_glitch.py plays a tone in and searches what comes back for glitches, as the UAC2 sessions did).
Every sample the players give and every region loaded is compared with the file's known pattern, and the recording
(a pattern too, carried on from where the ring last took it, so a drop shows as LOST and not as a shifted file) is
read back with `load_region` and compared. It measures what the review asked to see together: underruns, seek
times, the longest main-loop gap, audio load and overruns, and the panel readings' lag. tests/unit/stress.py runs
it on a unit and checks correctness (no mismatch, underrun, loss, failed load or save, overrun); the timings go in
stress.json for the session's report. On the emulator tests/test_stress.py runs it short (SMALL.TXT: a 2 s file, 6
s): there a comparison broken on purpose is caught (B and the read-back both report mismatches).

### Unit session 39: the 1.1.0 release build, and the stress run's first try (2026-12-29)

Build `a7866ba` (branch `release-1.1.0`), flashed by the person, then the agent alone. 1.0.0's own SYNTH.ENA and
SAMPLER.ENA (the release's assets) started and played on 1.1.0, so the binary half of 1.x's promise holds on a unit.
On the emulator the same two in that order fault in SAMPLER's `audio`, and on 1.0.0's firmware too, but only with the
emulator's compiled code on; the unit ran them clean, so that is the emulator's (relayed to it). The scripted checks
passed but for one case of `crash_recovery` (STEP11's key seemingly lost after STEP10's restart; it passed in six
runs after).

**The stress run failed, twice, on timing alone.** Every sample that arrived was right (both players, every region,
the recording read back), with no audio overrun, no card error, and no glitch in the unit's tone recorded over USB
audio. But both players underran (13,316 and 7,689 blocks in the first run, 16,843 and 13,319 in the second), the
recording lost 1.8 % and 3.6 % of its frames, region loads and 256 KiB saves took up to 1.8 and 3.3 s, the longest
time between `update` calls was 105 and 342 ms, and the panel's readings came up to 102 and 338 ms late. `CARD_TIME`
had the card busy about 37 % of the run, so the card had time to spare overall and lost it in long waits. Three
explanations fit, and the session can't tell them apart: the players' 64 KiB rings (0.23 s of 24-bit stereo) against
the card's write pauses (0.37 s seen in `card_space`); the immediate calls the app makes (a region load's open and
seek, a save's open and close), each of which first lets the card's step in progress end, a slow write included,
holding the main loop meanwhile; and the save rewriting a 256 KiB file every 10 s beside the recording. 1.1.0 is held
for unit session 40, which runs the stress app in mixes that each take one of them away (`ST MIX`, chosen by the
app's name: tests/unit/mixes.py) and logs the longest time in each immediate call (`ST CALL`).


### Unit session 40: the saves cause the stress run's underruns (2026-12-29)

The same build, no flash, the stress app for 120 s in four mixes with USB audio busy, then the first again with it
closed. Only the mix without saves was clean: STRESSQ underran 7,321 and 4,348 blocks and lost 3.65 % of the
recording; STRESSQS (no saves) underran nothing, lost nothing, and its longest wait between `update` calls was 18 ms
(none over 20 ms), with region loads still every 5 s. Without region loads (STRESSQL) it still failed (1.3 % lost),
and with USB audio closed too (2.25 %), so neither is the cause. Bigger rings (STRESSQB: 256 KiB, 1 MiB) took most
of it away (85 and 26 underruns, all in the first minute, nothing lost) without explaining it. The save is a 256 KiB
file written every 10 s with File::write, which the file service sent to the card 8 KiB a step while the recording
went 32 KiB at a time to another growing file: small writes taking turns across files, the pattern unit session 20
found SD cards slowest at (one write took 377 ms, `SD SLOW`). The fix tried in unit session 41: File::write's
requests go in pieces like a recording's, up to `FILES_WRITE_CHUNK` and ending on a sector boundary (files.c
`step`). Reads and `files::save` keep 8 KiB steps.

The unit was also found, once, not answering the debug port, left about 14 minutes in the menu at "USB DRIVE ENDED"
after another computer session's drive off, which had been answered 3 s after. Windows still listed its MIDI ports and
the drive; switching off and on brought it back. Nothing is known from that state; unit session 41 tries to cause it
again (drive on, the card read and written, drive off, then idle).

### Unit session 41: File::write in 32 KiB pieces (2026-12-29)

Build `48b4caa` (branch `save-pieces`). The bigger pieces took most of the saves' harm away, though not all of it. In
the 5-minute stress run with USB audio both ways the recording lost 4,935 frames (0.03 %, all in one 30-second
window), against 1.8 and 3.6 % in unit session 39. The longest save fell from 1.8 and 3.3 s to 0.55 s, the longest
wait between `update` calls from 105 and 342 ms to 49, and the panel's readings were at most 47 ms late, against 102
and 338. The players still underran, 4,823 and 1,709 blocks, steadily through the run. The 2-minute mix with USB
audio closed lost nothing and underran 1,915 and 501 blocks, against session 40's 5,172 and 1,463 and its 2.25 %
lost. Every sample that arrived was right. What is left is the players' 64 KiB rings, 0.23 s of 24-bit stereo, which
is less than the card's slowest writes take: `SD SLOW` saw 0.37 s, and in unit session 40 the 256 KiB rings were
nearly clean even with 8 KiB saves.

The debug port answered throughout both of the session's tries at session 40's dead port. In each, USB DRIVE was
opened, the card read and written, the drive closed, and the unit left in the menu at "USB DRIVE ENDED": the first
time with a status after 15 minutes, the second with one every 2 minutes for 16 minutes. That state stays
unexplained and was seen once.

After it the stress app's rings became what docs/api.md advises beside writes, 256 KiB for each player and 1 MiB for
the recording (its T mix keeps the old ones), api.md says so of playback rings too, and unit session 42 is the
release check again on this build.

### Unit session 42: the 1.1.0 release check passes (2026-12-29)

Build `f82ca23` (branch `save-pieces`, the firmware of unit session 41 but for its name), flashed by the person, then
the agent alone. The scripted checks passed, 9 of 9; 1.0.0's own SYNTH.ENA and SAMPLER.ENA ran unchanged; the stress
run, with 256 KiB player rings and a 1 MiB recording ring and USB audio both ways, passed every check: no underrun on
either player, nothing lost of 14,400,000 frames, every sample right, and no glitch in the tone recorded over USB.
Saves took 0.56 s at most, region loads 0.75 s. One call waited long: a region load's start, 369 ms (the longest
wait between `update` calls was 375 ms, and the panel's readings came up to 373 ms late), against 32 ms in session
41. It is what a call that acts at once costs when the card's step under way is a slow write (`SD SLOW` has seen
0.37 s), and the rings were big enough for it; the release notes say so.

### CI's emulator moves to 86371fa (2026-12-29, after 1.1.0)

1.1.0 was tested and released against smpltrek-re 2daef36, 1.0.0's pin. That emulator faulted running Enaga 1.0.0's
own SAMPLER after its SYNTH with compiled code on (unit session 39's check; the unit ran them clean). smpltrek-re
fixed it in 9b5a9a1 ("a loop block no longer inherits a straight block's entry": a stale slot ran a loop's code as a
straight block). At 86371fa the two apps in that order pass, compiled code on, and so do the suite (63 of 63) and the
release check's 1.0.0-apps script. Nothing released changes: the firmware, SDK and apps don't use the emulator, and
the Try page runs apps as WebAssembly.
