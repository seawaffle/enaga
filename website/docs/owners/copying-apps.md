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

The folder's name is up to 31 capital letters, digits, `_` or `-`. It also names the app's own folder for its saved files,
`/ENAGA/DATA/SYNTH`, so keep the same name when you update an app. The name in the menu comes from the app itself.

To get the files onto the card, either:

- open **USB DRIVE** in Enaga's menu, and the card appears on your computer as a drive. Copy the folders, then
  eject the drive on the computer ([USB](./usb.md)); or
- take the card out and use a card reader.

Each app on the [Apps page](pathname:///enaga/apps/) has a **Download** link for this, to the author's release, for
the release of Enaga you choose. Save it as `APP.ENA` in the app's folder. An app built for a newer release of Enaga
than yours doesn't start.
