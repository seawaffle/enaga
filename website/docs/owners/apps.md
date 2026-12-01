---
slug: /owners/apps
sidebar_position: 3
title: Get apps
---

<!-- SPDX-License-Identifier: MIT -->

The **[Apps page](pathname:///enaga/apps/)** lists apps for Enaga. You can try each one on the unit from the
browser, then install it if you like it.

You need:
- Chrome or Edge on a computer. The page talks to the unit with Web MIDI, which Safari and Firefox don't offer for
  this.
- The unit on USB, running a release of Enaga after 0.4.0. Enaga 0.4.0 can't receive apps over USB: download
  them from the page instead and [copy them to the card](./copying-apps.md).

When the browser asks whether the page may use MIDI devices, allow it.

- **Try it** sends the app into the unit's memory and starts it. Nothing is written to the card, and switching off
  forgets it.
- **Install** writes the app to the card, as `/ENAGA/APPS/NAME/APP.ENA`, and starts it. It's in the menu from then
  on. Installing an app that's already there replaces it and keeps its saved files.

The page offers the build of each app that matches the Enaga on your unit, since apps are built for one version of
Enaga until 1.0.

## Where apps keep their files

An app writes only in its own folder, `/ENAGA/DATA/NAME`, and in `/SAMPLES` and `/RECORD`, which apps share. Other
folders on the card are left as they are.

## If something goes wrong

The page says what. The most common problems:

- **The page can't find the unit:** check the cable, and that Enaga is running. Another program using the unit's
  MIDI ports, such as a music program or `usb_debug.py`, can hold them: close it and try again.
- **The browser never asked about MIDI devices:** you may have blocked it once. Allow MIDI devices for this site
  in the browser's site settings and reload the page.
- **"NO CARD" when installing:** USB DRIVE is open, so the card is on the computer. Eject it there first.

## Removing an app

Delete its folder from `/ENAGA/APPS` on the card, over USB DRIVE or with a card reader. Its saved files are in
`/ENAGA/DATA` under the same name, if you want those gone too.
