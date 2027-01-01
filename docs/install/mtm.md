# Monster Truck Madness

| | |
|---|---|
| Edition tested | US release, version 1.0 (Microsoft, 1996) |
| Volume label | `MONSTER` |
| Disc layout | Data plus 12 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | The game starts without it after a Complete install, but the music is on the CD audio tracks. Keep the image attached. |
| Installer | Microsoft Setup (ACME, `SETUP\HEAVYW32.STF`); plain files |
| Install folder | `D:\MTM` (about 197 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install mtm game.cue -o ~/w98/mtm
```

The recipe copies the same files as a Complete install, renames `MONSTER.EX_` to `MONSTER.EXE`, and sets `CDROMPath` in `System\MONSTER.INI`.

The exact steps are in `tools/install/games/mtm.recipe`.

Then play it directly or build a package:

```sh
build/w98 mtm --data ~/w98/mtm --iso game.cue
tools/pack mtm --from ~/w98/mtm/D/MTM --disc game.cue --deps ~/w98/mtm
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP.EXE`.
2. Enter your name and organization, then the CD key from your own case. Your own key is required.
3. Click Change Folder and enter `D:\MTM`.
4. Choose Complete (200 MB).
5. Decline DirectX if offered.

## Registry and C:\WINDOWS files

`Player` is a placeholder for your name.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Microsoft\Monster Truck Madness\1.0]
"Path"="D:\\MTM\\Monster.exe"
"InstalledTo"="D:\\MTM"
"Version"="1.0"
"Name"="Player"
"Organization"=""
```

## Runtime DLLs and codecs

`ir41_32.dll` (Indeo 4) is optional, for the help videos. The recipe copies it from `SETUP\INDEO`.

## Known quirks

- w98 forces the 640x480 DirectDraw mode. The lower resolutions write straight to VGA memory.
- Only the original Windows setup asks for the CD key.
