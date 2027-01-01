# Road Rash

| | |
|---|---|
| Edition tested | Multilingual release, version 1.0A (Electronic Arts, 1996) |
| Volume label | `ROADRASH` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. w98 runs the game straight from `E:\ROADRASH\ROADRASH.EXE`. |
| Installer | InstallShield 3; plain files |
| Install folder | `D:\RoadRash` (about 25 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install roadrash game.iso -o ~/w98/roadrash
```

The recipe copies the data, images and sound effects to `D:\RoadRash` and records that path in the registry.

The exact steps are in `tools/install/games/roadrash.recipe`.

Then play it directly or build a package:

```sh
build/w98 roadrash --data ~/w98/roadrash --iso game.iso
tools/pack roadrash --from ~/w98/roadrash/D/RoadRash --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP\SETUP.EXE`.
2. Set the destination to `D:\RoadRash`.
3. Choose Standard.
4. Decline DirectX 2.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Electronic Arts\RoadRash 95]
"Path"="D:\\RoadRash"
"CheckDialup"=hex:01
```

## Runtime DLLs and codecs

None. w98 has a built-in Cinepak decoder. `GM.DLS` is optional and improves MIDI music.

## Known quirks

- w98 hides the dial-up networking warning.
- Ctrl also acts as Insert (punch). Space backhands, Enter kicks.
