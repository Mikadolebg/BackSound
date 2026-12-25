# BackSound

A PS4 homebrew that plays audio files in the background. The sound goes on
when the app is closed and while a game runs, and BackSound shows in the
quick menu like the system's own players.

![The app playing a file](docs/screenshots/app.png)

## Features

- MP3, AAC (`.aac`, `.m4a`), FLAC, Ogg Vorbis, Opus, WAV and MP2, decoded by
  the console's audio coprocessor (WAV needs no decoding)
- Play, pause, previous and next from the quick menu (hold the PS button),
  with the title and the position
- Files from `/data/BackSound` or from a `BackSound` folder on a USB drive
- A remote control page for a phone or a computer on the same network,
  which can also add files; an Android app,
  [BackSound Companion](https://github.com/Mikadolebg/BackSound-companion),
  finds the console and opens it
- A computer's microphone, sent from that page and heard on the console,
  even during a game
- 15 languages: English, French, German, Dutch, Spanish, Italian,
  Portuguese, Polish, Turkish, Russian, Simplified and Traditional Chinese,
  Japanese, Korean and Arabic

<p>
  <img src="docs/screenshots/settings.png" alt="The settings" width="49%">
  <img src="docs/screenshots/app-ar.png" alt="The app in Arabic" width="49%">
</p>

## Requirements

A jailbroken PS4 with GoldHEN. Written for firmware 10.50 and tested on it.

## Installation

1. Download the package from the
   [latest release](https://github.com/Mikadolebg/BackSound/releases/latest)
   and install it with GoldHEN's Package Installer.
2. Put audio files in `/data/BackSound` (over FTP or from the remote control
   page), or in a `BackSound` folder at the root of a USB drive.
3. Launch BackSound. It can be closed once a file plays.

## Controls

| Button | Action |
|---|---|
| ✕ | Play the selected file, or pause and resume the one playing |
| □ | Pause and resume |
| ○ | Stop |
| L1 / R1 | Previous / next file |
| L2 / R2 | Jump back / forward (10 s, set in the settings) |
| ← / → or left stick | Volume |
| Right stick up / down | Text size |
| R3 | Mute the computer's microphone |
| Right stick left / right | Volume of the computer's microphone |
| OPTIONS | Settings |

✕ and ○ swap on a console set to confirm with ○.

## Remote control page

Turn on **Settings → Remote control** and open the address it shows
(`http://<console address>:8080`) in a browser on the same network. The
page controls playback and the volume, and takes audio files dropped on it
or picked with **Add files**.

![The remote control page](docs/screenshots/page.png)

To hear a computer's microphone on the console, also turn on
**Settings → Computer microphone**, open `https://<console address>:8080`
on that computer, accept the browser's warning about the console's
certificate and press **Start the microphone**.

### BackSound Companion, the Android app

[BackSound Companion](https://github.com/Mikadolebg/BackSound-companion)
finds the consoles of the network whose remote control is on, shows them by
name and opens the one chosen, without an address to type. It also sends the
device's microphone or its own sound to the console, and goes on when the app
is left. Its APK is in
[its latest release](https://github.com/Mikadolebg/BackSound-companion/releases/latest).

## How it works

The package holds two programs: the app, and the service (`eboot2.bin`).
The app asks the system's audio server to run the service as its
companion, the way the server runs Spotify's. The service plays through
the server's background audio port, so it is heard during games and shows
in the quick menu. The audio coprocessor decodes the files (`sceAudiodec`,
and `sceAjm` for Opus), not the CPU; WAV needs no decoding. The app only
lists the files and sends commands. Both log to `/user/home/backsound/backsound.log`.

## Building

Run `build\build.bat` on Windows (through WSL) or `build/build.sh` on Linux.
The package is written to `out/`. The OpenOrbis toolchain and Mbed TLS come
from pinned sources (`build/pins.env`); what is missing is downloaded on the
first build.

| Command | Result |
|---|---|
| `build.sh test` | Host tests under AddressSanitizer, UBSan and ThreadSanitizer |
| `build.sh render` | Every screen of the app rendered into `out/renders/` |
| `build.sh save-toolchain` | The toolchain kept in `build/toolchain/` (about 5 GB), for offline builds |
| `build.sh fuzz [seconds]` | libFuzzer on the audio file readers (60 s by default) |

The renders need the console's fonts, which are not included: copy the
fonts listed in `tools/render/render.c` from `/preinst/common/font/` on the
console to `build/fonts/`.

## Translations

The texts are in `i18n/<code>.json`, English (`en.json`) being the
reference; a text a language lacks shows in English.
`python3 tools/i18n.py check` lists what each language lacks. A translation
keeps the `%d` and `%s` of the English text, in the same order. To add a
language, add it to `i18n/languages.json` and write its file.

## Credits

- Sandbox escape: [sleirsgoevy/ps4-libjbc](https://github.com/sleirsgoevy/ps4-libjbc),
  with the escape of [ps4-hamachi](https://github.com/Mikadolebg/ps4-hamachi)
- Toolchain: [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)
- TLS: [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache-2.0)
