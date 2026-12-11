---
slug: /users/faq
sidebar_position: 8
title: FAQ
---

<!-- SPDX-License-Identifier: MIT -->

## Can Enaga break my unit?

Enaga goes on and comes off through BOOT MODE's SYSTEM UPDATE, and BOOT MODE belongs to the bootloader, which Enaga
never changes. So whatever Enaga does, the way back is there: hold <kbd>HOME</kbd> while switching on and install
Sonicware's update ([Going back](./going-back.md)). Enaga is early software, so things can go wrong while it runs,
but the way back doesn't depend on it.

## Does it touch my sounds or projects?

The sounds Sonicware keeps in the unit's flash are never written. On the card, Enaga keeps its own things in the
`ENAGA` folder, and apps write only there and in `/SAMPLES` and `/RECORD`. To be safe, copy anything you care about
off the card before you install.

## Can I keep Sonicware's firmware as well?

Yes, on a SmplTrek: Enaga's menu can [start Sonicware's firmware](./stock.md) from a file on the card, and switching
it off brings Enaga back, with nothing reinstalled. Going back to it for good is one update, and coming back to
Enaga is another, each about ten minutes. Your Enaga apps and settings stay on the card in between.

## Does it work on the Lofi-12 XT or CyDrums?

They're the same board as the SmplTrek with different printing, and each release has update files for them. Nobody
has installed one yet, so it's untested: try it only if you're ready to restore the unit with its official update.

## Which browsers work with the Apps and Connect pages?

Chrome, Edge and Firefox, on Windows, macOS, Linux and ChromeOS. The pages need Web MIDI with SysEx, which Safari
doesn't offer. Firefox asks the first time whether to allow the site to use MIDI devices, as a small add-on to install:
allow it.

## An app stopped and the screen shows a reason. What now?

Enaga stopped the app and kept going. Press <kbd>OK</kbd> for the menu. If it happens again, tell the app's author
what the screen says; the [Apps page](pathname:///enaga/apps/) links each app's source, where you can report it.

## The menu says an app `NEEDS AN UPDATE`. What now?

The app was built for an older Enaga, from before a change in how apps and Enaga talk to each other (0.5.0 apps
on later releases, for example). Install its newer version from the [Apps page](pathname:///enaga/apps/), which
offers only builds that run on your Enaga. If there isn't one yet, its author has to build it again. Enaga 0.6.0
said `APP ABI MISMATCH` for this. The other messages are listed under
[When an app won't start](./menu.mdx#when-an-app-wont-start).

## Who makes Enaga?

An independent project, free software under the MIT licence, with its source on
[GitHub](https://github.com/seawaffle/enaga). It is not by, affiliated with or supported by Sonicware. Report
problems as GitHub issues; a photo of the STATUS page helps.
