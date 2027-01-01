# Quest for Camelot: Dragon Games

| | |
|---|---|
| Edition tested | US release, version 1.0 (Knowledge Adventure / Warner Bros., 1998) |
| Volume label | `DGames` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. The game is read from `E:\Files`. |
| Installer | InstallShield 5 with a Knowledge Adventure script; all files are plain files on the disc |
| Install folder | `D:\Camelot` (about 4 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install camelot game.iso -o ~/w98/camelot
```

The recipe copies `SUPPORT\W32`, `SUPPORT\CMN` and `PREFS`, writes `Prefs\DragonPrefPath.txt` and `C:\WINDOWS\KA.INI`, and unpacks QuickTime 2 from `SUPPORT\WINSYS\QT32.EXE`.

The exact steps are in `tools/install/games/camelot.recipe`.

Then play it directly or build a package:

```sh
build/w98 camelot --data ~/w98/camelot --iso game.iso
tools/pack camelot --from ~/w98/camelot/D/Camelot --disc game.iso --deps ~/w98/camelot
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP.EXE` and accept the license.
2. Set the destination to `D:\Camelot`.
3. Accept the QuickTime installation.
4. Decline registration and the netMarket extras.

## Registry and C:\WINDOWS files

The recipe writes these for you.

`C:\WINDOWS\QTW.INI`

```ini
[Video]
Optimize=Driver

[Sound 32]
DisableAutoRateAdjust=1
```

`C:\WINDOWS\KA.INI`

```ini
[DGAMES]
ProductHDRoot=D:\CAMELOT
ProductCDRoot=E:
GoldVer=1.0
Memory=Full
CDDrv=E:
CDVol=DGames
IcoDest=Knowledge Adventure
```

## Runtime DLLs and codecs

- QuickTime for Windows 2 (`QTIM32.DLL`, `CMGR32.DLL`, `*.QTC`). The recipe unpacks it from the disc.
- `GM.DLS` is optional and improves MIDI music.

## Known quirks

- w98 runs the game on an 8-bit (256 color) desktop.
