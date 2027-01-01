# Worms World Party

| | |
|---|---|
| Edition tested | European multilingual release, version 1.0 (Team17, 2001) |
| Volume label | `WWP` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. Levels, music and speech are read from `E:\DATA`. |
| Installer | InstallShield 6 |
| Install folder | `D:\WormsWP` (about 37 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install worms game.iso -o ~/w98/worms
```

Needs `unshield` (`brew install unshield`). The recipe extracts the `Program Executable Files` group from `installer\data1.cab`, copies `DATA\Resource\ENGLISH\wwpEnglish.exe` as `wwp.exe`, and adds the English speech.

The exact steps are in `tools/install/games/worms.recipe`.

Then play it directly or build a package:

```sh
build/w98 worms --data ~/w98/worms --iso game.iso
tools/pack worms --from ~/w98/worms/D/WormsWP --disc game.iso --deps ~/w98/worms
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\AUTORUN.EXE` or `E:\installer\Setup.exe` and choose English.
2. Accept the license.
3. Set the destination to `D:\WormsWP`.
4. Decline DirectX 7.0.

## Registry and C:\WINDOWS files

Setup writes this value. The game keeps its own settings under `HKCU\Software\Team17SoftwareLTD`.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Team17 Software Ltd\Worms World Party]
"PATH"="D:\\WormsWP"
```

## Runtime DLLs and codecs

`mfc42.dll` and `msvcrt.dll` come with the game. The game also looks for `riched32.dll`, which is not on the disc; it ran without it in testing. Pass `--runtime <folder>` to add your own copy, or add `--allow-missing` when packing.

## Known quirks

- w98 skips the intro (`-nointro`).
