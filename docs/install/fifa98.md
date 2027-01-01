# FIFA: Road to World Cup 98

| | |
|---|---|
| Edition tested | European multilingual release (EA Sports, 1997). The executable on the disc is `FIFARTWC.EXE`. |
| Volume label | `FIFAPCCD` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. The game checks the disc and streams music and video from it. |
| Installer | InstallShield 3 (EA setup); plain files |
| Install folder | `D:\FIFA98` (about 107 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install fifa98 game.iso -o ~/w98/fifa98
```

The recipe copies the program, database, art and sound folders and writes `install.dat`, two bytes holding the language (1 = English) and the CD drive (5 = E:).

The exact steps are in `tools/install/games/fifa98.recipe`.

Then play it directly or build a package:

```sh
build/w98 fifa98 --data ~/w98/fifa98 --iso game.iso
tools/pack fifa98 --from ~/w98/fifa98/D/FIFA98 --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\AUTORUN.EXE` and choose English.
2. Click Install and accept the license.
3. Set the destination to `D:\FIFA98`.
4. Choose the largest setup type offered, or select all components.
5. Decline DirectX 5 and any 3Dfx or PowerVR driver update.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\EA SPORTS\FIFA RTWC 98]
"DisplayName"="FIFA RTWC 98"
"3D Card"="None"

[HKEY_LOCAL_MACHINE\Software\EA SPORTS\FIFA RTWC 98\1.0]
"DisplayName"="FIFA RTWC 98"
"Language"=dword:00000001
```

## Runtime DLLs and codecs

None.

## Known quirks

- w98 exposes a gamepad as a joystick for this game.
