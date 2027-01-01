# Sega Rally Championship

| | |
|---|---|
| Edition tested | European release (English, French, German, Spanish). The tested disc carries version 2.11. |
| Volume label | `Srally` |
| Disc layout | Data plus 22 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | Yes. The game checks the disc and plays music from the CD audio tracks. |
| Installer | SEGA setup program (`SSP.INI`); plain files |
| Install folder | `D:\SRALLY` (about 32 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install segarally game.cue -o ~/w98/segarally
```

The recipe copies `SRALLY` and `ENGLISH` (a Full install) and writes `C:\WINDOWS\RALLY.INI`.

The exact steps are in `tools/install/games/segarally.recipe`.

Then play it directly or build a package:

```sh
build/w98 segarally --data ~/w98/segarally --iso game.cue
tools/pack segarally --from ~/w98/segarally/D/SRALLY --disc game.cue --deps ~/w98/segarally
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\SETUP.EXE` and click Install.
2. Choose Full Installation and set the path to `D:\SRALLY`.
3. Click Do Not Install when offered DirectX 3.

## Registry and C:\WINDOWS files

The recipe writes these for you.

`C:\WINDOWS\RALLY.INI`

```ini
[Install]
Select=SourceCopy, LangExeclusive
CheckExt=
MinimumCopyFile=

[UnInstall]
UnInstExe=SRUNINST.EXE
LoadMsgModule=MsgV3US.DLL
LoadDlgModule=SRallyUS.DLL
ExecFileName=RALLY.EXE
ProductName=SEGA RALLY CHAMPIONSHIP
ProductVersion=1.0
ApplicationName=SEGA RALLY

[Directory]
ExePath=D:\SRALLY\
InstallPath=D:\SRALLY\
SourcePath=E:\SRALLY\

[Option]
CmdLineOption=

[Screemode]
Full=1
Size=640X480X16
```

## Runtime DLLs and codecs

None.

## Known quirks

- w98 starts the game fullscreen (`-f`) and selects the second key layout: X gas, Z brake, A view, Enter menu, F3 pause.
