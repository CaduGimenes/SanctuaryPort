<p align="center">
  <img src="launcher-rust/assets/sanctuaryport-logo.png" alt="SanctuaryPort" width="560">
</p>

<h1 align="center">SanctuaryPort</h1>

<p align="center">
  <b>A native PC port of Diablo III: Reaper of Souls – Ultimate Evil Edition (PS4)</b>
</p>

<p align="center">
  <a href="https://github.com/CaduGimenes/SanctuaryPort/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/CaduGimenes/SanctuaryPort"></a>
  <a href="https://github.com/CaduGimenes/SanctuaryPort/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/CaduGimenes/SanctuaryPort/total"></a>
  <a href="LICENSE"><img alt="License: GPL-2.0-or-later" src="https://img.shields.io/badge/license-GPL--2.0--or--later-blue"></a>
</p>

<p align="center">
  <a href="https://recomplauncher.com/game/sanctuaryport"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
</p>

<p align="center">
  <a href="https://buymeacoffee.com/cadugimenek"><img alt="Buy me a coffee" src="https://img.shields.io/badge/Buy%20me%20a%20coffee-FFDD00?style=for-the-badge&logo=buymeacoffee&logoColor=black" height="40"></a>
</p>

---

SanctuaryPort runs the PlayStation 4 version of **Diablo III** natively on Windows and Linux,
Steam Deck included. The game's own x86-64 code runs directly on your processor: there is no CPU
emulation. A runtime stands in for the PS4 system libraries, and the PS4's graphics commands are
translated to Vulkan by a video core derived from [shadPS4](https://github.com/shadps4-emu/shadPS4).

> [!IMPORTANT]
> **SanctuaryPort is the port only — the game is not included and is not distributed here.**
> This repository and its releases hold the runtime that runs the PS4 code, the graphics
> translation layer and the launcher. No Diablo III files (executables, data, PKGs, keys or
> artwork) are part of the source or of any download, and none will be provided. To play, you
> need your own copy of the game, dumped from a PS4 you own.
>
> This project is not affiliated with or endorsed by Blizzard Entertainment or Sony Interactive
> Entertainment. Diablo is a trademark of Blizzard Entertainment, Inc. PlayStation and PS4 are
> trademarks of Sony Interactive Entertainment Inc. Cheats and offline seasons only change your
> local game: nothing connects to Blizzard or Sony servers.

## Contents

[Requirements](#requirements) · [Quick start](#quick-start) · [Features](#features) ·
[Controls](#controls) · [Known issues](#known-issues) · [Troubleshooting](#troubleshooting-and-reporting-problems) ·
[Command line](#command-line) · [Building](#building-from-source) · [Contributing](#contributing) ·
[Credits](#credits) · [License](#license)

## Requirements

- **Processor:** 64-bit x86 (Intel or AMD) with AVX, SSE4.2 and POPCNT, which in practice means an
  Intel Core of the 2nd generation (Sandy Bridge) / AMD FX or newer. ARM processors and macOS cannot
  run the game.
- **Graphics card:** Vulkan 1.3 with up-to-date drivers (NVIDIA, AMD or Intel).
- **System:** Windows 10 or 11, or Linux with glibc 2.39 or newer (SteamOS, Ubuntu 24.04+,
  Debian 13, Fedora 40+...) and `python3`.
- **Game:** your own dump of one of these releases of *Reaper of Souls – Ultimate Evil Edition*:
  Brazil (CUSA00243), US (CUSA00242) or Europe (CUSA00433 / CUSA00434). The base game (1.00) runs
  on its own. With its update (1.46 or 1.47, the **Eternal Collection**: client 2.7.6 / 2.7.7) you
  also get the Necromancer, the add-ons and everything listed as needing the update below.

## Quick start

### 1. Download

Get the latest build from the [Releases](https://github.com/CaduGimenes/SanctuaryPort/releases):

- **Windows:** `SanctuaryPort-windows.zip`. Extract it and open `SanctuaryPort.exe` (Python comes
  inside the folder; see `README-Windows.txt`). It is portable: saves, settings and logs stay in the
  extracted folder. To keep them apart from the program, create a `SanctuaryPort-data` folder next to
  `SanctuaryPort.exe`; its first start copies the saves and settings you had.
- **Linux:** `SanctuaryPort-linux-x86_64.AppImage`. Make it executable and run it. Saves and
  settings go to `~/.local/share/sanctuaryport`, or into a `SanctuaryPort-data` folder next to the
  AppImage if you create one (portable mode). `SanctuaryPort-linux-x86_64.tar.gz` is the same
  thing as a plain folder: extract it and run `SanctuaryPort` inside (portable).
- **RecompLauncher:** install it from the badge above. Settings, saves and logs stay in the game's
  `recompdata` folder (details in [docs/DIABLO3.md](docs/DIABLO3.md#data-folders)).

> [!NOTE]
> Paths below such as `user/savedata/` or `user/last_run.log` are inside this **data folder**. The
> launcher opens it with **Advanced → Files → Port folder**.

### 2. Install your game

1. Dump Diablo III from your own PS4 as PKG files: the base game and, if you have them, its update
   and add-ons. This project does not provide the game or help obtaining it.
2. In the launcher, open **Game** and choose **Install from PKG** with the game, its update and
   add-ons. They go to a games folder you choose (by default `~/Games/PS4`, on Windows
   `%USERPROFILE%\Games\PS4`): the game to `<TITLE_ID>`, the update to `<TITLE_ID>-UPDATE` and the
   add-ons to `addcont/`. The launcher sets the folders for you.
3. Already have an extracted dump? Point **Game** at the folder that holds `eboot.bin`. Keep the
   game and its update in separate folders: the port reads the update over the game in place,
   without copying anything (microSD cards work too). The base game is never changed.

### 3. Play

Press **PLAY** in the launcher. Gamepads (Xbox, DualSense, DualShock 4, anything SDL recognises)
work out of the box; keyboard and mouse too (see [Controls](#controls)). `Insert` (or R3 + L2) opens
the port's menu in game, and `F12` takes a screenshot into `user/screenshots/`.

To quit, use the game's own **Main Menu → Quit** (below *More*): it asks first and lets an autosave
in progress finish. *More* no longer lists *Import Save*, which needs PlayStation Network and
would erase every hero.

### Steam Deck and Steam

Use the Linux AppImage. In the launcher, **Advanced → Add to Steam** adds a shortcut with artwork
that starts the game directly (`--play`); then launch it from Game Mode. On Windows, the same
shortcut uses `Play SanctuaryPort.exe`, which starts the game without a console window.

## Features

✅ works · 🧪 experimental · ❌ not available. More detail in [docs/DIABLO3.md](docs/DIABLO3.md).

| Feature | Notes |
|---|---|
| ✅ Campaign, adventure mode, saving and *Continue* | saves in `user/savedata/`, backed up on every start; how far the campaign has been confirmed: [Road to 1.0](https://github.com/CaduGimenes/SanctuaryPort/issues/30) |
| ✅ Install straight from your PKG files | in the launcher, no external tools; the games folder can be chosen |
| ✅ Add-ons (DLC) | from your own add-on packages; they need update 1.46 or later (the launcher warns otherwise) |
| ✅ Languages | whatever your dump ships (English, French, Spanish, Portuguese, German, Italian, Polish, Russian...) |
| ✅ **Local co-op for up to 4 players** | one more player per gamepad; optional full effects for 2+ players |
| ✅ Player profiles | each with its own saves and name |
| ✅ **Button icons** | Xbox buttons, or your keyboard and mouse keys, in the game's prompts and HUD |
| ✅ **Trophies** | an on-screen notice as you earn them, and a Trophies page in the launcher |
| ✅ **Offline seasons** | seasonal heroes, the Season Journey, community events and The Darkening of Tristram |
| ✅ Render resolution 480p–4K | ultrawide 21:9 / 32:9 and 16:10 (Steam Deck 1280x800), the camera widened to fit |
| ✅ Frame rate 30–240 | the game's speed stays the same; smooth character motion above 60 FPS; VRR and gamescope friendly |
| ✅ Upscaling and sharpening | FSR 1, FSR 3 and RCAS sharpening |
| 🧪 FSR 4 / FSR 4 Lite (Windows) | needs AMD's FidelityFX SDK DLLs next to the game (not shipped); FSR 3 is used without them |
| ✅ FXAA, GTAO, MSAA 2x / 4x | anti-aliasing and ambient occlusion options; MSAA 4x costs about a quarter of the FPS |
| ✅ PC camera zoom, farther zoom | the PC version's camera distance, or further back (farther zoom needs update 1.46+) |
| ✅ Effects options | turn off the target outline or the hit flash |
| ✅ Cosmetics of other console editions | a pet, wings, a portrait frame and an armor look already in your data (saves backed up first) |
| ✅ Story order | optional: the Mystic joins only from Act V |
| 🧪 *A New Dawn* after Act IV | optional: plays Act IV's ending cinematic, which the console version skips |
| 🧪 Cheats | optional, off by default: movement speed +25%, auto pickup, Kanai's Cube keeps materials, all difficulties, infinite health and resource, no durability loss, gold never spent, monster density x2/x3/x5, legendary drop rate x2/x5/x10, permanent Nephalem Glory, Development Hell and Quality Well |
| 🧪 LAN play | the game's own local network mode; nothing goes online |
| 🧪 Discord Rich Presence | off by default (**Advanced → Launcher**): shows friends your class, level, difficulty and map; recognised builds only, otherwise the game and the time played |
| 🧪 Online play on a private server | off by default (**Game → Players**): signs in to a community server, [SanctuaryServer](https://github.com/liamwilliams93/SanctuaryServer) by liamwilliams93 (Windows build with a setup launcher: [SanctuaryServerWindows](https://github.com/Pudricion/SanctuaryServerWindows) by Pudricion); not Blizzard's or Sony's servers ([details](docs/DIABLO3.md#online-play-on-a-private-server-experimental-sanctuary_online1)) |

Tested by the community on Windows 10/11, Linux and SteamOS, with NVIDIA, AMD and Intel graphics,
the Steam Deck, Steam Machine and ROG Ally.

### The launcher

A Rust/[iced](https://iced.rs) app adapted from [SpartanPort](https://github.com/FelipePrado0/SpartanPort)'s
launcher. Its pages: **Home** (with your game's own key art, read from your dump), **Graphics**,
**Game** (folders, language, players, saves, PKG install, cosmetics, cheats), **Seasons**,
**Trophies**, **Controls** and **Advanced** (shortcuts, files and *Troubleshooting*). It follows
your system language and works with a gamepad alone: **LB / RB** change tab, **A / Start** on Home
plays, **B** goes back.

## Controls

Default keys (change them in the launcher's **Controls**):

| Key | PS4 button |
|---|---|
| W A S D | left stick (move) |
| Arrow keys | right stick (evade) |
| Space | ✕ |
| Left Shift | ○ |
| Left / right mouse button | □ / △ |
| Q / E | L1 (potion) / R1 |
| R / mouse forward button | L2 / R2 |
| Z / X | L3 / R3 |
| 1 2 3 4 | d-pad up, right, down, left |
| Tab | Options |
| Mouse wheel | turns the selection around the equipment and skill wheels |
| P / Esc | touchpad left / right |
| Insert | the port's menu (fixed) |
| F12 | screenshot (`user/screenshots/`) |

You can also bind an **Evade** key in *Controls*: while it is held, W A S D roll your hero instead of
walking.

- **Local co-op:** connect more gamepads and press ✕ / A on each. Players join in the order they
  press a button; the first gamepad is player 1.
- **Player profiles:** **Game → Players**. Each controller (and the keyboard) gets a profile, or
  *Ask*, so that player picks one in the game when joining.
- **Button icons:** **Controls → Gamepad → In-game button icons**: *Xbox*, *Match my controller* or
  *Keyboard & mouse keys*. Your game files are never changed.
- **Gamepad in the background:** **Controls → Gamepad → Gamepad works when the game is in the
  background** (also in the in-game menu) keeps the controller playing while another window has the
  focus. Keyboard and mouse still need the game window. Off by default.

## Known issues

- The analog stick icons still read L3 / R3 with Xbox icons on; Nintendo letters are not drawn.
- At 720p or below, some key names in the HUD may not show.
- *A New Dawn after Act IV* has not been seen in a full playthrough yet.

## Troubleshooting and reporting problems

1.0 ships when the whole campaign can be played on common hardware without help. Tell how far you
got, and on which device, in the pinned issue
[Road to 1.0](https://github.com/CaduGimenes/SanctuaryPort/issues/30).

For a problem, open an issue with the matching form:
[bug report](https://github.com/CaduGimenes/SanctuaryPort/issues/new?template=bug_report.yml),
[game won't launch](https://github.com/CaduGimenes/SanctuaryPort/issues/new?template=wont_launch.yml) or
[feature request](https://github.com/CaduGimenes/SanctuaryPort/issues/new?template=feature_request.yml).
Include the port version, your system, graphics card, and the game's region and version.

- **After a crash** the launcher offers to open a pre-filled issue; attach `user/last_crash.log`
  (written automatically).
- **Anything else:** turn on **Advanced → Troubleshooting → Save a log of each start** (off by
  default), play until it happens and attach `user/last_run.log`.
- **Stutter or frame drops:** turn on **Advanced → Troubleshooting → Detailed performance log**
  instead and play the same spot; the log records the frame pacing and video memory.

## Command line

The same options on Windows (`SanctuaryPort.exe`) and Linux (the AppImage, or `SanctuaryPort` in
the tarball):

```
(no option)            open the launcher
--play                 start the game with the saved settings, without the launcher window
--game DIR             the game folder (with eboot.bin), for this start
--update DIR           the update folder, for this start
--language N           the game's language (text and voices), for this start: 1 English,
                       2 French, 3 Spanish (Spain), 4 German, 5 Italian, 8 Russian, 16 Polish,
                       17 Portuguese (Brazil), 18 English (UK), 20 Spanish (Latin America)
--data-dir DIR         keep settings, saves and generated files in DIR
--fullscreen | --borderless | --windowed
                       the display mode (saved, as the Graphics page does)
--set KEY=VALUE        any sanctuary.ini setting, e.g. --set frame_rate=120 (saved; repeatable);
                       frame_rate takes any rate from 30 to 240 and render_resolution any
                       WIDTHxHEIGHT (even numbers, 640x360 to 7680x4320), e.g. 1700x956
--install-pkg PKG DIR  install a game, update or add-on PKG into the games folder DIR
--version              print the version
--help                 this text
```

For example, straight into the game in full screen at 120 FPS:
`SanctuaryPort.exe --play --fullscreen --set frame_rate=120 --game D:\PS4\CUSA00242`.
A rate or size the launcher does not list (a 144 Hz screen, an odd window size) can be set the same
way or in `sanctuary.ini`.

## Building from source

On Linux you need a C/C++ toolchain (clang or gcc), CMake, Ninja, SDL3, the Vulkan headers and
loader, the video core's libraries (Boost, fmt, xxHash, Zydis, robin-map, FFmpeg, glslang,
SPIRV-Cross...), Python 3.10+ and [rustup](https://rustup.rs) for the launcher (it installs the
Rust version that `launcher-rust/rust-toolchain.toml` pins). On Ubuntu 24.04,
`bash packaging/linux/ci-deps.sh` installs everything; with Nix, `nix-shell`.

```bash
git clone --recursive https://github.com/CaduGimenes/SanctuaryPort.git
cd SanctuaryPort
bash build.sh            # if CMake cannot find vk_mem_alloc.h:
                         # CMAKE_INCLUDE_PATH=$PWD/third_party/vma/include bash build.sh
bash build.sh --test     # the runtime's tests
cargo build --release --manifest-path launcher-rust/Cargo.toml
```

Run the launcher from `launcher-rust/target/release/sanctuaryport-launcher`, or the game directly:

```bash
SANCTUARY_GAME_DIR=~/Games/PS4/CUSA00243 SANCTUARY_PATCH_DIR=~/Games/PS4/CUSA00243-UPDATE bash run.sh
```

Packages: `bash packaging/linux/build.sh` makes the AppImage (releases are built by
[.github/workflows/release.yml](.github/workflows/release.yml) on Ubuntu 24.04), and
`bash packaging/windows/package.sh` cross-compiles the Windows zip from Linux; see
[packaging/windows/README.md](packaging/windows/README.md), which also covers building on Windows
with MSYS2.

### How it works

[docs/DIABLO3.md](docs/DIABLO3.md) covers the Diablo III specifics (game patches, co-op, button
icons, PKG installer, debugging switches and reverse-engineering helpers); [docs/](docs/) covers
the shared runtime and video core.

## Contributing

Bug reports, tests on new hardware and pull requests are welcome, in English or Portuguese. Read
[CONTRIBUTING.md](CONTRIBUTING.md) first: **never attach or link game files, keys or saves**. For
larger changes, open an issue first.

## Credits

SanctuaryPort stands on the work of others:

- [knack_pc](https://github.com/AbdelmoumenDeghbouche/knack_pc) and
  [wipeout_pc](https://github.com/AbdelmoumenDeghbouche/wipeout_pc) by Abdelmoumen Deghbouche:
  the native PS4 runtime this port is built on (its full history is kept in this repository);
- [SpartanPort](https://github.com/FelipePrado0/SpartanPort) by Felipe Prado: the launcher;
- [bbport](https://github.com/deadinside28/bloodborne_pc): the native port approach;
- [shadPS4](https://github.com/shadps4-emu/shadPS4): the video core and shader recompiler;
- [LibOrbisPkg](https://github.com/maxton/LibOrbisPkg): the PKG/PFS format knowledge behind the
  installer;
- libraries: SDL3, iced, Dear ImGui, LibAtrac9, VulkanMemoryAllocator, xbyak, miniz, magic_enum,
  FSR-Vulkan and AMD FidelityFX (see `third_party/` and `gpu/third_party/`);
- fonts: Alegreya SC / Alegreya Sans, Metamorphous and Cinzel (SIL Open Font License), DejaVu.

### Contributors

Thanks to everyone who sent code, and to all the players who tested and reported problems.

<a href="https://github.com/CaduGimenes/SanctuaryPort/graphs/contributors">
  <img alt="SanctuaryPort contributors" src="https://contrib.rocks/image?repo=CaduGimenes/SanctuaryPort&max=100&columns=12">
</a>

## License

[GPL-2.0-or-later](LICENSE), like the projects it derives from. Third-party code under
`gpu/third_party/` and `third_party/` keeps its own licenses. The license covers this project's
code only; it grants nothing over Diablo III, which belongs to its owners.
