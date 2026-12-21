Draft notes for the release after 1.0.0, kept as changes land (docs/design.md, "Release notes for app authors").
At the release, rename this file to the tag (`v1.x.y.md`), which `release.yml` publishes, write its opening, and start
a new `next.md`. GitHub shows a release's line breaks as written: the published file has one line per paragraph.

## For users

- **The controls and screen keep going while the card works.** Loading, saving, playing and recording from the card used to hold the keys, pads and screen for as long as the card took: a quarter of a second at times while recording. Now the card's work gives way to them every couple of milliseconds.
- **Streams play on through a large save** an app makes, instead of running dry (a click or a gap).
- **The Connect page shows what you press on the unit,** its keys, pads and knobs, as well as what you press on the page.
- **Apps' file browsers reach the whole card** (apps rebuilt with this release's SDK): LEFT goes up a folder past the one the app opened, up to the card's root, so a sampler that opens in `/SAMPLES` can load a recording from `/RECORD` or a file in another app's folder. RIGHT goes into a folder. CLR is unchanged.

## For app developers

- **Loop regions in `wav::StreamPlayer`:** `loop(start, end, ring, ring_bytes)` plays a file into a loop and round it without a gap, the loop's start waiting on a second stream; `unloop()`, `looping()`. A loop can be moved while it plays. `Stream::seek` may now be called from `audio` too.
- **Part of a WAV file into memory:** `wav::Loader::load_region(path, first, frames, ...)` loads only those frames (at the file's own rate), for a recording too long to hold whole; `format()` and `file_frames()` give the file's format and length. Error `bad_region` (-67) for a region past the file's end.
- **`files::space(free_kib, total_kib)`** (`card_space` in the host table): the card's free space and size, at no cost, for showing the recording time left. On the PC, `testing::card_size`, `card_free` and `card_counting` set what it says.
- **`files::Stream::seek(offset)`** (`stream_seek` in the host table): a playback stream plays on from another place in its file, at once, without closing and opening it again; `wav::StreamPlayer::seek` uses it. Moving in a file no longer reads the card's file table (FatFs's fast seek), for streams and for `File` read in jumps.
- **The card's work no longer holds the main loop** for more than a slice a pass (2 ms), even in the middle of a slow write; STATUS has `CARD_PAUSES`. A ring may stay full or empty longer meanwhile, as the card's step hasn't moved it yet.
- **`wav::Writer::close`** counts a frame cut short at close (the ring still full) as lost: `frames()` matches the header.
- **`ui::FileBrowser`:** LEFT goes up past the folder `open` started from, to the card's root; RIGHT goes into the folder under the cursor; going up leaves the cursor on the folder just left. CLR still gives `back` at the starting folder, and now also at the card's root (from anywhere else). An app that used LEFT or RIGHT itself while its browser was open now gets `moved` or `taken` for them.
- **Debug port: `INPUT`** (protocol 11) reports what is held on the unit itself; `usb_debug.py input` prints it.

## Known issues

- Carried over from 1.0.0 unless fixed by then.
