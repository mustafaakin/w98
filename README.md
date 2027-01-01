<p align="center"><img src="docs/img/icon.png" width="112" alt="w98 icon"></p>

<h1 align="center">w98</h1>

<p align="center">Play classic Windows 95/98, 16-bit Windows and DOS games on Mac, iPad and iPhone.</p>

<p align="center">
<a href="https://github.com/mustafaakin/w98/actions/workflows/ci.yml"><img src="https://github.com/mustafaakin/w98/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT license"></a>
<img src="https://img.shields.io/badge/platform-macOS%20%7C%20iPadOS%20%7C%20iOS-lightgrey.svg" alt="Platforms">
</p>

w98 is a compatibility layer written from scratch. It runs the original game executables directly, with no Windows
installation, virtual machine or Wine. Graphics go through Metal, and each game is packed into a single `.w98` file
that opens on any of your devices.

**No games are included.** You need your own disc images or installed copies.

## Quick start

```sh
make -j8 app                              # build w98
brew install unshield cabextract          # unpackers some games need
tools/w98make ~/Discs/caesar3.iso         # recognize, install, pack and test a game
open build/packages/caesar3.w98           # play
```

`tools/w98make` also takes an installed DOS game folder. For a DOS game it doesn't know, name the program:
`tools/w98make ~/Games/KEEN --run KEEN1.EXE`. `--detect` only identifies the input.

Have a disc w98 doesn't know? [Building your game library](docs/LIBRARY.md) explains every route, from copying files
to running the original setup or using a virtual machine.

![Windows games running on a Mac](docs/img/mac-playthrough.jpg)

## Requirements

- An Apple Silicon Mac with macOS 14 or later and the Xcode command line tools (`xcode-select --install`).
- Your own games: `.iso`, `.cue`/`.bin` or `.mds`/`.mdf` disc images, or installed game folders.
- For iPad and iPhone: iOS or iPadOS 18 or later, Xcode, and an Apple developer account to sign the app.

## Playing

Double-click a `.w98` file, or run `build/w98 game.w98`. Saves are kept apart from the game, so replacing a package
keeps your progress.

The library in `build/w98.app` lists packages in `packages/`, `build/packages/` and
`~/Library/Application Support/w98/packages`. To add one from elsewhere, choose Game › Open Game Package or drop it on
the window. If the same game is also installed in `data/`, that install is used.

| Mac shortcut | |
|---|---|
| ⌘. | Game menu (pause, quit, settings). Also View + Menu on a controller, or the Menu button in the top right corner |
| ⌘F | Full screen |
| ⌘G | Capture or release the mouse |
| ⌘P | Pause |
| ⌘S | Screenshot |
| ⌘U | Next upscaler |
| ⌘I | Performance info |
| ⌘Q | Back to the library |

## Supported games

### Windows

Frame rates were measured in gameplay. Lower numbers mostly reflect a game's own limit, or games that only redraw
when something changes.

| Game | Year | Renderer | Mac fps | iPad fps | Guide |
|---|---|---|--:|--:|---|
| 18 Wheels of Steel | 2002 | OpenGL | 60 | 60 | [install](docs/install/18wheels.md) |
| Airfix Dogfighter | 2000 | 3dfx Glide | 60 | 60 | [install](docs/install/airfix.md) |
| Animaniacs Game Pack | 1997 | GDI | 13 | 22 | [install](docs/install/animaniacs.md) |
| Beetle Crazy Cup | 2000 | Direct3D | 60 | 60 | [install](docs/install/beetle.md) |
| Bugs Bunny: Lost in Time | 1999 | OpenGL | 30 | 30 | [install](docs/install/bugs.md) |
| Caesar III | 1998 | DirectDraw | 20 | 20 | [install](docs/install/caesar3.md) |
| Captain Claw | 1997 | DirectDraw | 60 | 60 | [install](docs/install/claw.md) |
| Chicken Invaders | 1999 | DirectDraw | 26 | 26 | [install](docs/install/chicken.md) |
| Daytona USA Deluxe | 1996 | DirectDraw | 29 | 29 | [install](docs/install/daytona.md) |
| Disney's Hercules | 1997 | DirectDraw | 30 | 30 | [install](docs/install/hercules.md) |
| Disney's Tarzan | 1999 | 3dfx Glide | 32 | 32 | [install](docs/install/tarzan.md) |
| FIFA: Road to World Cup 98 | 1997 | DirectDraw | 60 | 60 | [install](docs/install/fifa98.md) |
| Maui Mallard in Cold Shadow | 1996 | GDI | 31 | - | [install](docs/install/coldshadow.md) |
| Mobil 1 Rally Championship | 1999 | Direct3D | 60 | 60 | [install](docs/install/rally.md) |
| Monster Truck Madness 2 | 1998 | 3dfx Glide | 60 | 57 | [install](docs/install/mtm2.md) |
| Monster Truck Madness | 1996 | DirectDraw | 60 | 60 | [install](docs/install/mtm.md) |
| Moto Racer | 1997 | Direct3D | 60 | 60 | [install](docs/install/motoracer.md) |
| Motocross Madness | 1998 | Direct3D | 64 | 60 | [install](docs/install/mcm.md) |
| Need for Speed II SE | 1997 | 3dfx Glide | 60 | 60 | [install](docs/install/nfs2.md) |
| Need for Speed III: Hot Pursuit | 1998 | 3dfx Glide | 60 | 60 | [install](docs/install/nfs3.md) |
| Quest for Camelot: Dragon Games | 1998 | GDI | 8 | 7 | [install](docs/install/camelot.md) |
| Re-Volt | 1999 | Direct3D | 61 | 60 | [install](docs/install/revolt.md) |
| Road Rash | 1996 | DirectDraw | 60 | 60 | [install](docs/install/roadrash.md) |
| Sega Rally Championship | 1997 | DirectDraw | 30 | 30 | [install](docs/install/segarally.md) |
| Spider-Man | 2001 | Direct3D | 59 | 59 | [install](docs/install/spiderman.md) |
| The Lion King Activity Center | 1995 | GDI | 12 | - | [install](docs/install/lionking.md) |
| Timon & Pumbaa's Jungle Games | 1995 | GDI | 51 | - | [install](docs/install/timon.md) |
| TOCA 2 Touring Cars | 1999 | Direct3D | 60 | 60 | [install](docs/install/toca2.md) |
| UEFA Champions League 99/00 | 2000 | Direct3D | 58 | 58 | [install](docs/install/uefa.md) |
| World Cup 98 | 1998 | 3dfx Glide | 60 | 60 | [install](docs/install/wc98.md) |
| Worms World Party | 2001 | DirectDraw | 60 | 60 | [install](docs/install/worms.md) |

