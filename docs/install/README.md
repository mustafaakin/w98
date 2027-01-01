# Installing games for w98

These guides take you from a disc image of a game you own to a working install for w98. For most games no Windows is involved: a script reads the image on your Mac and produces the same files, registry entries and settings the original setup would.

## Quick start

```sh
brew install unshield cabextract          # only some games need these
make -j8                                  # builds build/w98
tools/w98make ~/Discs/caesar3.iso         # recognizes the game, installs, packs and tests it
build/w98 build/packages/caesar3.w98
```

`tools/w98make` accepts a disc image, a folder holding one, a folder of copied disc files, or an already installed game.
`--detect` only identifies the game, `--id` skips detection, `--full-test` plays into gameplay, and `--deps <folder>`
supplies Windows DLLs. The test log and screenshot are in `build/w98make/<id>/`.

## Step by step

```sh
tools/install/install caesar3 ~/Discs/caesar3.iso -o ~/w98/caesar3
build/w98 caesar3 --data ~/w98/caesar3 --iso ~/Discs/caesar3.iso
tools/pack caesar3 --from ~/w98/caesar3/D/SIERRA/Caesar3 --disc ~/Discs/caesar3.iso --deps ~/w98/caesar3
```

The installer prints the exact `build/w98` and `tools/pack` commands for your game when it finishes. `tools/install/install --list` shows the supported ids.

## What you get

The output folder is a complete w98 data root:

```
~/w98/caesar3/
  D/SIERRA/Caesar3/     the installed game (D:\SIERRA\Caesar3)
  C/WINDOWS/            ini files and runtime DLLs the game expects on C:
  registry.tsv          the game's registry entries
```

w98 always sees the game on `D:` and the disc on `E:`. Road Rash and The Lion King Activity Center run from the disc itself. Keep the folder names used in these guides; several games have them written into their settings.

You can install several games into the same output folder. `--force` replaces an existing install of the same game.

## Disc images

- Make the image from your own disc. `.iso`, `.cue`/`.bin` (one file or one per track) and `.mds`/`.mdf` all work.
- For discs with CD audio tracks, use `.cue`/`.bin`. An `.iso` drops the music, and some games refuse to start without those tracks.
- Keep the volume label. Many games check it. `python3 tools/install/disc.py info <image>` prints it, and `ls` lists the files.
- The installer also accepts a mounted disc or a folder of copied files. w98 itself needs an image file; `tools/w98make` builds one from such a folder.
- When you run `build/w98 <id>` without `--iso`, disc images are looked up in `discs/` in the project. Set `W98_DISCS` or put `W98_DISCS=<folder>` in `w98.local` to use another folder.

## Tools

| Installer on the disc | Recognized by | Tool |
|---|---|---|
| Plain files | The game's `.exe` and data are visible on the disc | none |
| InstallShield 5 and 6 | `data1.cab` starting with `ISc(` | `unshield` (`brew install unshield`) |
| InstallShield 3 | `*.Z` archives | built in (`tools/install/is3.py`) |
| Microsoft cabinet, MSI | `*.cab` starting with `MSCF` | `cabextract` (`brew install cabextract`) or `7zz` |
| Inno Setup | `unins000.exe` after installing | built in for the supported game; `innoextract` in general |

Recipes live in `tools/install/games/<id>.recipe`. `tools/install/install --help` describes the format. Each recipe was built from one edition of the game. If yours differs, the installer stops and names the missing file. [AGENTS.md](../../AGENTS.md) explains how to adapt a recipe and how to add a new game. You can also use the original setup.

## Runtime DLLs and codecs

w98 provides DirectX, Glide, OpenGL, Cinepak and MPEG-1 itself, along with the 16-bit Windows layer, WinG and WinDirect that the older games use. A few games need a real Windows component:

| File | Used for |
|---|---|
| `msvcrt.dll` | Microsoft C runtime |
| `d3drm.dll` | Direct3D retained mode |
| `ir32_32.dll`, `ir41_32.dll`, `ir50_32.dll` | Indeo 3, 4 and 5 video |
| `qtim32.dll`, `*.qtc` | QuickTime 2 |
| `gm.dls` | Better MIDI instruments (optional) |
| `*.ttf` | A game's own fonts, in `C:\WINDOWS\FONTS` (optional) |

When the game disc carries the file, the recipe takes it from there. Otherwise the installer warns you. Point `--runtime` at a folder with your own copies, for example `C:\WINDOWS\SYSTEM` from a Windows 98 installation, or copy the file into `<output>/C/WINDOWS/SYSTEM/`. `ir50_32.dll` is also inside `dxmedia.exe`, the DirectX Media installer found on many discs from 1998 to 2000 (`cabextract -F ir50_32.dll dxmedia.exe`).

## Building a package

