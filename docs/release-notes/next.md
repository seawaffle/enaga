Draft notes for the release after 0.6.0, kept as changes land (docs/design.md, "Release notes for app authors").
At the release, rename this file to the tag (`v0.x.y.md`), which `release.yml` publishes, write its opening, and start
a new `next.md`. GitHub shows a release's line breaks as written: the published file has one line per paragraph.

**What has been tested on a unit.** The USB recording fix (unit session 24), the recordings in bigger pieces (session 21) and the filters in place (session 20). The faster `memset` and `memcpy` and the event times in session 29.

## For users

- **Recording the unit on a computer while a heavy app plays no longer has gaps** (high speed, Main or Multitrack). A short burst of silence came about six times a second, longer the heavier the app: USB was held off for as long as the app's sound took whenever its interrupt came while Enaga's USB code was in a critical section.

- **The card is faster, and keeps up while a heavy app plays.** Its data now moves by DMA, so the card keeps working while an app's sound takes most of the processor, and the card runs at twice the clock when it can (high-speed mode, 46.5 MHz).

- **The Apps page says when an installed app has a newer build.** Connected to the unit, it marks each listed app that's on the card as up to date or as having a newer build, whose **Install** button becomes **Update**.
- **When an app won't start, the menu names it and says what to do:** `TONE NEEDS AN UPDATE` (built for an older Enaga; 0.6.0 said `APP ABI MISMATCH`), `TONE NEEDS NEWER ENAGA`, `REINSTALL TONE` (its file is damaged), `TONE TOO LARGE`, `TONE FAILED TO START` or `TONE MISSING`. The users' guide lists them, under the menu.

- **The Connect page's screen is smoother, and costs the unit less:** only the rows that changed cross the cable. With a heavy app a whole screen used to take a fifth of a second.

- **The Apps and Connect pages work in Firefox,** as well as Chrome and Edge. Firefox asks the first time whether to allow MIDI devices for the site.

## For app developers

- **Video of an app: `enaga video jam.mp4`** records the unit's screen, enlarged with sharp pixels, and its sound over USB, and makes an MP4 when you press Ctrl-C (`--shape wide` or `tall` for other shapes). It needs ffmpeg and two Python packages: see the debug port guide, "Recording a video".

- **A link to your app's documentation on the Apps page:** add `"documentation": "https://..."` to your app in `enaga-app.json`, and the page shows it beside the source link.

- **Recordings go to the card in bigger, sector-aligned pieces:** up to 32 KiB (a quarter of the ring), each ending on a sector boundary, instead of 8 KiB pieces that started 44 bytes into a sector behind a WAV header. A unit lost frames with four recordings at once (benchmark, unit session 20); now, on a unit, 4 24-bit stereo recordings with 8 files playing, or 8 16-bit recordings alone, lose nothing (before: 4 24-bit recordings alone lost most of their frames).
- **Filters in place are as fast as out of place.** `Biquad`, `Svf::cascade`, `OnePole` and `DcBlocker` with the output in the input's buffer, which the docs have always allowed, ran up to four times slower than into another buffer under cl6x. They now take about the same (a biquad 743 cycles a block in place, from 1,764; two in series 778, from 3,052). Output is unchanged.
- **New effects in the DSP library:** `Eq` (a stereo four-band EQ: low shelf, two parametric peaks, high shelf), `Flanger`, `Phaser` (2-12 stages), `Tremolo` (also an auto-pan) and `Saturator` (tanh with drive and bias, level kept, dry mix). Each is built with cl6x and costs 0.3 % to 1.5 % of the block in stereo (emulator figures in "What fits in a block").
- **More in the DSP library:** `AutoWah` (an auto-wah or envelope filter), `Tape` (saturation, wow and flutter, a high cut, hiss), `PitchShifter` (live sound up or down two octaves), `MultibandCompressor` (three bands, a compressor each), `StretchPlayer` (a sample at its own speed and pitch) and `Fft` (a real FFT of 16 to 4096 points, and a Hann window). The API reference has each, and their costs.
- **`wav::StreamPlayer` plays a WAV file of any length from the card,** at any rate and pitch: a backing track, a song, a long recording. It reads the header, streams the file, and converts the rate with `SamplePlayer`'s interpolation as the frames come, so a 44.1 kHz file plays at 48 kHz for about 0.7 % of the block (the `Resampler` would take 5 %). Playback starts once the ring is full; if the card falls behind, the player waits and goes on from the same frame. See the API reference, "WAV headers".
- **PC tests can check an app's USB outputs.** `set_usb_outputs(ENAGA_USB_OUTPUTS)` has the stand-in host act as a computer recording Multitrack, and `usb_sent(out)` gives what the app sent to each Out, block by block, as Enaga would send it. Before, the stand-in host had no computer recording, so `usb::outputs()` was always 0 and sends were dropped.
- **Long emulator runs are faster.** `enaga emulate` has the emulator compile the code a run spends its time in, with your C++ compiler; results and cycle counts are unchanged. `ENAGA_COMPILED=0` turns it off.
- **Input gain:** `enaga::system::input_gain(db)` raises a quiet input by 0 to 59.5 dB ahead of the converters, live, so a knob can drive it.
- **Renaming and moving files:** `files::rename(from, to)`, for files and folders. It never replaces anything.
- **More to draw with:** `Canvas` has `line`, `frame`, `circle`, `disc` and `image`, and `text` takes a size, 1 to 8.
- **Smoother screens:** `enaga::system::frame_rate(fps)` calls `draw` up to 60 times a second, from 20. It costs main-loop time, never the sound's, and gives way to card streams that run low.
- **Apps built with this SDK need this Enaga or later.** On 0.6.0 they don't start (`APP ENTRY FAILED`). Apps already installed keep working.
- **`memset` and `memcpy` are faster,** and so are stream reads and writes, which copy through `memcpy` now: `memset` stores 8 bytes a cycle (from 1), `memcpy` copies 8 at a time between addresses equally aligned to 8 and about three times faster between differently aligned ones. On a unit, zeroing a buffer (`float buf[64] = {}` becomes a `memset` call) is about seven times faster and large copies in memory about a fifth faster; 16 stream reads cost an app's `audio` about a sixth less. Nothing to change in your code; rebuild to get the new `memset` and `memcpy`.
- **`enaga::event_ms()`: when an event happened.** In an event callback it gives the time a pad was hit or a DIN MIDI message arrived, within 1.33 ms, even when Enaga's main loop was busy with the card and delivered it later. Use it to record a performance in time. Keys, knobs and USB MIDI carry the time Enaga read them.
- **What fits in a block** (API reference, DSP library): what each library function and a whole stock-sized app cost on a unit, what your own loops cost built by GCC rather than cl6x, and how to lay out code and buffers for the caches.

- **Streams read the card in bigger, sector-aligned pieces,** up to 32 KiB. On a unit, 8 WAV files playing beside 8 recordings no longer drop out, and opened streams are ready sooner. The API reference ("Streams") now says how many streams a heavy `audio` leaves room for.

## Known issues

- Carried over from 0.6.0 unless fixed by then.
