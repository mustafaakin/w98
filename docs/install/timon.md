# Timon & Pumbaa's Jungle Games

| | |
|---|---|
| Edition tested | US "Disney's Gamebreak" release (Disney Interactive / 7th Level, 1995) |
| Volume label | `JUNGLE_ADVENTURE` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | No. A full install holds the whole game. |
| Installer | 7th Level setup program, 16-bit; plain files in `JUNGLE` |
| Install folder | `D:\TIMON` (about 62 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install timon game.cue -o ~/w98/timon
```

The recipe does what the full install does: it copies `JUNGLE.EXE`, the `.DLL` and `.BIN` files from `JUNGLE`, puts the Hyena font in `C:\WINDOWS\FONTS`, and writes `C:\WINDOWS\7thlevel.ini`.

The exact steps are in `tools/install/games/timon.recipe`.

Then play it directly or build a package:

```sh
build/w98 timon --data ~/w98/timon
tools/pack timon --from ~/w98/timon/D/TIMON --deps ~/w98/timon
```

Add `--disc game.cue` to the pack command if you want the disc image inside the package.

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP.EXE`.
2. Choose the full installation.
3. Click Custom and set the directory to `D:\TIMON`.
4. Accept the `Disney Interactive` program group.
5. Complete the MIDI test if setup offers it.
6. Copy `D:\TIMON`, `C:\WINDOWS\7thlevel.ini` and `C:\WINDOWS\FONTS\HYENA.TTF` to the Mac.

## Registry and C:\WINDOWS files

No registry entries. The recipe writes this file for you.

`C:\WINDOWS\7thlevel.ini`

```ini
[Jungle Games Setup]
Group=Disney Interactive
Dir=D:\TIMON\
Name=jungle.exe
CmdLine=D:\TIMON\jungle.bin
Path=D:\TIMON\

[Audio]
MIDIVolume=9000
```

The game stores its options and high scores in the same file.

## Runtime DLLs and codecs

- None required. The game's own libraries are in the install folder.
- `HYENA.TTF` is the game's font. The recipe copies it from the disc, and `tools/pack` finds it there too. Without it w98 substitutes a similar font.
- `GM.DLS` is optional and improves MIDI music.

## Known quirks

- This is a 16-bit Windows game. w98 runs it on an 8-bit (256 color) desktop.
- Click a sign to pick a game. Space skips animations and Esc opens the game menu.
- The `=` and `-` keys change the volume, which the game puts on the numeric keypad.
- w98 blocks Ctrl, Shift+Esc and the keys that open hidden menus, so children can't quit by accident.
