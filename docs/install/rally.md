# Mobil 1 Rally Championship

| | |
|---|---|
| Edition tested | European multilingual release, build 5.28 (Actualize / Magnetic Fields, 2000) |
| Volume label | `RC` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. The game checks for the disc at startup. |
| Installer | Installer built into `RAL.EXE`; plain files |
| Install folder | `D:\rc` (about 552 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install rally game.iso -o ~/w98/rally
```

The recipe copies `RAL.EXE` and the `FILES` folders for English, creates `var` and `savedata`, and writes `var\ral.zog` (`cdrom=e:\`, `language=english\`, `installation=3`).

The exact steps are in `tools/install/games/rally.recipe`.

Then play it directly or build a package:

```sh
build/w98 rally --data ~/w98/rally --iso game.iso
tools/pack rally --from ~/w98/rally/D/rc --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\RAL.EXE`.
2. Choose English.
3. Set the destination to `D:\rc`.
4. Choose the largest installation.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Magnetic Fields\RC99]
"status"=hex:01
"source"="d:\\rc\\"
```

## Runtime DLLs and codecs

None. w98 decodes the MPEG videos itself.

## Known quirks

- `var\hst.dat` and `var\ral.dat` are created by the game later. If `tools/pack` reports them missing, add `--allow-missing`.
