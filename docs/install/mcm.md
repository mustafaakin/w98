# Motocross Madness

| | |
|---|---|
| Edition tested | Version 1.0 (Microsoft, 1998; English, French, German) |
| Volume label | `MCM` |
| Disc layout | Data plus 9 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | The game starts without it after a full install, but the music is on the CD audio tracks. Keep the image attached. |
| Installer | Microsoft game setup; plain files |
| Install folder | `D:\MCM` (about 404 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install mcm game.cue -o ~/w98/mcm
```

The recipe copies `GAME` and the English files from `LANG\USA`, and takes `D3DRM.DLL` and the Indeo 4 codec from the disc.

The exact steps are in `tools/install/games/mcm.recipe`.

Then play it directly or build a package:

```sh
build/w98 mcm --data ~/w98/mcm --iso game.cue
tools/pack mcm --from ~/w98/mcm/D/MCM --disc game.cue --deps ~/w98/mcm
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP.EXE` and click Install.
2. Accept the license.
3. Click Change and set the folder to `D:\MCM`.
4. Choose the largest install option (all game files and cinematics).
5. Click Don't Install for DirectX and DirectPlay.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Microsoft\Microsoft Games\Motocross Madness]
"1.0"="e:\\"

[HKEY_LOCAL_MACHINE\Software\Microsoft\Microsoft Games\Motocross Madness\1.0]
"InstalledFrom"="e:\\"
"HardDriveRootPath"="D:\\MCM"
"InstallType"="Full"
"version"="1.0"
"Launched"="1"
"Path"="D:\\MCM"
"VersionType"="RetailVersion"
"InstalledGroup"="15"
"LangID"=dword:00000009
```

## Runtime DLLs and codecs

- `d3drm.dll`, required. The recipe copies it from `DIRECTX` on the disc.
- `ir41_32.dll` (Indeo 4) for the videos. The recipe copies `SYSTEM\INDEO43\IR41_32.AX` under that name.

## Known quirks

- On first start the game runs a short video memory test. w98 skips the prompt that announces it.
