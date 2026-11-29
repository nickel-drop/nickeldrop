# NickelDrop add-on

The part of NickelDrop that runs inside the Kobo's own reading app (Nickel). NickelDrop needs it:
there are no NickelMenu items any more. Two builds: `Kobo.tgz` (Qt 6) for firmware 5.18 and
later, and `KoboRoot.tgz` (Qt 5) for 4.23 up to 5.0. The installer picks one.

- While Wi-Fi is on, it looks for things sent to the Kobo: when Wi-Fi comes on, every 4 minutes,
  every 20 seconds while a book is downloading, and every 5 seconds while a connect code is out.
- Books are added to the library, with a short notice at the bottom of the screen.
- For each link, it asks "Link sent to this Kobo": **Open** opens it in the Kobo's web browser,
  **Later** leaves it waiting on the NickelDrop screen. It asks once per link.
- **NickelDrop** in Nickel's **More** menu (above Help, next to Manage Mods) opens its screen,
  full screen like Nickel's settings pages: the browsers and apps that can send to this Kobo
  (**Remove**, with a confirmation), links and books waiting (with how long they wait, and
  **Download** for books), and **Connect a browser or app**, which shows a code on a page of its
  own for 5 minutes.
- When someone types that code, it asks **Allow "..." to send to this Kobo?** Nothing connects
  without Allow.

It doesn't turn Wi-Fi on, and it does nothing while the Kobo sleeps.

**Status: preview.** Tested on a Kobo Clara Colour with firmware 6.0. Other firmware, and the
Qt 5 build for 4.x, haven't been tried on a Kobo yet.

## How it works

It is a [NickelHook](https://github.com/nicoverbruggen/NickelHook/tree/qt6-support) mod: a library
that the reading app loads when it starts. It only starts `nickeldrop poll` (see `../nickeldrop`) and acts
on its answer; its screens run other `nickeldrop` commands (`manage`, `code`, `approve`, `remove`,
`open-link`, `drop-link`, `download`), each of which prints JSON. nickeldrop does all the network
work and the downloading, in its own process. The mod never waits on it.

From the reading app it uses three functions, the same ones the Qt6 NickelMenu fork uses on
6.x: looking for new books (`PlugWorkflowManager::sync`), the notice (`MainWindowController::toast`)
and the web browser (`BrowserWorkflowManager::openBrowser`). Each is optional, so on a firmware
without one, that part is skipped. The link dialog uses plain Qt widgets.

Opening a link takes it off the relay (`nickeldrop open-link`), then opens it in the browser.

## Turning it off and removing it

| On the Kobo, in `.adds/nickeldrop` | Effect |
|---|---|
| create an empty file `mod-off` | does nothing from then on, no restart needed; delete the file to turn it back on |
| create an empty file `uninstall-mod`, then restart | removes the mod |
| delete the whole folder, then restart | removes the mod and the rest of NickelDrop |

If the reading app stops while the mod is starting, NickelHook's failsafe takes the mod out by
itself. A full firmware update removes it too. Running the installer again puts it back,
because the mod writes its version and the firmware to `.adds/nickeldrop/mod-installed`.

## Building

It needs Docker (or Podman), so Linux, WSL or GitHub Actions:

```sh
sh mod/build.sh 6   # firmware 5.18 and later: dist/nickeldrop-Kobo.tgz
sh mod/build.sh 5   # firmware 4.23 up to 5.0: dist/nickeldrop-KoboRoot.tgz
```

It builds with pinned kobuild SDK images (`qt6-v0.5.3`, `qt5-v0.5.3`, as NickelModManager does)
and writes `dist/nickeldrop-version` for the installer. The GitHub workflow
builds both. `NickelHook/` is a copy of the `qt6-support` branch at
commit `0611c65` (MIT licence).

## Not verified on a device

- That Nickel's three functions behave on your firmware as they do for NickelMenu.
- How the dialogs and the NickelDrop screen look and react to taps on e-ink.
- How it gets on with plugging into a PC mid-download. NickelHook asks mods not to keep files open
  on the Kobo's storage. The mod itself doesn't, but nickeldrop's background download does, for as long
  as the download takes.

## Credits

The screens' look (`src/ui.cc`) and the way the More menu entry is added follow
[NickelModManager](https://github.com/nicoverbruggen/NickelModManager) by Nico Verbruggen (MIT licence).
Icons are drawn from [Lucide](https://lucide.dev)'s shapes (ISC licence).
