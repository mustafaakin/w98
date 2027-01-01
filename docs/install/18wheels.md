# 18 Wheels of Steel

| | |
|---|---|
| Edition tested | US release, "Hard Truck: 18 Wheels of Steel" (ValuSoft / Sunstorm, 2002) |
| Volume label | `HT18WOS` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. The game expects the disc. |
| Installer | InstallShield 7 (script-driven Windows Installer: an `.msi` plus a Microsoft cabinet `Data1.cab`) |
| Install folder | `D:\18Wheels` (about 121 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install 18wheels game.iso -o ~/w98/18wheels
```

The files sit in a plain Microsoft cabinet. The recipe unpacks `Data1.cab` with `cabextract` (or `7zz`) and puts each file where the `.msi` would, because the cabinet itself is flat. It then switches `game\usr\config.cfg` to the OpenGL renderer and takes `msvcrt.dll` from the bundled `DirectX81\DirectX.cab`.

By hand, `msiextract` from msitools (`brew install msitools`) also lays the files out from the `.msi`; that route was not tested.

The exact steps are in `tools/install/games/18wheels.recipe`.

Then play it directly or build a package:

```sh
build/w98 18wheels --data ~/w98/18wheels --iso game.iso
tools/pack 18wheels --from ~/w98/18wheels/D/18Wheels --disc game.iso --deps ~/w98/18wheels
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\launcher.exe` and click Install, or run `E:\setup.exe` directly.
2. On Windows 98 setup first installs Windows Installer 2.0 and the InstallScript engine. Accept both.
3. Accept the license and set the destination to `D:\18Wheels`.
4. Finish setup. It may start the DirectX 8.1b installer; cancel that if you can.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\ValueSoft\Hard Truck 18]
"SourcePath"="E:\\"
"TargetPath"="D:\\18Wheels\\Hard Truck 18 Wheels of Steel.exe"
```

## Runtime DLLs and codecs

`msvcrt.dll`, required. The recipe extracts it from `DirectX81\DirectX.cab` on the disc.

## Known quirks

- w98 starts the launcher `Hard Truck 18 Wheels of Steel.exe` and clicks Play for you. Starting `prism3d.exe` directly fails the disc check.
- w98 has no Direct3D 8. If you installed in Windows, set `uset r_device "gl"` and `uset gl_fullscreen "1"` in `game\usr\config.cfg`.
- A new game asks for a company and owner name. Press E to start the engine.
