---
slug: /owners/copying-apps
sidebar_position: 4
title: Copy apps by hand
---

<!-- SPDX-License-Identifier: MIT -->

An app is one file, `APP.ENA`. Each goes in its own folder under `/ENAGA/APPS` on the card:

```
/ENAGA/APPS/SYNTH/APP.ENA
/ENAGA/APPS/SAMPLER/APP.ENA
```

The folder's name is up to 8 letters, digits, `_` or `-`. It also names the app's own folder for its saved files,
`/ENAGA/DATA/SYNTH`, so keep the same name when you update an app. The name in the menu comes from the app itself.

To get the files onto the card, either:

- open **USB DRIVE** in Enaga's menu, and the card appears on your computer as a drive. Copy the folders, then
  eject the drive on the computer ([USB](./usb.md)); or
- take the card out and use a card reader.

Each app on the [Apps page](pathname:///enaga/apps/) has a **Download APP.ENA** link for this, for the release of
Enaga you choose. An app built for another release of Enaga doesn't start: the menu says why.
