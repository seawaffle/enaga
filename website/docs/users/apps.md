---
slug: /users/apps
sidebar_position: 3
title: Get apps
---

<!-- SPDX-License-Identifier: MIT -->

The **[Apps page](pathname:///enaga/apps/)** lists apps for Enaga. You can try each one on the unit from the
browser, then install it if you like it.

**The apps aren't reviewed.** Their authors publish them from their own GitHub repositories, and the page lists
each new release by itself, without anyone checking what an app does. Each app shows its author and a link to its
source. Enaga's own apps, Synth and Sampler, are by the Enaga project; the rest are by other people. An app can
write only to its own folder and to `/SAMPLES` and `/RECORD` (below), but while it runs it has the whole unit, so
install apps from people you trust.

## Without a unit

**Try it out in the browser**, beside each app, plays it on the [Try page](pathname:///enaga/try/): the app's own
code on a drawing of the unit, with its screen, lights and sound. Click the keys and pads or use the computer's
keyboard, and add WAV files of your own to its card. There's no audio input, MIDI or USB audio there, and what an app
saves is gone when it restarts. It doesn't show how heavy an app is for a unit either.

## On the unit

You need:
- Chrome, Edge or Firefox on a computer. The page talks to the unit with Web MIDI, which Safari doesn't offer.
- The unit on USB, running a release of Enaga after 0.4.0. Enaga 0.4.0 can't receive apps over USB: download
  them from the page instead and [copy them to the card](./copying-apps.md).

When the browser asks whether the page may use MIDI devices, allow it.

- **Try it** sends the app into the unit's memory and starts it. The app itself isn't written to the card, and
  switching off forgets it. Anything it saves, such as settings or a recording, does go to the card: into
  `/ENAGA/DATA/TRY/` and the app's name, never into an installed app's files, and recordings and samples to
  `/RECORD` and `/SAMPLES` as usual.
- **Install** writes the app to the card, as `/ENAGA/APPS/NAME/APP.ENA`, and starts it. It's in the menu from then
  on. Installing an app that's already there replaces it and keeps its saved files. Some apps come with data files,
  such as samples or starter projects: the page says so under the app, and Install writes them to
  `/ENAGA/DATA/NAME` first. A file that's already there is kept, so your edits to it stay. Sending runs at roughly
  100 KB a second, so a large sample pack takes a while.

The page shows which apps run on the Enaga on your unit. An app built for a newer Enaga than yours isn't offered:
install the newer release of Enaga to use it.

**Updates.** Once connected, the page also checks which apps are on the unit's card. Each one listed shows
whether it's installed and the same build as the page's, or a different build. The page can tell builds apart but
not which is newer, so one you built yourself shows as different too. A different one's **Install** button becomes
**Replace**, which installs the page's build over the one on the card and keeps the app's saved files. This needs a release of Enaga after 0.6.0.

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
