# Building your game library

You bring the games you own. w98 turns each one into a single `.w98` file that plays on Mac, iPad and iPhone.
This page helps you pick the right way to get there.

## Start here

```sh
tools/w98make --detect ~/Discs/game.iso
```

This tells you whether w98 knows the game, what kind of installer is on the disc, and whether it sees copy protection.

| What you have | What to do |
|---|---|
| A disc of a [supported game](../README.md#supported-games) | [One command](#1-supported-games-one-command) |
| A game that is already installed | [Pack the folder](#2-already-installed-games) |
| An unknown disc with the game files in plain view | [Copy the files](#3-copy-or-unpack-the-files) |
| An unknown disc with an InstallShield, cabinet or Inno installer | [Unpack the installer](#3-copy-or-unpack-the-files) |
| An installer that won't unpack | [Run setup inside w98](#4-run-the-original-setup-inside-w98), then [a virtual machine](#5-install-in-a-virtual-machine) |
| A DOS game | [DOS games](#dos-games) |
| A disc with SafeDisc or SecuROM | Not supported. See [Limits](#limits). |

Try the routes in that order. Most games from 1996 to 2000 work with the first three.

## 1. Supported games: one command

```sh
tools/w98make ~/Discs/caesar3.iso
```

w98 recognizes the disc, installs the game without Windows, packs it and starts it once to check.
The result lands in `build/packages/` and shows up in the library. Each game also has its own page in [install/](install/README.md).

## 2. Already installed games

If the game is installed on an old PC or in a virtual machine, copy its folder over.

```sh
tools/pack mygame --from ~/Games/MyGame --exe GAME.EXE --disc ~/Discs/mygame.iso --title "My Game"
```

Add `--reg game.reg` if the game keeps settings in the registry. On Windows, export them with
`regedit /e game.reg "HKEY_LOCAL_MACHINE\Software\Vendor"`.

## 3. Copy or unpack the files

```sh
python3 tools/install/disc.py ls game.iso            # look inside
python3 tools/install/disc.py extract game.iso disc  # copy everything out
```

| On the disc | Unpack with |
|---|---|
| The game's `.exe` and data folders | nothing, copy them |
| `data1.cab`, `data1.hdr` (InstallShield) | `unshield -d out disc/data1.cab` |
| `*.Z` (older InstallShield) | `python3 tools/install/is3.py disc/DATA.Z out` |
| Other `.cab` files | `cabextract -d out disc/file.cab` |
| `.msi` | `msiextract` |
| A single large `setup.exe` | `innoextract -d out setup.exe` or `7zz x setup.exe` |

Then pack the folder as in route 2. `unshield`, `cabextract`, `innoextract` and `msitools` are available through Homebrew.

## 4. Run the original setup inside w98

Simple installers, including many 16-bit ones, run directly in w98. This is experimental.

```sh
mkdir -p work/empty work/installed
build/w98 --exe 'E:\SETUP.EXE' --iso game.iso --data work/empty --saves work/installed --lenient
```

Choose a folder on `D:` when setup asks. Everything it writes ends up in `work/installed`:

```sh
tools/pack mygame --from work/installed/D/MyGame --exe GAME.EXE --disc game.iso
```

Registry entries and files setup placed on `C:` are picked up from the same folder.

Installers that need a reboot, several processes at once or Windows Installer usually fail here. Move on to route 5.

## 5. Install in a virtual machine

Use this when nothing else works. You need your own copy of Windows 98.

1. Create a Windows 98 SE machine in [86Box](https://86box.net) or [PCem](https://pcem-emulator.co.uk).
2. Add a second disk as `D:` and set the CD drive to `E:`, so paths match w98.
3. Install the game to `D:` with the largest install option.
4. Export its registry key and copy the folder out, as described in [the install guide](install/README.md#windows-98-vm).
5. Pack it with route 2.

Newer installers may also run under Wine or CrossOver, which is quicker to try.

## DOS games

```sh
tools/w98make ~/Games/KEEN --run KEEN1.EXE
tools/w98make ~/Games/RACER --run 'RACER.EXE' --disc racer.cue
```

The folder becomes drive `C:` and the disc becomes `D:`. In the game's sound setup, pick Sound Blaster 16
(port 220, IRQ 7, DMA 1 and 5). If the game only exists as an installer on a disc, install it once in DOSBox
and pack the resulting folder.

## Making good disc images

- Use `.cue`/`.bin` for discs with music tracks. `.iso` keeps only the data.
- Keep the original volume label. Many games check it.
- On a Mac, `dd if=/dev/rdiskN of=game.iso bs=2048` copies a plain data CD. For mixed-mode discs use a tool that writes `.cue`/`.bin`.

## Playing on your devices

- **Mac:** put `.w98` files in `packages/` or `~/Library/Application Support/w98/packages`, or drop one on the library window.
- **iPad and iPhone:** AirDrop the file, or open it from the Files app. In the library, Import does the same.

Saves live outside the package, so you can replace or remove a game and keep your progress.

## Limits

- w98 covers games from roughly 1990 to 2001: DOS, 16-bit Windows, DirectDraw, Direct3D up to 7, Glide and OpenGL 1.x.
  Direct3D 8 and later are not supported.
- Games protected by SafeDisc or SecuROM don't run, and this project doesn't help remove that protection.
- Each supported game was tested with one edition. Other editions may need small changes; see [AGENTS.md](../AGENTS.md).
