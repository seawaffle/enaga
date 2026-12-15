# Moving an app from 0.6 to 1.0

1.0 is the last release that changes what apps already use; from it on, the interface only grows (`docs/api.md`,
"Compatibility"). These are its changes, each with what to write instead. Most fail to build until changed, so the
compiler finds them. The ones marked **silent** still build, so search for them.

## Files and WAV

| Was | Now |
|---|---|
| `wav::StreamPlayer::ready()` started playback, so an app had to call it | Playback starts by itself at the first `render` after the ring fills. `ready()` only asks (`true`: the next `render` plays). Nothing to change, unless an app chose when to start by when it called `ready()`: start rendering then instead |
| `wav::Loader::load(path, sample, object, to_output_rate, int16)` | `load(path, sample, object, options)`, `options` being `Loader::keep_rate` (was `to_output_rate = false`) and `Loader::as_int16` (was `int16 = true`), combined with `\|` |
| `wav::Loader::min_rate`, `max_rate` | `min_sample_rate`, `max_sample_rate` |
| `wav::StreamPlayer::max_rate` | `max_speed` |
| `wav::LoadError` | `wav::Error` (the values `not_wav` and `no_memory` are unchanged) |
| `files::make_folder("/RECORD")` was refused | It makes the folder. Nothing to change |

## Settings, clock, music

| Was | Now |
|---|---|
| `Settings` values up to 31 bytes | Up to 63. Nothing to change |
| `Settings::set(key, 0.5f)` stored `"0"`, `get(key, 0.5f)` returned a whole number | Both keep decimals. **Silent:** a float that used to be cut to a whole number is now kept |
| `clock::sixteenth` (24 ticks) | `clock::sixteenth_ticks`. `music::sixteenth` (0.25 beats) is unchanged |
| `music::degree(root, mask, index)` | `degree(index, root, mask)`. **Silent:** the arguments are all whole numbers, so swap them by hand |
| `midi::song_position(beats)` | The same, its argument now named `sixteenths`, which it always was |

## The UI toolkit

| Was | Now |
|---|---|
| `Param::format`, `void (*)(int value, char *out)` | `void (*)(int value, char *out, int size, void *user)`: write at most `size` bytes with the 0 (`Line::copy_to(out, size)` does). `user` is what the page's `set_user(pointer)` gave, for state the function needs |
| `ParamPage::format(param, out)` | `format(param, out, size)` |
| `Dialog::open(message, yes = "OK", no = "CLR")` drew `OK:YES  CLR:NO` | `open(message, yes = "YES", no = "NO")`: the words are the answers', shown as `OK:<yes>  CLR:<no>`. The dialog copies its text. Nothing to change unless an app passed the words |
| An open `Dialog` or `TextEntry` returned `Action::moved` (or `none`) for input it swallowed, and let knobs through | `Action::taken` for every key and knob it takes and nothing changes. An app that treated `moved` from them as a change drops that |
| `PadMap::light(pad, grey)` | `PadMap::level(pad, grey)` |
| `ui::bar(canvas, x, y, w, value, min, max, h = 1, grey = 9)`, and `bar_centred` the same | `bar(canvas, x, y, w, h, value, min, max, grey = 9)`, as every other box. Old calls without `h` fail to build; **silent:** old calls that gave `h` build and draw wrong, so search for `bar(` and `bar_centred(` |
| `Param` tables written by position | Write them by field name: `{.name = "CUTOFF", .min = 0, .max = 127, .initial = 64}`. Positional ones still build today |

## The DSP library

| Was | Now |
|---|---|
| `state_` public on the effect, dynamics, stretch player, resampler, sample and sample player classes | Private. `state()` gives C functions the pointer. The fields of the effect and dynamics structs (and the stretch player's and resampler's) are no longer part of the interface: code that read or wrote them keeps its own copy of the algorithm instead. A `Sample`'s state is read-only |
| Feeding a chorus at mix 0 by writing its delay lines | `Chorus::feed(in_l, in_r, n)` (C: `enaga_chorus_feed`) |
| `Flanger::set(sweep_hz, delay_ms, ...)`, C `enaga_flanger_set` the same | `delay_s`, in seconds: 3 ms is `0.003f`. **Silent**: an old value in milliseconds is taken as seconds and clamped to 10 ms |
| `PitchShifter::set(semitones, window_ms = 50)`, C `enaga_pitch_shifter_set` the same | `window_s = 0.05f`. **Silent**, as the flanger |
| `Tremolo()`, `set(rate_hz, depth, shape, spread, sample_rate)`; C `enaga_tremolo_init(t)`, `enaga_tremolo_set(t, ..., rate)` | `Tremolo(sample_rate = 48000)`, `set(rate_hz, depth, shape, spread)`; C `enaga_tremolo_init(t, rate)`, `enaga_tremolo_set(t, rate_hz, depth, shape, spread)`. The sweep now stops at 40 Hz at every sample rate, as documented |
| `Bitcrusher()`, `set(bits, rate_hz, sample_rate)`; C `enaga_crusher_init(c)`, `enaga_crusher_set(c, bits, rate_hz, sample_rate)` | `Bitcrusher(sample_rate = 48000)`, `set(bits, rate_hz)`; C `enaga_crusher_init(c, rate)`, `enaga_crusher_set(c, bits, rate_hz)` |
| The adding effects' last argument, `mix` | Named `wet`: it was always a send level added to `out`. Nothing to change |
| `StereoDelay` and `Reverb` in place | Never allowed in fact (their loops assume separate buffers); now documented. Give them other `out` buffers |
| `SamplePlayer::start(sample, frame)` played the sample reversed (the frame taken as `reverse`) | Fails to build: `start(sample, frame, 0)` |
| `StretchPlayer::start(sample, first, last)` took them as `loop` and `grain_s` | Fails to build: `start(sample, first, last, false)` |
| `VoiceAllocator` and `NoteStack` keys `uint8_t`, `no_key` 0xFF | `int`, `no_key` -1: room for channel × 128 + note |
| `Limiter::latency()` returned `uint32_t` | `int` |
| Dynamics' `attack_s`, `release_s` | Named `attack_tau`, `release_tau`: they were always time constants. Nothing to change |
