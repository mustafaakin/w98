# Monster Truck Madness 2

| | |
|---|---|
| Edition tested | US release, version 2.00.41 (Microsoft, 1998) |
| Volume label | `MTM2` |
| Disc layout | Data plus 9 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | The game starts without it after a Complete install, but the music is on the CD audio tracks. Keep the image attached. |
| Installer | Microsoft game setup; plain files |
| Install folder | `D:\MTM2` (about 313 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install mtm2 game.cue -o ~/w98/mtm2
```

The recipe copies the same files as a Complete install, renames `MONSTER.EX_` to `Monster.EXE`, and sets 640x480 in `SYSTEM\MONSTER.INI`.

The exact steps are in `tools/install/games/mtm2.recipe`.

Then play it directly or build a package:

```sh
build/w98 mtm2 --data ~/w98/mtm2 --iso game.cue
tools/pack mtm2 --from ~/w98/mtm2/D/MTM2 --disc game.cue --deps ~/w98/mtm2
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP.EXE` and click Install.
2. Accept the license.
3. Set the folder to `D:\MTM2`.
4. Choose Complete.
5. Click Don't Install for DirectX and DirectPlay, and skip the CART trial.

## Registry and C:\WINDOWS files

Setup writes these values. The game did not read them in testing.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Microsoft\Microsoft Games\Monster Truck Madness\2.0]
"Version"="2.0"
"Launched"="1"
"InstalledPath"="D:\\MTM2"
"VersionType"="RetailVersion"
"InstalledGroup"="14"
```

## Runtime DLLs and codecs

`ir32_32.dll` (Indeo 3) is optional, for one help video. The recipe copies it from `SETUP\INDEO43`.

## Known quirks

- w98 selects the Glide renderer `D:\MTM2\triglide.dll`, so keep that folder name.
- w98 caps the frame rate, which the Glide renderer leaves unlimited.
