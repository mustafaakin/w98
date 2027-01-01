# Need for Speed III: Hot Pursuit

| | |
|---|---|
| Edition tested | US "Need for Speed III" (Electronic Arts, 1998). Tested with a disc that already carries the Modern Patch 1.6.1 (`nfs3.ini` and `drivers` in the root). |
| Volume label | `NFS3` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | The recipe copies all data locally and the Modern Patch build starts without the disc. The original game requires it, so keep the image attached. |
| Installer | InstallShield 3 (EA setup); plain files |
| Install folder | `D:\NFS3` (about 485 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

> **Stock retail discs differ.** This guide and its settings were tested only with a disc that already includes the
> Modern Patch 1.6.1. An unmodified retail disc has a different `nfs3.exe` and no `nfs3.ini` or `drivers` folder.
> The installer accepts it and skips those optional files, but that combination has not been tested.

## Install on a Mac without Windows

```sh
tools/install/install nfs3 game.iso -o ~/w98/nfs3
```

The recipe copies the executable, the renderer DLLs and all of `fedata` and `gamedata`, plus `drivers` and `nfs3.ini` when present, and writes an `install.win` with local paths.

The exact steps are in `tools/install/games/nfs3.recipe`.

Then play it directly or build a package:

```sh
build/w98 nfs3 --data ~/w98/nfs3 --iso game.iso
tools/pack nfs3 --from ~/w98/nfs3/D/NFS3 --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\setup\english\setup.exe`.
2. Accept the license and set the destination to `D:\NFS3`.
3. Choose Maximum.
4. Decline DirectX 5 and the 3Dfx driver update.
5. Make sure `voodoo2a.dll` from the disc root is in the folder.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Electronic Arts\Need For Speed III]
"DisplayName"="Need For Speed III"
"InstallPath"="D:\\NFS3"
"Version"="1.0"
"Language"=dword:00000409
"D3D Device"=dword:00000000
"Triple Buffer"=dword:00000000

[HKEY_LOCAL_MACHINE\Software\Electronic Arts\Need For Speed III\1.0]
"DisplayName"="Need For Speed III"
"Language"=dword:00000001
"Version"=dword:00000001
```

## Runtime DLLs and codecs

None.

## Known quirks

- w98 selects the 3Dfx Voodoo2 renderer through registry overrides.
- For the Modern Patch, w98 places the stock Glide 2 driver in `drivers\glide2x` and turns off windowed mode. On a stock install these settings have no effect, and the cursor addresses in `games/nfs3.ini` (`mouseabs=`) may not match.