Each guide covers one tested edition. [Install guides](docs/install/README.md) explain the process in general.

### DOS

w98 includes its own DOS PC with a 486-class CPU, VGA and VESA graphics, Sound Blaster 16, FM and MIDI sound, XMS, EMS,
DPMI and CD-ROM support.

![DOS games](docs/img/dos-playthrough.jpg)

| Game | Year | Game | Year |
|---|---|---|---|
| Alley Cat | 1984 | Lotus III: The Ultimate Challenge | 1993 |
| Sokoban | 1984 | SkyRoads | 1993 |
| Xonix | 1984 | Disney's Aladdin | 1994 |
| Arkanoid | 1988 | FIFA International Soccer | 1994 |
| Dangerous Dave | 1990 | Jazz Jackrabbit | 1994 |
| Prince of Persia | 1990 | Mario & Luigi | 1994 |
| Commander Keen 4: Secret of the Oracle | 1991 | Tony & Friends in Kellogg's Land | 1994 |
| Duke Nukem | 1991 | Earthworm Jim | 1995 |
| Dyna Blaster | 1991 | Hugo 3 | 1995 |
| Keen Dreams | 1991 | Mutant Space Bats of Doom | 1995 |
| Supaplex | 1991 | NBA Live 95 | 1995 |
| Lamborghini American Challenge | 1992 | Asterix & Obelix | 1996 |
| Mario Teaches Typing | 1992 | Duke Nukem 3D | 1996 |
| Wolfenstein 3D | 1992 | NASCAR Racing 2 | 1996 |
| Doom | 1993 | Space Jam | 1996 |
| Duke Nukem II | 1993 | The Need for Speed SE | 1996 |
| Jetpack | 1993 |  | |

### Other games

Games not listed here may work too. [AGENTS.md](AGENTS.md) shows how to try one, by hand or with a coding agent.
Games protected by SafeDisc or similar copy protection are not supported.

## Building for iPad and iPhone

```sh
brew install xcodegen
ios/build.sh          # build, sign and install on a connected device
ios/build.sh sim      # or build for the simulator
```

Sign in to your developer account in Xcode first. The team, bundle id and device are detected automatically. To choose
them yourself, create `w98.local` in the project root:

```ini
W98_TEAM=ABCDE12345
W98_BUNDLE_ID=com.example.w98
W98_DEVICE=00008110-000A1B2C3D4E5F60
```

The app asks for extra memory entitlements. If your account can't sign them, as with a free Apple account,
`ios/build.sh` builds without them. `W98_ENTITLEMENTS=0` skips them from the start.

Send a `.w98` file to the device with AirDrop, or open it from the Files app. Games have touch controls and also work
with a controller, keyboard or mouse.

![Games running on an iPad](docs/img/ipad-playthrough.jpg)

## Project layout

| Path | Contents |
|---|---|
| `src/cpu` | x86 to ARM64 JIT and the interpreter used on iOS |
| `src/win32`, `src/ui`, `src/gdi`, `src/*.cpp` | Win32, windows, input and GDI |
| `src/d3d`, `src/glide`, `src/gl` | Direct3D, Glide and OpenGL on Metal |
| `src/audio`, `src/media` | Sound, music and video |
| `src/win16` | 16-bit Windows |
| `src/dos` | DOS PC |
| `src/pack` | `.w98` package reader |
| `src/host`, `src/mac` | Mac window and library |
| `ios` | iPad and iPhone app, with per-game touch layouts |
| `games` | Settings for each supported game |
| `recipes`, `tools` | Installer, packager and their recipes |
| `tests` | Engine tests and scripted play tests |
| `docs` | Documentation |

More: [Configuration](docs/CONFIG.md) · [Package format](docs/PACKAGES.md) · [Contributing](docs/DEV.md) · [Your library](docs/LIBRARY.md) ·
[Agent guide](AGENTS.md) · [Build notes](docs/NOTES.md)

## Credits

Built by Mustafa Akın together with Grok in Grok Build. The story of how it came together is in the [build notes](docs/NOTES.md).

## License

w98 is available under the [MIT License](LICENSE). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for included work
by others.

## Disclaimer

w98 is an independent project and is not affiliated with or endorsed by Microsoft, Apple, or any game publisher.
All trademarks and game content belong to their respective owners. Use only games you legally own.
