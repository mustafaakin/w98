# Disney's Tarzan

| | |
|---|---|
| Edition tested | Disney's Tarzan Action Game, UK release (1999) |
| Volume label | `TARZ_UK` |
| Disc layout | Data plus 20 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | Yes. Videos and CD audio music come from the disc. |
| Installer | InstallShield 5 (Disney installer); the game files are plain files in `Kanga\Data` |
| Install folder | `D:\Tarzan` (about 52 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install tarzan game.cue -o ~/w98/tarzan
```

The recipe copies the three files in `Kanga\Data`.

The exact steps are in `tools/install/games/tarzan.recipe`.

Then play it directly or build a package:

```sh
build/w98 tarzan --data ~/w98/tarzan --iso game.cue
tools/pack tarzan --from ~/w98/tarzan/D/Tarzan --disc game.cue
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\INSTALL.EXE`.
2. Accept the license and, if asked for an installation type, choose the one that lets you pick the folder.
3. Set the destination to `D:\Tarzan`.
4. Decline DirectX 6.1 if offered.

## Registry and C:\WINDOWS files

None needed. Setup writes `C:\WINDOWS\disney.ini` for its launcher only.

## Runtime DLLs and codecs

None.

## Known quirks

- w98 starts the game in Glide mode and skips the recovery prompt after an unclean exit. These fixes match the UK executable.
- A hard-edged light patch in the jungle is part of the game.
