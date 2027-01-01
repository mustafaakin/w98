# Caesar III

| | |
|---|---|
| Edition tested | US release, version 1.0 (Sierra / Impressions, September 1998) |
| Volume label | `CAESAR3` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes, even after a Full install. |
| Installer | InstallShield 5 |
| Install folder | `D:\SIERRA\Caesar3` (about 546 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install caesar3 game.iso -o ~/w98/caesar3
```

Needs `unshield` (`brew install unshield`). The recipe extracts the `Exe` group of `data1.cab`, copies `Soundfx` into `wavs`, copies `555`, `SMK` and `wavs` (a Full install), and writes `Caesar3.ini`.

The exact steps are in `tools/install/games/caesar3.recipe`.

Then play it directly or build a package:

```sh
build/w98 caesar3 --data ~/w98/caesar3 --iso game.iso
tools/pack caesar3 --from ~/w98/caesar3/D/SIERRA/Caesar3 --disc game.iso --deps ~/w98/caesar3
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\autorun.exe` and choose Install, or run `E:\SETUP.EXE`.
2. Continue through the system test.
3. Set the Sierra folder to `D:\SIERRA` so the game lands in `D:\SIERRA\Caesar3`.
4. Choose Full Install.
5. Decline DirectX, the online update check and any demos.

## Registry and C:\WINDOWS files

The game finds its disc through `Caesar3.ini` in the install folder (`[Config]`, `CDDrive=E`). The registry values and `SIERRA.INI` below are what setup writes; the game itself did not read them in testing.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Sierra OnLine\Setup\Caesar3]
"Directory"="D:\\SIERRA\\Caesar3"
"Full Name"="Caesar 3"
"CDPath"="E:\\"
"Special"=dword:00000000
```

`C:\WINDOWS\SIERRA.INI`

```ini
[Config]
Language=English

[Sierra]
SierraDir=D:\SIERRA

[Caesar3]
InstallPath=D:\SIERRA\Caesar3
```

## Runtime DLLs and codecs

None. The Smacker video library ships with the game.

## Known quirks

- No special settings are needed.
