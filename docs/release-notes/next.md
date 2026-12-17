Draft notes for the release after 1.0.0, kept as changes land (docs/design.md, "Release notes for app authors").
At the release, rename this file to the tag (`v1.x.y.md`), which `release.yml` publishes, write its opening, and start
a new `next.md`. GitHub shows a release's line breaks as written: the published file has one line per paragraph.

## For users

- **The Connect page shows what you press on the unit,** its keys, pads and knobs, as well as what you press on the page.
- **Apps' file browsers reach the whole card** (apps rebuilt with this release's SDK): LEFT goes up a folder past the one the app opened, up to the card's root, so a sampler that opens in `/SAMPLES` can load a recording from `/RECORD` or a file in another app's folder. RIGHT goes into a folder. CLR is unchanged.

## For app developers

- **`ui::FileBrowser`:** LEFT goes up past the folder `open` started from, to the card's root; RIGHT goes into the folder under the cursor; going up leaves the cursor on the folder just left. CLR still gives `back` at the starting folder, and now also at the card's root (from anywhere else). An app that used LEFT or RIGHT itself while its browser was open now gets `moved` or `taken` for them.
- **Debug port: `INPUT`** (protocol 11) reports what is held on the unit itself; `usb_debug.py input` prints it.

## Known issues

- Carried over from 1.0.0 unless fixed by then.
