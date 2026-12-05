---
slug: /users/stock
sidebar_position: 6
title: Sonicware's firmware from the menu
---

<!-- SPDX-License-Identifier: MIT -->

**STOCK FIRMWARE** in Enaga's menu starts Sonicware's own firmware: the SmplTrek's, or the Lofi-12 XT's or CyDrums's,
which run on the same board. Switch it off and Enaga comes back. Nothing is installed or reinstalled either way:
Enaga stays installed.

:::note Tried on a unit with the newest versions
SmplTrek 3.2.174, Lofi-12 XT 1.5.205 and CyDrums 2.0.97 beta and 1.1.84 have gone and come back on a SmplTrek, one
after another, without a power cycle. The older versions have so far run only on the emulator. If something goes
wrong, removing the power and switching on again starts Enaga as usual.
:::

## What you need

- A **SmplTrek** whose SYSTEM INFO (in Sonicware's firmware) said `BOOT 1.0.17`. The menu line appears only on a
  SmplTrek, and the page says `BOOTLOADER UNKNOWN` for another BOOT version.
- One or more **update files** from Sonicware's site, as they come or [palette-swapped](https://seawaffle.github.io/smpltrek-re/):

| Device | Versions |
|---|---|
| SmplTrek | 1.0.65, 1.1.72, 1.2.86, 1.3.90, 1.4.99, 2.0.129, 3.0.148, 3.2.174 |
| Lofi-12 XT | 1.1.156, 1.2.179, 1.5.205 |
| CyDrums | 1.1.84, 2.0.97 beta |

Other versions are listed but can't be started: each one has to be checked first.

## Set it up

1. Make a folder called `STOCK` at the top of the card.
2. Copy the `.bin` file from each update into it. They all come with the same few names, so rename them as you
   like, for example `SmplTrek-3.2.174.bin`. The name only has to end in `.bin`.
3. For CyDrums, also copy its `CyDrums` folder (from Sonicware's site) to the top of the card. Without it, CyDrums
   stops at `BLANK MEDIA!`.

## Start it

1. Open the menu with <kbd>F1</kbd> + <kbd>POWER</kbd> and choose **STOCK FIRMWARE**. The app that was running stops.
2. The page lists the files in `/STOCK` by device and version. Choose one with <kbd>OK</kbd>. A version Enaga
   doesn't know is shown with `NO` after it, and a file that isn't an update is shown by its name.
3. Enaga reads and checks the file. When the page says to, **hold <kbd>POWER</kbd> until Sonicware's screen
   appears**, then let go. The firmware needs <kbd>POWER</kbd> held as it starts, as at a normal power-on.

## Come back to Enaga

**Hold <kbd>POWER</kbd> to switch it off, and keep holding:** the screen goes dark after about 2 s; keep holding
until the SONICWARE logo, then Enaga's start. Enaga logs
`BACK FROM STOCK FIRMWARE` and starts your last app.

- If the firmware shows a notice (about formatting the card, say), clear it with <kbd>CLR</kbd>, **never
  <kbd>OK</kbd>**, which may format the card. While a notice is up, <kbd>POWER</kbd> doesn't switch the firmware off.
- Lofi-12 XT creates and loads a project the first time; let it finish before switching it off.
- If you let go of <kbd>POWER</kbd> too soon, or the firmware switches itself off after a while, the unit just
  goes off. Switching on starts Enaga.

## Good to know

- **Settings.** Sonicware's firmware keeps its settings in the unit's flash. The Lofi-12 XT's and CyDrums's firmware
  save theirs to the same place, in their own format, and the SmplTrek's may misread them later. That's predicted
  from reading the code; nobody has seen it happen yet. Enaga never uses that memory.
- **The card.** Sonicware's firmware sees the same card as Enaga, and may make its own folder at the top of it
  (Lofi-12 XT makes `Lofi-12XT`). Your Enaga apps and settings in `/ENAGA` stay where they are.
- **The rest of the flash** isn't touched: the firmware writes only its settings, and Enaga stays installed.

## What the page can say

| Message | What to do |
|---|---|
| `NO FILES IN /STOCK` | Copy update files into `/STOCK` (above). |
| `FILE DAMAGED` | The file's checksum is wrong: download it again. |
| `UNKNOWN BUILD` | The version is one Enaga knows, but the code isn't the same: download the official file again. |
| `NOT SUPPORTED` | The firmware would load where Enaga keeps the way back. |
| `NOT A STOCK FILE` | Not a Sonicware update. |
| `BOOTLOADER UNKNOWN` | The unit's BOOT version hasn't been checked yet. |
| `CARD ERROR`, `NO CARD` | Check the card. |
