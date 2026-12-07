Draft notes for the release after 0.6.0, kept as changes land (docs/design.md, "Release notes for app authors").
At the release, rename this file to the tag (`v0.x.y.md`), which `release.yml` publishes, write its opening, and start
a new `next.md`. GitHub shows a release's line breaks as written: the published file has one line per paragraph.

**What has been tested on a unit.** Nothing in this list yet.

## For users

## For app developers

- **Filters in place are as fast as out of place.** `Biquad`, `Svf::cascade`, `OnePole` and `DcBlocker` with the output in the input's buffer, which the docs have always allowed, ran up to four times slower than into another buffer under cl6x. They now take about the same (a biquad 743 cycles a block in place, from 1,764; two in series 778, from 3,052). Output is unchanged.

## Known issues

- Carried over from 0.6.0 unless fixed by then.
