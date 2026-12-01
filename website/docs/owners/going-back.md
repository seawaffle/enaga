---
slug: /owners/going-back
sidebar_position: 6
title: Going back
---

<!-- SPDX-License-Identifier: MIT -->

To put Sonicware's firmware back, install their system update the same way you installed Enaga:

1. Download the latest system update for your unit from Sonicware's site.
2. Copy its file to the root of the SD card, keeping its name, replacing Enaga's file of the same name if it's
   still there.
3. Switch on while holding <kbd>HOME</kbd> (<kbd>PAD</kbd> on a Lofi-12 XT or CyDrums), and choose
   **SYSTEM UPDATE**.

That restores the unit completely. Enaga never changes the bootloader, which runs BOOT MODE, nor the sounds
Sonicware keeps in the unit's flash.

The `ENAGA` folder on the card holds Enaga's settings, the apps and their saved files. Delete it, or keep it for
next time. Recordings and samples that apps made are in `/RECORD` and `/SAMPLES`.

## If the unit doesn't start

If the unit stays on the SONICWARE logo and the power key does nothing, remove the power (batteries and USB), then
hold <kbd>HOME</kbd> while switching on: BOOT MODE is still there, and the official update puts everything back.
