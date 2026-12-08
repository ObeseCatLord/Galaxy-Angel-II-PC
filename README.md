# Galaxy Angel II PC

**English** | [日本語](README.ja.md)

[![CI](https://github.com/ObeseCatLord/galaxy-angel-2-pc/actions/workflows/ci.yml/badge.svg)](https://github.com/ObeseCatLord/galaxy-angel-2-pc/actions/workflows/ci.yml)

<p align="center">
  <img src="docs/images/battle-ultrawide-en.png" width="100%" alt="A battle in Eigou Kaiki no Toki on a 3440x1440 ultrawide display, in English">
</p>
<p align="center"><sub>A battle on a 3440x1440 ultrawide display: borderless fullscreen at the display's own shape, the wider 3D view drawn with its own detail (not stretched), and the HD battle graphics.</sub></p>
<p align="center">
  <img src="docs/images/battle-en.png" width="56%" alt="A battle in Eigou Kaiki no Toki in 16:9 widescreen, in English">
  <img src="docs/images/story-en.png" width="42%" alt="A story scene in Eigou Kaiki no Toki, in English">
</p>
<p align="center"><sub>Eigou Kaiki no Toki in English at 4x internal resolution with Anime4K and debanding, menus and HUD in sharp pixels: a battle in 16:9 widescreen, and a story scene.</sub></p>
<p align="center">
  <img src="docs/images/vr-story-en.png" width="40%" alt="VR: a story scene on the big screen, floating in the game's space skybox">
  <img src="docs/images/vr-table-en.png" width="58%" alt="VR: the round holographic battle table inside the battle's own sky, with the game's ship models, unit discs, holographic hands and the HUD floating as holograms">
</p>
<p align="center"><sub>In VR: story scenes play on a big screen in the game's own space skybox; battles are a round holographic table in the battle's own sky, with the game's ship models on it, played with your hands (the HUD floats around it as holograms).</sub></p>

A native PC port of the Galaxy Angel II trilogy for the PlayStation 2:
*Zettai Ryouiki no Tobira*, *Mugen Kairou no Kagi* and *Eigou Kaiki no Toki*.
It is built with [PS2Recomp](https://github.com/ran-j/PS2Recomp) static
recompilation and runs on Windows and Linux (x86-64 and ARM64).

**You need your own disc images** of the Japanese releases (five discs). No
game data is included.

## Playing

1. Download the installer for your system and run it:
   [Windows](https://github.com/ObeseCatLord/galaxy-angel-2-pc/releases/latest/download/galaxy-angel-2-pc-installer-windows-x86_64.exe) ·
   [Linux x86-64](https://github.com/ObeseCatLord/galaxy-angel-2-pc/releases/latest/download/galaxy-angel-2-pc-installer-linux-x86_64) ·
   [Linux ARM64 / Steam Frame](https://github.com/ObeseCatLord/galaxy-angel-2-pc/releases/latest/download/galaxy-angel-2-pc-installer-linux-arm64).
   It installs the newest release, adds the game to the Start menu or the
   application menu, and later updates it (run it again, or the
   **Galaxy Angel II PC Updater** shortcut). On Linux, make the download
   executable first (`chmod +x galaxy-angel-2-pc-installer-*`, or in the
   file's properties). Prefer no installer? Download the archive for your
   system from [Releases](../../releases) and extract it; it holds the same
   updater (`ga2-installer`).
2. Run `ga2` (`ga2.exe` on Windows), or **Galaxy Angel II PC** from the menu.
3. Drag your `.iso` files onto the window (or put them in the `isos` folder
   of the data folder), then pick a game.

You need a GPU with Vulkan 1.3. From 0.11.0 the install is portable: saves, settings and
caches stay in the `data` folder next to `ga2`, so deleting the folder removes
everything. Every option is also a command-line flag (`ga2 --help`, 0.11.0), and
`ga2 game.iso` goes straight into a game. Details, all options and the VR
guide are in [docs/PLAYING.md](docs/PLAYING.md).

## Features

- One launcher for all three games. Discs change automatically, and saves
  carry over between the games as on the PS2.
- 2x and 4x internal resolution, widescreen up to 21:9 (the 3D scenes show
  more to the sides), and frame rates up to 240 fps at the original game
  speed.
- Keyboard, gamepad and full mouse play, including battles. Button prompts
  match the device you're using.
- **Detailed fleet view** is an optional tactical battle view inspired by the
  original Galaxy Angel PC trilogy. It shows the live battle's animated ship
  models while you pan, zoom, follow units, and give orders on desktop or in
  VR. Choose **Options → Tactical battle view → Detailed fleet view**, then
  start the game. **Standard** is the default. On desktop, pan with WASD and
  choose **Tactical mouse controls → RTS** for left-click select and
  right-click orders.
  [Battle controls](docs/PLAYING.md#detailed-fleet-view)
- Hold Ctrl to skip messages, Esc skips movies.
- **English translation included:** choose English in Options > Language.
  Story, names, menus, battles and the translated pictures all switch.
  Other translations install as language packs
  ([docs/LANGUAGE_PACKS.md](docs/LANGUAGE_PACKS.md)).
- Mods: replacement files and HD textures ([docs/MODDING.md](docs/MODDING.md)).
- Filters for the 2D art (Smooth, Anime4K, sharp pixels), debanding, and the
  PS2 dither turned off. HD battle graphics at 2x and 4x: the battle HUD's
  rings, arrows, stars and digits redrawn as sharp shapes, its panels and
  portraits upscaled (Settings > HD battle graphics; Off for the originals).
  Menus, windows and the HUD keep their original pixels, crisp (Settings >
  Menus and HUD: Sharp pixels, or Anime4K).
- Cheats menu (F1) and an in-game settings menu (F2).
- VR through OpenXR (SteamVR, Monado), with full motion controls: point at
  anything with a controller and pull the trigger to click it (menus, choices,
  the story), and play battles with your hands. The game is shown on a big
  screen, and the 3D scenes are drawn in stereo around you. Battles are played
  on a round holographic battle table in front of you, inside the battle's
  own sky, with the game's own ship models standing on it, and motion controls: hold
  your hand over a unit and pull the trigger to select it, drag to a spot or
  an enemy and let go to move or attack, grab the map to move it, both hands
  to zoom and turn it. The battle HUD floats around the table as separate
  holograms. Holographic hands follow your real fingers where the headset tracks
  them. Bare-hand gestures support pointing, menus and the battle table
  through OpenXR hand tracking. See the setup for native and streamed Steam
  Frame play with UmeFrame and for Quest 3 streaming in the
  [hand tracking guide](docs/PLAYING.md#controller-free-hand-tracking). A built-in VR guide teaches the controls (replay it in Settings),
  and the game's own tutorial shows the VR gestures.
- Native ARM64 build for the Steam Frame, flat or in VR
  ([docs/STEAM_FRAME.md](docs/STEAM_FRAME.md)).

## Controls

| PS2 | Keyboard | Mouse |
| --- | --- | --- |
| D-pad | Arrows / WASD | wheel (menus) |
| Circle (confirm) | Enter, C | left click |
| Cross (cancel) | X, Space | right click |
| Square / Triangle | Z / V | |
| L1 / R1 | Q / E | |
| L2 / R2 | Left / Right Shift | |
| L3 / R3 | R / F | back / forward button (battles) |
| Start | P | |
| Select (system menu) | Tab | middle click |

Gamepads use their usual layout. Other keys:

| Key | Does |
| --- | --- |
| Ctrl (hold) | skip messages |
| Esc | skip a movie |
| F1 | cheats |
| F2 | settings |
| F11, Alt+Enter | fullscreen |

Menus follow the mouse pointer. The mouse controls in battles are listed in
[docs/PLAYING.md](docs/PLAYING.md#playing-with-the-mouse).

### VR controllers

| PS2 | Quest, Rift, Pico, Reverb G2 | Index | Steam Frame |
| --- | --- | --- | --- |
| Circle / Cross | A / B | right A / B | B / A |
| Square / Triangle | X / Y | left A / B | X / Y |
| D-pad, left stick | left stick | left stick | left stick, D-pad |
| Right stick | right stick | right stick | right stick |
| L1 / R1 | grips | grips | bumpers |
| L2 / R2 | right stick left / right | right stick left / right | grips |
| L3 / R3 | stick clicks | stick clicks | stick clicks |
| Start | tap Menu | tap left trackpad (press hard) | tap Menu |
| Select | hold Menu | right trackpad (press hard), or hold the left one | View, or hold Menu |
| Point and click | trigger | trigger | trigger |

- **Recentre the screen:** hold L1 and R1 together for a second (both grips;
  both bumpers on the Steam Frame).
- **Cheat menu:** click both sticks. Its **Settings** row has the options.
- **Rebinding:** every PS2 button is its own action, so SteamVR's binding
  screen can change any of them.
- **Windows Mixed Reality and Vive wands:** clicking the right trackpad
  presses Circle, Cross, Square or Triangle by direction. Vive wands have no
  L2, R2 or right stick.

More in [docs/PLAYING.md](docs/PLAYING.md#vr).

## Building

These steps are for Linux. Windows builds are cross-compiled from
Linux (see `tools/ci/build-windows-release.sh`).

You need: clang, CMake, Ninja, Python 3, git, the FFmpeg and Vulkan
development packages, and the X11 development libraries raylib uses.

```bash
git clone --recursive https://github.com/ObeseCatLord/galaxy-angel-2-pc
cd galaxy-angel-2-pc

# The patched PS2Recomp and paraLLEl-GS go into private/ (git-ignored).
tools/make_runtime_tree.sh
tools/fetch_parallel_gs.sh

# Build the recompiler (downloads its dependencies once).
python3 tools/ga2.py setup

# Put each disc image in its own folder:
#   private/discs/zettai/   private/discs/mugen-1/   private/discs/mugen-2/
#   private/discs/eigou-1/  private/discs/eigou-2/
python3 tools/ga2.py import
python3 tools/ga2.py analyze
python3 tools/ga2.py generate
python3 tools/ga2.py build

python3 tools/package.py private/build/ga2-runtime dist
```

Use a new or empty output directory. `dist/` then holds the same folder as a release. A full build takes about
an hour on 16 cores.

The [CI workflow](.github/workflows/ci.yml) builds and tests the recompiler,
runtime and launcher on Linux x86-64, Linux ARM64 and Windows on every push.
For portable Linux builds (glibc 2.31 and up), use
`tools/ci/build-linux-release.sh` on Ubuntu 20.04.

## License

The port's code is licensed under the [GNU GPL v3](LICENSE), like PS2Recomp.
Galaxy Angel II is © Broccoli. This project is not affiliated with Broccoli
or Sony.
