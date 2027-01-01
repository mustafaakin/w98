# Maui Mallard in Cold Shadow

| | |
|---|---|
| Edition tested | US release (Disney Interactive, 1996) |
| Volume label | `CLDSHAD930A` |
| Disc layout | Data plus CD audio (use `.cue`/`.bin`). Tested with a data-only `.iso`. |
| Disc needed to play | Yes. The game checks for `E:\CSINST\CSINST.Z` at startup and plays its music from the CD audio tracks. |
| Installer | InstallShield 3, 16-bit (`CSINST\CSINST.Z`) |
| Install folder | `D:\CSHADOW\COLDSHDW` (about 7 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install coldshadow game.cue -o ~/w98/coldshadow
```

The recipe unpacks `CSINST\CSINST.Z` into `D:\CSHADOW\COLDSHDW` and adds the `[COLDSHDW]` section to `C:\WINDOWS\WIN.INI`. The result is identical to a Windows install.

The exact steps are in `tools/install/games/coldshadow.recipe`.

Then play it directly or build a package:

```sh
build/w98 coldshadow --data ~/w98/coldshadow --iso game.cue
tools/pack coldshadow --from ~/w98/coldshadow/D/CSHADOW/COLDSHDW --disc game.cue --deps ~/w98/coldshadow
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP.EXE`.
2. Keep Cold Shadow ticked and untick the Toy Story demo.
3. Set the destination to `D:\CSHADOW`. Setup adds the `COLDSHDW` subfolder.
4. Decline the 3-button joystick driver.
5. Restart Windows when asked.

## Registry and C:\WINDOWS files

No registry entries. The recipe writes this section for you. The game adds its own `OPTS` value later.

`C:\WINDOWS\WIN.INI`

```ini
[COLDSHDW]
Path=D:\CSHADOW\COLDSHDW\COLDSHDW.EXE
```

## Runtime DLLs and codecs

None. The Miles sound library comes with the game, and w98 replaces WinDirect, PM/Pro and WinG itself.

## Known quirks

- w98 switches the game to full screen at startup.
- Arrow keys move, S jumps, D fires and A changes ammunition.
- Music is CD audio. With a data-only `.iso` the game runs without music.
