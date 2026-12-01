---
slug: /developers
sidebar_position: 3
title: For developers
---

<!-- SPDX-License-Identifier: MIT -->

An Enaga app is one C++ class. Enaga gives it the 128 × 128 screen in 16 greys, the keys, knobs and pressure pads
as events, an audio callback every 64 frames at 48 kHz, MIDI, files on the card, and a DSP library. Each release has
an SDK and a prebuilt compiler for Linux.

1. **[Your first app](./first-app.md):** from the template to your app running on the unit.
2. **[Testing without a unit](./emulator.md):** the same package on the SmplTrek emulator, with the screen, the
   controls and the sound in a browser.
3. **[The debug port](./debug-port.md):** the unit's log, screen and controls from your computer, and apps sent
   straight to it.
4. **[Adding an app to the Apps page](./catalogue.md):** how an app gets listed and built for each release.

The full reference is in the repository: [`docs/api.md`](https://github.com/seawaffle/enaga/blob/main/docs/api.md),
header by header, and [`docs/getting-started.md`](https://github.com/seawaffle/enaga/blob/main/docs/getting-started.md)
in more depth than the tutorial here. The examples in
[`examples/`](https://github.com/seawaffle/enaga/tree/main/examples) are whole apps: `tone` is the smallest,
`synth` the largest.
