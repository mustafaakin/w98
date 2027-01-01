# Animaniacs Game Pack

| | |
|---|---|
| Edition tested | US release (Funnybone Interactive / Warner Bros., 1997), Windows and Mac hybrid disc |
| Volume label | `ANIMANIACS` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. Most of the game is read from `E:\FILES`. |
| Installer | InstallShield 3 (`WACKPACK.Z`) |
| Install folder | `D:\Animaniacs` (about 2 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install animaniacs game.iso -o ~/w98/animaniacs
```

`unshield` cannot open InstallShield 3 archives, so the recipe uses the bundled `tools/install/is3.py`. It unpacks `WACKPACK.Z`, creates `Prefs` and `HTML`, and unpacks QuickTime 2.1.2 from `QTWFILES\QT32.EXE`.

By hand: `python3 tools/install/is3.py WACKPACK.Z out/`.

The exact steps are in `tools/install/games/animaniacs.recipe`.

Then play it directly or build a package:

```sh
build/w98 animaniacs --data ~/w98/animaniacs --iso game.iso
tools/pack animaniacs --from ~/w98/animaniacs/D/Animaniacs --disc game.iso --deps ~/w98/animaniacs
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\TEASER.EXE` and click Install, or run `E:\SETUP.EXE`.
2. Set the destination to `D:\Animaniacs`. The path may not contain spaces.
3. Answer Yes when asked to install QuickTime 2.1.2 and complete that installer.
4. Decline electronic registration.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\FBI\Wacky]
"Path"="D:\\Animaniacs"
"IniPath"="D:\\Animaniacs"
```

`C:\WINDOWS\QTW.INI`

```ini
[Video]
Optimize=Driver

[Sound 32]
DisableAutoRateAdjust=1
```

## Runtime DLLs and codecs

- QuickTime for Windows 2.1.2 (`QTIM32.DLL`, `CMGR32.DLL` and the `*.QTC` components), required. The recipe unpacks them from the disc.
- `GM.DLS` is optional and improves MIDI music.

## Known quirks

- w98 runs the game on an 8-bit (256 color) desktop.
- The game creates its preference files in `Prefs` on first start.
