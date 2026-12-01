---
slug: /developers/catalogue
sidebar_position: 4
title: Adding an app to the Apps page
---

<!-- SPDX-License-Identifier: MIT -->

The [Apps page](pathname:///enaga/apps/) lists apps from a catalogue in Enaga's repository. An app is listed by a
pull request that adds one small file. Enaga's build then makes the app **from your source**, at the commit you
name, for each release of Enaga: nobody uploads a binary, so what people install is exactly the code that was
reviewed, and every listed app is rebuilt when a new Enaga comes out.

What an app needs:

- its source in a public Git repository, under an open-source licence (the catalogue builds and hands out the
  binary);
- to build with the SDK's `build_app.py` without warnings, from a folder with its `.cpp` and `.c` files and
  optionally `icon.txt`;
- to start on the emulator without crashing. The build checks this, and takes the screenshot the page shows from
  it.

## The entry

`catalogue/NAME.json`, named after the app's folder on the card:

```json
{
  "name": "Grain Cloud",
  "folder": "GRAINS",
  "author": "Your Name",
  "licence": "MIT",
  "kind": "instrument",
  "summary": "Granular textures from a WAV file on the card.",
  "description": "A longer paragraph for the page: what it does and how to play it.",
  "source": {
    "repo": "https://github.com/you/grain-cloud",
    "commit": "4b825dc642cb6eb9a060e54bf8d69288fbee4904",
    "path": "."
  }
}
```

- `folder`: up to 8 letters, digits, `_` or `-`, the app's folder on the card and in `/ENAGA/DATA`. Keep it for
  the app's life, so its saved files carry over.
- `kind`: `instrument`, `tool`, `game` or `example`, for the page's filters.
- `source.commit`: the full commit hash to build. To publish a new version, open a pull request that changes it.
- `source.path`: the app's folder within the repository.

Enaga's own examples are entries too, with only a `path`: they're built from the same release's tree.

Each release from 0.4.0 on gets its own build of every app, for the newest three releases; an app that doesn't
build for an older release, because it uses something newer, is simply not offered for it. The pull request's
checks build your app with the current Enaga and start it on the emulator.

## Review

A maintainer reads the source before merging. Enaga already keeps an app's writes to its own folder, `/SAMPLES` and
`/RECORD`, but an app has the whole unit while it runs, so the review looks for anything an app shouldn't do, and
for code that hides what it does. The page shows each app's author and links its source.