`tools/pack <id> --from <game folder> --disc <image>` builds a single `.w98` file. See [PACKAGES.md](../PACKAGES.md). `recipes/<id>.ini` lists what each package needs. Useful options:

- `--deps <folder>` supplies runtime DLLs and `C:` files. Pass the installer's output folder.
- `--reg <file>` adds registry entries from a `.reg` export.
- `--allow-missing` packs even when a listed component is absent.

## Using Windows or Wine

Use this route when a game has no recipe or your edition differs.

### Windows 98 VM

1. Create a Windows 98 SE machine in 86Box, PCem or another emulator.
2. Add a second hard disk as `D:` and make the CD drive `E:`. This matches w98, so paths written by setup stay valid.
3. Insert your image and follow the steps in the game's guide. Choose the largest install type and decline bundled DirectX, browser and online registration offers.
4. If setup asks for a CD key, enter the key that came with your copy.
5. Export the game's registry key, named in its guide:
   `regedit /e D:\game.reg "HKEY_LOCAL_MACHINE\Software\<Vendor>"`
6. Shut Windows down. Mount the VM disk on the Mac (`hdiutil attach -readonly -imagekey diskimage-class=CRawDiskImage disk.img`) or read it with `7zz`.
7. Copy the game folder to `<output>/D/<folder>` and any listed ini files to `<output>/C/WINDOWS/`.
8. Convert the registry export: `tools/install/install reg2tsv game.reg >> <output>/registry.tsv`. Alternatively dump the whole hive with `python3 tools/creg.py SYSTEM.DAT HKLM`.

### Wine

Newer 32-bit installers often run under Wine. Many 1990s installers are 16-bit and do not, especially on Apple Silicon. This route was not tested for these games.

```sh
export WINEPREFIX=~/w98/wine
mkdir -p ~/w98/game/D
wineboot
ln -s ~/w98/game/D $WINEPREFIX/dosdevices/d:
ln -s /Volumes/<LABEL> $WINEPREFIX/dosdevices/e:
wine 'E:\setup.exe'
wine regedit /E game.reg 'HKEY_LOCAL_MACHINE\Software\<Vendor>'
```

Files for `C:\WINDOWS` end up in `$WINEPREFIX/drive_c/windows`.

## Games

| Game | Method | Result |
|---|---|---|
| [18 Wheels of Steel](18wheels.md) | cabextract | Verified |
| [Airfix Dogfighter](airfix.md) | unshield | Verified |
| [Animaniacs Game Pack](animaniacs.md) | InstallShield 3 reader | Verified |
| [Beetle Crazy Cup](beetle.md) | Built-in reader | Verified |
| [Bugs Bunny: Lost in Time](bugs.md) | Direct copy | Verified |
| [Caesar III](caesar3.md) | unshield | Verified |
| [Captain Claw](claw.md) | Direct copy | Verified |
| [Chicken Invaders](chicken.md) | Built-in reader | Verified |
| [Daytona USA Deluxe](daytona.md) | Direct copy | Verified |
| [Disney's Hercules](hercules.md) | InstallShield 3 reader | Verified |
| [Disney's Tarzan](tarzan.md) | Direct copy | Verified |
| [FIFA: Road to World Cup 98](fifa98.md) | Direct copy | Verified |
| [Maui Mallard in Cold Shadow](coldshadow.md) | InstallShield 3 reader | Verified |
| [Mobil 1 Rally Championship](rally.md) | Direct copy | Verified |
| [Monster Truck Madness](mtm.md) | Direct copy | Verified |
| [Monster Truck Madness 2](mtm2.md) | Direct copy | Verified |
| [Moto Racer](motoracer.md) | Original setup in a VM | Needs Windows |
| [Motocross Madness](mcm.md) | Direct copy | Verified |
| [Need for Speed II SE](nfs2.md) | Direct copy | Verified |
| [Need for Speed III: Hot Pursuit](nfs3.md) | Direct copy | Verified |
| [Quest for Camelot: Dragon Games](camelot.md) | Direct copy | Verified |
| [Re-Volt](revolt.md) | Direct copy | Verified |
| [Road Rash](roadrash.md) | Direct copy | Verified |
| [Sega Rally Championship](segarally.md) | Direct copy | Verified |
| [Spider-Man](spiderman.md) | Direct copy | Verified |
| [The Lion King Activity Center](lionking.md) | Settings only | Verified |
| [Timon & Pumbaa's Jungle Games](timon.md) | Direct copy | Verified |
| [TOCA 2 Touring Cars](toca2.md) | Direct copy | Verified |
| [UEFA Champions League 99/00](uefa.md) | unshield | Verified |
| [World Cup 98](wc98.md) | Direct copy | Verified |
| [Worms World Party](worms.md) | unshield | Verified |

"Verified" means the recipe's output was compared with a real Windows 98 install and then booted in w98 from a separate data folder.
