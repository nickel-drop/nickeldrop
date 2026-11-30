<div align="center">

# NickelDrop for Kobo

**Send books, articles and links to your Kobo e-reader from any browser, and books from calibre.**

[![Open NickelDrop](https://img.shields.io/badge/OPEN_NICKELDROP-nickel--drop.github.io-2b6cb0?style=for-the-badge)](https://nickel-drop.github.io)

[![Release](https://img.shields.io/github/v/release/nickel-drop/nickeldrop?style=flat-square)](https://github.com/nickel-drop/nickeldrop/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-green?style=flat-square)](LICENSE)
[![Built with Go](https://img.shields.io/badge/program-Go-00ADD8?style=flat-square)](https://go.dev)
[![Add-on: C++](https://img.shields.io/badge/add--on-C%2B%2B-555?style=flat-square)](mod/README.md)

[Install](https://nickel-drop.github.io/install.html) &nbsp;|&nbsp;
[Releases](https://github.com/nickel-drop/nickeldrop/releases) &nbsp;|&nbsp;
[Relay](https://github.com/nickel-drop/relay) &nbsp;|&nbsp;
[calibre plugin](https://github.com/nickel-drop/calibre-plugin) &nbsp;|&nbsp;
[Add-on docs](mod/README.md)

</div>

---

[NickelDrop](https://nickel-drop.github.io) sends books, articles and links to a Kobo e-reader
from any browser. This repository is the part that runs on the Kobo.

| Component | Language | What it does |
|---|---|---|
| **The program** (`nickeldrop/`) | Go | Collects what's waiting on the Kobo's [relay](https://github.com/nickel-drop/relay), saves books, turns links into articles, and manages the browsers and apps that can send to the Kobo. |
| **The add-on** (`mod/`) | C++ | Runs inside the Kobo's own reading app (Nickel). It runs the program while Wi-Fi is on, adds books to the library, asks about links, and puts **NickelDrop** in the **More** menu. See [mod/README.md](mod/README.md). |

## Installation

Use the web installer, in Chrome or Edge on a computer:

> **<https://nickel-drop.github.io/install.html>**

It takes the files from this repository's
[releases](https://github.com/nickel-drop/nickeldrop/releases) and checks each one before
writing it.

## Ways to send

| From | How |
|---|---|
| **A browser**, on a computer or phone | Open <https://nickel-drop.github.io> and connect with the code the Kobo shows. |
| **calibre** 8.0 or later | The [NickelDrop plugin for calibre](https://github.com/nickel-drop/calibre-plugin) adds **Send to Kobo**, with calibre's covers and titles, and turns EPUB into KEPUB. It connects with a code too. |

## Supported Kobos

The add-on comes in two builds, and the installer picks the right one from the firmware version
in `.kobo/version`.

| Firmware | Package | Tested |
|---|---|---|
| 6.x | `Kobo.tgz` | Yes, on a Kobo Clara Colour with firmware 6.0 |
| 5.18 and later 5.x | `Kobo.tgz` | Not tested |
| 4.23 up to 5.0 | `KoboRoot.tgz` | Not tested |

Other firmware can't run NickelDrop. Update the Kobo first.

## On the Kobo

| Where | What it is |
|---|---|
| `.adds/nickeldrop/nickeldrop` | The program |
| `.adds/nickeldrop/setup.json` | Written by the installer: the relay, and a one-time setup token |
| `.adds/nickeldrop/device.json` | The Kobo's own keys, made on the Kobo when it first claims its account |
| `.adds/nickeldrop/state/` | Downloads in progress, what the add-on has shown, a log |
| `.adds/nickeldrop/mod-installed` | Written by the add-on: its version and the firmware, for the installer |
| `Sent from PC/` | Where books are saved; the reading app adds them to the library |

The Kobo owns its account: it holds the signing key, and only it can allow or remove the
browsers and apps that send to it. Every request to the relay is signed.

## How it works

1. The add-on runs `nickeldrop poll` now and then while Wi-Fi is on. The program answers in JSON
   and starts downloads in the background (`nickeldrop worker`); the next poll reports them.
2. Books are downloaded into `.adds/nickeldrop/state` first and only moved into **Sent from PC**
   when complete, so the reading app never sees half a book. A download that breaks off stays on
   the relay.
3. A link sent as an article is fetched on the Kobo and saved as an EPUB.
4. The add-on's screens run other commands (`manage`, `code`, `approve`, `remove`, `open-link`,
   `drop-link`, `download`), each of which prints JSON.

NickelDrop never writes to the reading app's database (`KoboReader.sqlite`).

## Firmware updates

A full firmware update replaces the system partition, which removes the add-on. Everything in
`.adds/nickeldrop` stays. Run the installer again to put the add-on back: it shows that an update
is needed.

## Removing it

1. Create an empty file `.adds/nickeldrop/uninstall-mod`.
2. Restart the Kobo.
3. Delete `.adds/nickeldrop`.

## Building

| Target | Command | Requires |
|---|---|---|
| The program | `sh build.sh` (or `build.ps1` on Windows) builds `dist/nickeldrop` | [Go](https://go.dev/dl/) |
| The add-on | `sh mod/build.sh 6` and `sh mod/build.sh 5` build `dist/nickeldrop-Kobo.tgz` and `dist/nickeldrop-KoboRoot.tgz` | Docker or Podman (Linux, WSL or GitHub Actions) |

The [Build workflow](.github/workflows/build.yml) builds all three on every push. Pushing a tag
like `v0.4.6` (the program's version in `nickeldrop/main.go`) makes a release with the files.

**Testing on a computer:** build normally (`go build` in `nickeldrop/`) and set
`NICKELDROP_HOME` to a folder standing in for `.adds/nickeldrop`. Books then land two folders up,
in `Sent from PC`.

## Licence

MIT, see [LICENSE](LICENSE). Code from other projects is listed in
[THIRD-PARTY.md](THIRD-PARTY.md).

<sub>NickelDrop is an independent project, not made or endorsed by Rakuten Kobo.</sub>
