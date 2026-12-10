---
slug: /developers/publishing
sidebar_position: 4
title: Publishing an app
---

<!-- SPDX-License-Identifier: MIT -->

The [Apps page](pathname:///enaga/apps/) lists apps their authors publish on GitHub. Nobody at Enaga
approves or reviews them. You release your app from your own repository, and the page picks up each new release by
itself within about six hours.

What it takes:

1. Your app's source in a **public GitHub repository**.
2. An **`enaga-app.json`** at the top of the repository, describing the app.
3. The repository's **topic** set to `enaga-app`.
4. A **GitHub release** with the app attached as `<FOLDER>.ENA`. The workflow in the SDK's template builds and
   attaches it for you when you push a version tag.

## enaga-app.json

```json
{
  "enaga": "0.6.0",
  "apps": [
    {
      "folder": "GRAINCLOUD",
      "name": "Grain Cloud",
      "kind": "instrument",
      "summary": "Granular textures from a WAV file.",
      "description": "What it does and how to play it.",
      "path": ".",
      "thumbnail": "docs/screen.png",
      "licence": "MIT",
      "documentation": "https://someone.github.io/grain-cloud/"
    }
  ]
}
```

- **`enaga`**: the release of Enaga whose SDK builds the app. The page offers the app for that release and later
  ones with the same app interface (below).
- **`folder`**: the app's folder on the card (`/ENAGA/APPS/GRAINCLOUD`), which also names its data folder
  (`/ENAGA/DATA/GRAINCLOUD`). It can be up to 31 characters: capital letters, digits, `_` or `-`. Keep it for the
  app's whole life, so users' saved files carry over between versions. If two repositories use the same folder,
  the page keeps the one created first. Enaga's own apps' folders (`SYNTH`, `SAMPLER`) are taken.
- **`name`**: the name the menu and the page show, up to 23 characters. The release workflow builds the app with
  this name, and the page checks that the package carries it.
- **`kind`**: `instrument`, `tool`, `game` or `example`, for the page's filters.
- **`summary`**: one line, up to 120 characters. **`description`**: a paragraph, up to 1000.
- **`path`** (optional): the folder of the app's source in the repository, if it isn't the top.
- **`thumbnail`** (optional): a PNG in the repository, shown beside the app on the page (at 160 × 160). It must be
  at most 256 KiB, and 16 to 1024 pixels on a side. A screenshot of the app on the unit's screen works well:
  `enaga unit screen` takes one, and so does the [emulator](./emulator.md). Without a thumbnail, the page shows
  the app's menu icon, enlarged.
- **`build`** (optional): extra compiler flags for some of the app's files, per compiler (`gcc`, `cl6x`): see the
  API reference's [Building and installing an app](https://github.com/seawaffle/enaga/blob/main/docs/api.md#building-and-installing-an-app).
- **`files`** (optional): data files the app needs on the card, such as a sample pack or starter projects. Each is
  `{"path": "KITS/808 Kick.wav", "asset": "808-kick.wav"}`: on **Install** the page writes it to
  `/ENAGA/DATA/<FOLDER>/KITS/808 Kick.wav`, from the release asset named `808-kick.wav`. Add `"source":
  "data/kick.wav"`, a file in the repository, and the release workflow attaches it for you; otherwise attach the
  asset to the release yourself. Up to 64 files, 16 MiB each and 32 MiB together. Paths are plain ASCII, without
  `\ : * ? " < > |`. **A file already on the card is kept**, so a user's edited copy of a starter project is never
  overwritten: to ship a changed file, give it a new path. **Try it** writes no files, so an app that can't start
  without them should say so on its screen.
- **`licence`** (optional): if you don't give one, the page shows the licence GitHub detects in the repository.
- **`documentation`** (optional): a link to your app's manual or guide for users, such as a page in your
  repository or your own site. It must start with `https://`. The page shows it as **documentation** beside the
  source link. Anything users need on the unit itself, the app shows on its own screens.

One repository can publish several apps: list each in `apps`.

Check the file, and the thumbnails it names, with the SDK, in the app's folder:

```sh
enaga release --check
```

## Releasing

The SDK's `template/` holds a GitHub Actions workflow, `.github/workflows/release.yml`. If you started from the
template, it's already in your repository; otherwise copy it in. On every tag starting with `v`, it:

1. downloads the SDK and the toolchain of the Enaga release that `enaga` names;
2. builds every app in `enaga-app.json` with `tools/release_app.py`;
3. attaches each to the tag's GitHub release as `<FOLDER>.ENA`, with the data files that have a `source`, creating
   the release if there isn't one.

It builds with GCC only. If your app has `.ti.c` files, [add cl6x to it](./cl6x.md#when-you-publish).

So publishing a version is:

```sh
git tag v1.0.0
git push --tags
```

Then set the topic once: on the repository's GitHub page, the gear beside **About**, then add `enaga-app` under
**Topics**.

You can also build and release by hand: `enaga release` (without `--check`) writes `dist/<FOLDER>.ENA`, and you
attach those files to a release yourself. The page reads only the **latest** release: the one GitHub marks as
Latest, never a pre-release or a draft. So you can try a pre-release out before it goes on the page.

## What the page checks

Every six hours, the page's job looks at every repository with the topic. It reads `enaga-app.json` as it is at
the latest release's tag, and checks for each app:

- that the release has `<FOLDER>.ENA`, and that it is an intact Enaga package (its header, size and CRC) named as
  `name` says;
- that it runs on at least one of the releases of Enaga the page offers apps for (the newest three);
- the thumbnail's format and size;
- that every data file in `files` is attached to the release, within the sizes above.

An app that passes is listed. The page keeps a copy of the package, and of its data files, to send to the unit from
the browser, and its
**Download** link goes to your release. An app that doesn't pass isn't listed, and the reason is in the page's
list file, [`apps/builds/index.json`](pathname:///enaga/apps/builds/index.json), under `skipped`. Look for your
repository's name there if your app doesn't appear.

## The Try page

The page's job also compiles each listed app from its source, at the release's tag, to WebAssembly, and the
[Try page](pathname:///enaga/try/) plays it in the browser with no unit. You have nothing to attach. The whole folder
named by `path` is built, as `build_app.py` builds it, so this works by itself when that folder builds as it is in
the repository. If your own script puts the source together first, name the folders it takes in Enaga's
[`catalogue/web.json`](https://github.com/seawaffle/enaga/blob/main/catalogue/web.json) with a pull request.

- The compiler is Clang, with the newest Enaga headers: C6000 inline assembly and intrinsics don't compile, and
  neither does an app that needs a build script of its own or switches stacks. Of the manifest's `build` flags, only GCC's `-D` ones are used.
- The job then runs the app for five seconds of sound with nothing pressed, its data files on the card.
- An app that doesn't compile, or that crashes or stops in that run, stays on the Apps page without its Try link. The list file gives the reason, under
  `web_skipped`.
- To try your app this way yourself, with Emscripten installed, run this in a clone of Enaga:
  `python3 -B tools/web.py ~/my-app --serve`.

## Which releases of Enaga it runs on

An app is built against Enaga's **app interface**, the table of functions Enaga gives it, numbered
`ENAGA_ABI_VERSION` in `include/enaga/abi.h` and stamped in the package. New functions are only ever added at the
end of the table, so an app built with one release's SDK runs on that release and every later one with the same
interface number. An app that needs functions the Enaga on the unit doesn't have yet refuses to start.
If a release ever has to change the table in another way, the number goes up, and apps need building again with
that release's SDK: set `enaga` to it and tag a new version.

## Reviews, and removal

Nobody reviews apps before the page lists them, and the page says so. Enaga already keeps an app's writes to its
own folder, `/SAMPLES` and `/RECORD`, but while an app runs it has the whole unit. So:

- link your source (the page does it for you), and keep the repository public;
- write what your app does to the card in its description if it touches anything beyond its own folder.

A repository that publishes something harmful or abusive is taken off the page by a pull request to Enaga's
[`catalogue/blocklist.json`](https://github.com/seawaffle/enaga/blob/main/catalogue/blocklist.json). That is the
only step anyone at Enaga takes, and only after the fact.
