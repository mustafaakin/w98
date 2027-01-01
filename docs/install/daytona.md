# Daytona USA Deluxe

| | |
|---|---|
| Edition tested | Daytona USA Deluxe, Expert Software re-release (1999) |
| Volume label | `DAYTONA_DLX` |
| Disc layout | Data plus 23 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | Yes. The game looks for `E:\Game` and plays music from the CD audio tracks. |
| Installer | Expert Software front end over the SEGA setup program; plain files |
| Install folder | `D:\DAYTONA` (about 83 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install daytona game.cue -o ~/w98/daytona
```

The recipe copies `game` and `DOC\English`, which is the Full install.

The exact steps are in `tools/install/games/daytona.recipe`.

Then play it directly or build a package:

```sh
build/w98 daytona --data ~/w98/daytona --iso game.cue
tools/pack daytona --from ~/w98/daytona/D/DAYTONA --disc game.cue
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\Setup.exe` and click Install, or run `E:\Install.exe` directly.
2. Choose Full Installation and set the path to `D:\DAYTONA`.
3. Click Do Not Install when offered DirectX 5.

## Registry and C:\WINDOWS files

None needed.

## Runtime DLLs and codecs

None.

## Known quirks

- Controls: X gas, Z brake, C view. F3 opens the menu bar and pauses the race.
- w98 supplies the Windows system palette the HUD expects and allows the menu bar in fullscreen.
