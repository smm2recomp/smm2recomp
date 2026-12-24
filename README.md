# SMM2 Recomp

A native port of **Super Mario Maker 2** (v3.0.3) for macOS, iOS / iPadOS, Windows, Linux and
Android, made by **static recompilation**. The game's AArch64 code is translated to C ahead of time
and compiled for your platform. A native runtime stands in for the Switch's system services, and
the game's graphics run on Metal or Vulkan. Nothing is emulated at run time.

On top of the original game it adds:

- **The 100 Mario Challenge from Super Mario Maker 1**, with SMM1's difficulty select, world map,
  start card and ending, next to SMM2's own Endless Challenge, with every online service (its runs stay on your
  device)
- **Course World without Nintendo's servers**, from the online service you pick at the first start:
  [OpenCourse World](https://opencourse.world/) (recommended) or a self-hostable open-source course server of your
  own
- **An optional offline course pack** for the 100 Mario Challenge, downloaded onto your device from TheGreatRambler's
  archive of Course World (CC BY-NC-SA 4.0)
- **SMM1 features as mods**, each with its own switch: Mystery Mushroom costumes, Lanky Mario (the Weird
  Mushroom), mid-air shell jumps, overlapping pipes, and "Try it now" buttons to try them in a course
- **Co-op in Endless and 100 Mario**, **Super Worlds** in Course World, and **editing any course** you
  downloaded

> **You need your own copy of the game.** This repository and its downloads contain no code,
> assets, text, keys or recompiled output from Super Mario Maker 2 or Super Mario Maker. You point
> the program at your own dump, and everything made from it is generated on your machine.

## Screenshots

| Title screen | 100 Mario Challenge: difficulty select | 100 Mario Challenge: world map |
|---|---|---|
| ![Title screen](docs/screenshots/title.jpg) | ![100 Mario Challenge difficulty select](docs/screenshots/100mario-select.jpg) | ![Super Expert world map with Bowser's castle](docs/screenshots/100mario-map.jpg) |

| 100 Mario Challenge: course-in card | 100 Mario Challenge: ending | 100 Mario Challenge: credits |
|---|---|---|
| ![SMM2's course-in card with 100 lives](docs/screenshots/100mario-card.jpg) | ![Peach thanks Mario](docs/screenshots/100mario-ending.jpg) | ![Credits: each cleared course as an SMM2 course card with its course ID and maker](docs/screenshots/100mario-credits.jpg) |

| SMM1 mod: Lanky Mario | SMM1 mod: Mystery Mushroom costume | SMM1 mod: SMW goal wipe |
|---|---|---|
| ![Lanky Mario, tall and stretched, jumping in an SMB1-style course](docs/screenshots/lanky-mario.jpg) | ![Mario in SMM1's Sonic costume running through an SMB1-style sky course](docs/screenshots/costume.jpg) | ![SMW's black circle closing on Mario after the goal tape](docs/screenshots/smw-goal-wipe.jpg) |

## Play it

A download is a **launcher plus the recompiler**, not the game: on first start it takes your dump,
checks it, recompiles the game code on your computer, and then runs it.

1. **Download** the package for your system from
   [Releases](https://github.com/smm2recomp/smm2recomp/releases):

   | System | Package | Also needs |
   |---|---|---|
   | Windows 10 / 11, x64 | `SMM2Recomp-windows-x86_64.zip` | a CPU with x86-64-v2 (AVX2 used when available), a Vulkan 1.3 graphics driver ([docs/windows.md](docs/windows.md)) |
   | Linux, x64 or arm64 | `SMM2Recomp-linux-x86_64.tar.gz`, `-linux-aarch64.tar.gz` | SDL3 3.2+ and a Vulkan 1.3 driver from your distribution (Debian 13, Ubuntu 25.04, Fedora 41, Arch or newer); x64: x86-64-v2 (AVX2 used when available) |
   | macOS 15+, Apple silicon | `SMM2Recomp-macos-arm64.zip` (`Super Mario Maker 2.app`) | nothing; the app isn't notarized: right-click > Open the first time (macOS then checks the whole app once, which can take a few minutes) |
   | macOS 15+, Intel (x86-64) | no package yet: build it from source (see [Building](#building)) | a CPU with AVX2 (Intel Haswell / 2013 or newer); Homebrew `sdl3` |

2. **Unpack it and start it** (`smm2recomp.exe`, `./smm2recomp` or `Super Mario Maker 2.app`). Windows
   keeps everything in the unpacked folder, so put it somewhere writable.
3. **Point it at your dump.** The setup screen asks for:
   - **Super Mario Maker 2 with the 3.0.3 update:** the game's NSP or XCI and the update's NSP,
     or folders with their extracted ExeFS and RomFS. The version is checked against the known
     3.0.3 files (build ids and hashes of your own files).
   - **Your console's `prod.keys` and firmware** (the folder of its system `.nca` files): the
     game's fonts come from there. If an emulator already has them, they're filled in. They're
     read where they are, never copied, and key values are never shown or logged.
   - Optionally **Super Mario Maker (Wii U)**, for the SMM1 mods.
   - **Online and settings:** the online service (below) and the main settings - SMM1's 100 Mario Challenge, all its
     difficulties open, Mystery Mushroom costumes, the optional course pack, full screen (and frame pacing on Windows
     and Linux). They're saved when you press Set up and play / Play; the game's menu (F1) has them all later.
4. **Set up and play.** The first time it extracts and lays out your files, copies the fonts and
   recompiles the game code with the bundled compiler: a few minutes to half an hour. Then the
   game starts, and later starts go straight to it.
5. **Choose an online service**, on the setup screen's Online and settings card or on a page at the first start:
   where Course World and the Endless Challenge come from - OpenCourse World (recommended; its domain and your token
   from opencourse.world) or your own course server. Chosen on the card, the page doesn't come up. With OpenCourse
   World, Challenge Modes has both SMM2's Endless Challenge and SMM1's 100 Mario Challenge; 100 Mario's runs stay on
   your device. (Nextendo Network, offered until December 2026, has shut down for good: if you had chosen it, the
   page comes up again at the next start with OpenCourse World selected.) Below the services you can pick an optional **course pack** (None by default; 10,000 courses,
   about 51 MB, suggested): archived courses for 100 Mario when your service isn't answering or has few hard ones;
   its download starts once the game runs. "Later" (on the card: "Decide when the game starts") asks again at the
   next start; until you choose, Course World has only the courses already on your device. You can change both any
   time in the menu: **Online** (**Choose a service**, and **Offline courses** for the pack).

**If something goes wrong,** please open an [issue](https://github.com/smm2recomp/smm2recomp/issues)
and attach the log files from the program's data folder: `smm2recomp.log` (the program) and
`logs/setup.log` (the setup's steps). Neither contains key values. After a crash, the next start keeps the crashed
session's log as `smm2recomp.previous.log`: attach that one. The data folder is:

| System | Data folder |
|---|---|
| Windows | the unpacked folder, next to `smm2recomp.exe` |
| Linux | `~/.local/share/smm2recomp` (or `$XDG_DATA_HOME/smm2recomp`) |
| macOS | `~/Library/Application Support/org.smcraft.smm2recomp` |

On Linux, started from a terminal, the log goes to the terminal instead of `smm2recomp.log`: copy it from there.

The setup screen tells you when a newer release is out and links to it; nothing is downloaded by
itself. To update on Windows, unpack the new release over the old folder (replace the files): your game
files, saves and settings stay, and setup isn't repeated. On Linux and macOS they're kept outside
the program, so any copy finds them. The game code is only rebuilt when a release changes it.

iPhone and iPad have no download either: the Mac app builds an iPhone / iPad app from your game,
which you sign and install yourself ([docs/ios.md](docs/ios.md)). Android is built from source
([recomp/README.md](recomp/README.md)).

## Troubleshooting

- **Windows: "vulkan-1.dll was not found", or "needs a graphics driver with Vulkan 1.3".** The game draws with Vulkan,
  which comes with your graphics driver. Install the latest driver from [NVIDIA](https://www.nvidia.com/drivers),
  [AMD](https://www.amd.com/support) or [Intel](https://www.intel.com/support) (the one from Windows Update or the PC
  maker is often too old). Remote Desktop and most virtual machines have no Vulkan driver: start the game on the PC
  itself. GPUs from before about 2016 may not support Vulkan 1.3 at all.
- **macOS: "can't be opened" or "is damaged".** The app isn't notarized: right-click it and choose Open, once.
- **Setup stops at the fonts or the Mii data.** Point it at your console's firmware (the folder of its system `.nca`
  files) and the `prod.keys` that go with that firmware.
- **Where are the mods?** In the overlay menu: F1 or Esc (a controller: the Home / Guide button, or − and + together;
  a touch screen: the menu button in a corner), then the **Mods** tab. Its pages: **Built-in** (this program's own,
  like the SMM1 ones, which need Super Mario Maker (Wii U) chosen at setup), **Installed** and **GameBanana** (see
  [Mods](#mods)), and **Online**.
- **Course World is empty, or a notice says the course source isn't answering.** Open the menu, **Online**, **Choose a
  service** and pick another service. For 100 Mario, the **Offline courses** rows there show where its courses come
  from now, and the course pack keeps it going while a service doesn't answer. (TGRCode's archive, the default course source until December 2026, answered
  HTTP 502 for days; the game no longer offers it. A setup that already uses it keeps it.)
- **Slow, or hitches?** (Windows and Linux) Close the game and run `smm2recompBenchmark.exe` from the same folder
  (`./smm2recompBenchmark` on Linux): it plays a test course by itself, three times, and writes `benchmark-report.txt`
  (frame rate, slowest frames and shader compiles per part of the course, with your hardware and settings) and
  `benchmark-report.zip` to attach to an issue ([recomp/docs/benchmark.md](recomp/docs/benchmark.md)). The zip holds
  the game's logs, which can show folder paths and your user name: look through them first.
- **Anything else:** open an [issue](https://github.com/smm2recomp/smm2recomp/issues) with `smm2recomp.log` (and
  `smm2recomp.previous.log` after a crash) from the data folder above.

## Mods

Game-file mods (texture packs, game style skins, themes, music) load the way they do on a modded console or in an
emulator (LayeredFS): each one is a folder in the data folder's `mods/`, with its files under `romfs/`, for example
`mods/My Mod/romfs/Model/...`. The Mods tab's **Installed** page turns each one on or off and sets their order (a later
one wins where two replace the same file; turning on a mod that replaces the same files as another turns that one off).
Changes load at the next start.

The **GameBanana** page lists the game's mods on [GameBanana](https://gamebanana.com/games/7348), most downloaded
first, with a search. Installing one downloads it from GameBanana onto your device, unpacks it and turns it on. Each mod
keeps its author, licence and page, shown with it. Mods are never part of this program or its downloads: they come
from their authors, under their licences. Code patches (exefs / `.ips`) aren't supported yet; save-file level packs
aren't mods of this kind.

## Status

**Early development.** Release packages for Windows, Linux and macOS are on the
[Releases](https://github.com/smm2recomp/smm2recomp/releases) page; the Mac app builds the iOS / iPadOS app
([docs/ios.md](docs/ios.md)), and Android is built from source.

| Platform | Graphics | Status |
|---|---|---|
| **macOS** (Apple Silicon) | Metal | Plays courses. Input replays stay frame-for-frame in sync with the game running in Ryujinx, and in-course frames are pixel-identical in 71 of 90 style × theme combinations. The reference platform. The player app goes from an empty data folder through its setup screen and the first-launch recompile to the title screen. |
| **macOS** (Intel, x86-64) | Metal | Builds and runs natively on an Intel Mac: the game code uses the portable-C lowering (as on Windows / Linux x64) and the SIMD differential tests pass. Booted to the title at 60 fps and into Course World on a Metal 2-only GPU (NVIDIA GT 755M), which needs the driver limits in [PROGRESS.md](PROGRESS.md) worked around (no ASTC textures, no packed 16-bit colour textures, no swizzle views, no Metal binary archives). MetalFX (the upscaler) needs Apple silicon or a supported GPU: the app falls back to bilinear scaling. |
| **iOS / iPadOS** (arm64) | Metal | Plays at 60 fps on iPad Pro, with an on-screen controller and touch. Built by the Mac app from your game and installed on your own device ([docs/ios.md](docs/ios.md)). |
| **Windows** (x64) | Vulkan | Testers play the release package; their reports are in [Issues](https://github.com/smm2recomp/smm2recomp/issues). See [docs/windows.md](docs/windows.md). |
| **Linux** (x64, arm64) | Vulkan | Testers play the release packages (a Steam Deck runs it, slowly so far); arm64 boots to the title screen in a VM. |
| **Android** (arm64, Android 13+) | Vulkan | Builds an APK on your computer from your dump; boots and plays the title course in the Android emulator. Not yet tested on a real device. |

| Feature | Status |
|---|---|
| Title, menus, course play, Course Maker test play | Working; fidelity work ongoing |
| 100 Mario Challenge (SMM1) | Playable start to finish, ending included; co-op with more controllers |
| Endless Challenge (SMM2) | Playable against the course server; co-op with more controllers |
| Course World (lists, search, download, play, leaderboards, uploads, Super Worlds) | Working against the course server; likes and comments in progress |
| Course World against your own OpenCourse World account | Working on macOS: browsing, playing, likes, comments and uploads ([recomp/docs/mods.md](recomp/docs/mods.md)) |
| Edit any course (as in SMM1) | Working |
| SMM1 feature switches | Costumes, Lanky Mario, shell jumps, overlapping pipes |
| Online multiplayer (Network Play) | Not available: it went through Nextendo Network, which shut down for good in December 2026 ([#152](https://github.com/smm2recomp/smm2recomp/issues/152)). Local co-op with more controllers works |

[PROGRESS.md](PROGRESS.md) has the detailed checklist and the evidence behind each item, and
[DECISIONS.md](DECISIONS.md) records the design decisions and why they were made.

## How it works

1. **Recompile.** The recompiler (`recomp/tools/`, Python) reads the game's executable from your
   dump and translates every function to C.
2. **Build.** That C is compiled together with the runtime (`recomp/runtime/`, C and
   Objective-C), which implements the Switch's kernel, system services, audio, input and the NVN
   graphics API on Metal or Vulkan.
3. **Play.** The result is an ordinary native app that loads the game's assets straight from your
   dump.

Mods hook into the recompiled game at chosen functions. The course server (`core/`, Rust) answers
the requests the game would normally send to Nintendo.

The recompiler is a fork of [LAS Recomp](https://github.com/peiikai/LASRecomp) (MIT).

## Building

### What you need

- A dump of **Super Mario Maker 2**: the base game RomFS plus the **v3.0.3 update** ExeFS and
  RomFS, extracted
- For the 100 Mario Challenge, a dump of **Super Mario Maker** (Wii U)
- macOS on Apple silicon or Intel (x86-64, with AVX2) with the Xcode command-line tools, Homebrew
  `sdl3` and `ffmpeg`, and Python 3.12 or newer
- About 2 GB of free disk space

### macOS

```sh
make -C recomp venv        # once: the recompiler's Python environment
make -C recomp smm2        # verify the dump, recompile it to C, build (10–20 min the first time)
make -C recomp run-smm2    # play
```

**Controls:** a controller works out of the box. On the keyboard:

| Keys | Switch button |
|---|---|
| WASD | left stick |
| arrow keys | D-pad |
| K / J / L / I | A / B / X / Y |
| Q / E | L / R |
| 1 / 3 | ZL / ZR |
| Enter / Backspace | + / − |
| F1 or Esc | settings menu |
| F11 | full screen |

### Other platforms

- **Windows:** cross-compiled from macOS into a package that recompiles the game from your dump on
  first launch. See [docs/windows.md](docs/windows.md).
- **iOS / iPadOS:** the Mac app builds it, see [docs/ios.md](docs/ios.md); building it from source:
  [recomp/README.md](recomp/README.md).
- **Linux, Android:** see [recomp/README.md](recomp/README.md).

### The player packages

```sh
make -C recomp GAME=smm2 app-macos                                  # dist/SMM2Recomp-macos-arm64.zip
recomp/tools/fetch_zig.sh && recomp/tools/fetch_deps.sh windows-x86_64
make -C recomp TARGET=windows-x86_64 GAME=smm2 DEPS="$PWD/recomp/build/deps-windows-x86_64" package
```

Each package is checked for anything from a game dump before it is archived
(`scripts/check_package.py`). `.github/workflows/release.yml` builds all of them when a `v*` tag
is pushed and attaches them to the release; details in [recomp/README.md](recomp/README.md).

## The course server

Course World, the Endless Challenge and the 100 Mario Challenge talk to a self-hostable
open-source server instead of Nintendo's. The server holds accounts, courses, leaderboards and
challenge runs, and can also pull courses from TGRCode's archive (`--upstream tgrcode`). A copy is built into the app:
before any choice it holds only this device's own courses, and it needs no setup. To use a server of your own, choose
"My own course server" on the Online service page and enter its address and your token.

To run your own:

```sh
cd core
cargo run --release -p mmk-cli -- server --dir ./server-data --addr 0.0.0.0:8640
cargo run --release -p mmk-cli -- register Ada --server http://localhost:8640   # prints a token
cargo run --release -p mmk-cli -- upload --token <token> courses/*.bcd --keys <course key table>
```

[docs/self-hosting.md](docs/self-hosting.md) covers ports, HTTPS, accounts and moderation. The API
is documented at the top of `core/crates/server/src/lib.rs`.

## Repository layout

| Path | Contents |
|---|---|
| `recomp/` | the recompiler, the runtime and SMM2's game-specific code and mods ([recomp/README.md](recomp/README.md)) |
| `core/` | the course server and shared course logic (Rust) |
| `smmfmt/`, `tests/` | a Python reference implementation of the course file formats |
| `docs/` | course file formats, toolchain, self-hosting, Windows |

## Contributing

```sh
scripts/install-hooks.sh     # pre-commit check that blocks proprietary files
scripts/check.sh             # everything CI runs: server fmt / clippy / tests, recomp compile check, proprietary-file check
```

Never commit game files or anything generated from them. Generated output stays in the gitignored
`recomp/private/`, `recomp/generated/` and `recomp/build/`. `scripts/check_no_proprietary.py` runs
in CI and in the pre-commit hook to enforce this.

## Legal

This is an unofficial fan project, not affiliated with or endorsed by Nintendo. Super Mario Maker,
Super Mario Maker 2 and related names are trademarks of Nintendo. No Nintendo code or assets are
distributed here. You need a legally obtained copy of the game, and you build everything from it
yourself.

## License

SMM2 Recomp is licensed under the [GNU General Public License v3.0 or later](LICENSE).

It includes code under other licenses, which keep their own terms:

- the recompiler started as a fork of [LAS Recomp](https://github.com/peiikai/LASRecomp) (MIT, [recomp/LICENSE-LASRecomp](recomp/LICENSE-LASRecomp))
- the Vulkan backend's handling of shaders that store to guest memory comes from [Savage Wind Recomp](https://github.com/Revivedx/SavageWindRecomp) (MIT, [recomp/LICENSE-SavageWindRecomp](recomp/LICENSE-SavageWindRecomp))
- the third-party libraries in `recomp/third_party/` each have their own license file (Dear ImGui, SMAA, bcdec, Mbed TLS and others)

The optional course pack is not part of this project or its downloads: the app downloads it onto your device when you
ask for it. Its courses were made by Super Mario Maker 2 players and archived from Nintendo's Course World up to
February 2022 by TheGreatRambler ([mm2_level](https://huggingface.co/datasets/TheGreatRambler/mm2_level), with maker
names from [mm2_user](https://huggingface.co/datasets/TheGreatRambler/mm2_user)), licensed
[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/); the app repacks a selection, not for sale.

[recomp/UPSTREAM.md](recomp/UPSTREAM.md) lists each upstream project and its license.

The license covers this project's own code only. It grants no rights to Nintendo's games, code or
assets, or to anything generated from your dump.
