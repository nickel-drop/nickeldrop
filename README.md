# NickelDrop for Kobo

[NickelDrop](https://nickel-drop.github.io) sends books, articles and links to a Kobo e-reader
from any browser. This repository is the part that runs on the Kobo:

- **The program** (`nickeldrop/`, Go): it collects what's waiting on the Kobo's
  [relay](https://github.com/nickel-drop/relay), saves books, turns links into articles, and
  manages the browsers and apps that can send to the Kobo.
- **The add-on** (`mod/`, C++): it runs inside the Kobo's own reading app (Nickel). It runs the
  program while Wi-Fi is on, adds books to the library, asks about links, and puts **NickelDrop**
  in the **More** menu. See [mod/README.md](mod/README.md).

To install it on a Kobo, use the web installer at <https://nickel-drop.github.io/install.html>,
in Chrome or Edge on a computer. It takes the files from this repository's
[releases](https://github.com/nickel-drop/nickeldrop/releases) and checks each one before
writing it.

## Which Kobos

The add-on comes in two builds, and the installer picks the right one from the firmware version
in `.kobo/version`:

| Firmware | Package | Tested |
|---|---|---|
| 6.x | `Kobo.tgz` (Qt 6) | a preview, tested on a Kobo Clara Colour with firmware 6.0 |
| 5.18 and later 5.x | `Kobo.tgz` (Qt 6) | not tested |
| 4.23 up to 5.0 | `KoboRoot.tgz` (Qt 5) | not tested |

Other firmware can't run NickelDrop: update the Kobo first.

## On the Kobo

| Where | What it is |
|---|---|
| `.adds/nickeldrop/nickeldrop` | the program |
| `.adds/nickeldrop/setup.json` | written by the installer: the relay, and a one-time setup token |
| `.adds/nickeldrop/device.json` | the Kobo's own keys, made on the Kobo when it first claims its account |
| `.adds/nickeldrop/state/` | downloads in progress, what the add-on has shown, a log |
| `.adds/nickeldrop/mod-installed` | written by the add-on: its version and the firmware, for the installer |
| `Sent from PC/` | where books are saved; the reading app adds them to the library |

The Kobo owns its account: it holds the signing key, and only it can allow or remove the
browsers and apps that send to it. Every request to the relay is signed.

## How it works

- The add-on runs `nickeldrop poll` now and then while Wi-Fi is on. The program answers in JSON
  and starts downloads in the background (`nickeldrop worker`); the next poll reports them.
- Books are downloaded into `.adds/nickeldrop/state` first and only moved into **Sent from PC**
  when complete, so the reading app never sees half a book. A download that breaks off stays on
  the relay.
- A link sent as an article is fetched on the Kobo and saved as an EPUB.
- The add-on's screens run other commands (`manage`, `code`, `approve`, `remove`, `open-link`,
  `drop-link`, `download`), each of which prints JSON.

It never writes to the reading app's database (`KoboReader.sqlite`).

## Firmware updates

A full firmware update replaces the system partition, which removes the add-on. Everything in
`.adds/nickeldrop` stays. Run the installer again to put the add-on back: it shows that an update
is needed.

## Removing it

Create an empty file `.adds/nickeldrop/uninstall-mod` and restart the Kobo, then delete
`.adds/nickeldrop`.

## Building

- **The program:** `sh build.sh` (or `build.ps1` on Windows) builds `dist/nickeldrop`. It needs
  [Go](https://go.dev/dl/).
- **The add-on:** `sh mod/build.sh 6` and `sh mod/build.sh 5` build `dist/nickeldrop-Kobo.tgz` and
  `dist/nickeldrop-KoboRoot.tgz`. They need Docker or Podman, so Linux, WSL or GitHub Actions.

The [Build workflow](.github/workflows/build.yml) builds all three on every push. Pushing a tag
like `v0.4.6` (the program's version in `nickeldrop/main.go`) makes a release with the files.

For testing on a computer: build normally (`go build` in `nickeldrop/`) and set
`NICKELDROP_HOME` to a folder standing in for `.adds/nickeldrop`. Books then land two folders up,
in `Sent from PC`.

## Not verified on a device

- That a program started from the Kobo's storage keeps running in the background after the
  poll that started it ends (it starts in its own session for that).
- Old Kobos: the program is built with a Go version that needs Linux 3.2 or later. Some older
  Kobos run 2.6.35 or 3.0.35, where it may not start at all.

## Licence

MIT, see [LICENSE](LICENSE). Code from other projects is listed in
[THIRD-PARTY.md](THIRD-PARTY.md). NickelDrop is an independent project, not made or endorsed
by Rakuten Kobo.
