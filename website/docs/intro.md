---
slug: /intro
sidebar_position: 1
title: What Enaga is
---

<!-- SPDX-License-Identifier: MIT -->

Enaga is replacement firmware for the **Sonicware SmplTrek** that turns it into a platform for apps. An app is a
whole instrument or tool: a synthesizer, a sampler, a recorder. Enaga starts it from the SD card, gives it the
pads, keys, knobs, screen and audio, and keeps running if the app crashes.

- **For users:** install Enaga with the unit's own SYSTEM UPDATE, then add apps from this site's
  [Apps page](pathname:///enaga/apps/) or by copying them to the card. Going back to Sonicware's firmware is the
  same update with their file ([Going back](./users/going-back.md)).
- **Without a unit:** the [Try page](pathname:///enaga/try/) plays the apps in your browser.
- **For developers:** an app is one C++ class, built with the SDK and compiler that come with each release. You
  can send a build straight to the unit over USB and see it run in a second or two
  ([Your first app](./developers/first-app.md)).

:::warning Unofficial and early
Enaga is not by, affiliated with or supported by Sonicware, and contains none of Sonicware's firmware. It is early
software. It runs on the SmplTrek; the Lofi-12 XT and CyDrums are the same board, and Enaga builds update files for
them, but nobody has installed one yet.
:::

## How it fits together

1. **Enaga** replaces the unit's firmware, through BOOT MODE's SYSTEM UPDATE. It never touches the bootloader,
   which is what lets you go back at any time, nor the sounds Sonicware keeps in the unit's flash.
2. **Apps** are files on the SD card, each in its own folder under `/ENAGA/APPS`. Enaga starts the last one you
   used.
3. **The menu**, on **F1 + POWER**, lists the apps and switches between them, and holds the settings, USB DRIVE
   and Enaga's status page.
4. **USB** carries MIDI, audio both ways, the card as a drive, and a debug port that this site's
   [Connect](pathname:///enaga/connect/) and [Apps](pathname:///enaga/apps/) pages use.
