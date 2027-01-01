# Disney's Hercules

| | |
|---|---|
| Edition tested | Disney's Hercules Action Game, English release (Disney Interactive, 1997) |
| Volume label | `HERCULES_AG` |
| Disc layout | Data plus 1 CD audio track (use `.cue`/`.bin`) |
| Disc needed to play | Yes. Videos come from `E:\DATA` and the game checks the disc through MCI. |
| Installer | InstallShield 3 (Disney installer, `DATA\DATA32.Z`) |
| Install folder | `D:\Hercules` (about 48 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install hercules game.cue -o ~/w98/hercules
```

The recipe unpacks `DATA\DATA32.Z` with the bundled InstallShield 3 reader. This takes a little while.

The exact steps are in `tools/install/games/hercules.recipe`.

Then play it directly or build a package:

```sh
build/w98 hercules --data ~/w98/hercules --iso game.cue
tools/pack hercules --from ~/w98/hercules/D/Hercules --disc game.cue
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\AUTOPLAY.EXE` and choose Install, or run `E:\SETUP.EXE`.
2. Accept the license.
3. Choose the installation type for advanced users and set the destination to `D:\Hercules`.
4. Decline DirectX if offered, and restart Windows when asked.

## Registry and C:\WINDOWS files

The game reads `PATH`. It creates its `Config` value itself. Setup also writes `C:\WINDOWS\disney.ini`, which the game does not need.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Disney Interactive\Hercules\1.00]
"DATA"="DATA\\"
"User Path"="D:\\HERCULES"
"BitVersion"="32 Bit"
"PATH"="D:\\HERCULES"
"EntryPoint"="D:\\HERCULES\\Hercules.exe"
"Help"="D:\\HERCULES\\hercules.hlp"
```

## Runtime DLLs and codecs

None.

## Known quirks

- No special settings are needed.
