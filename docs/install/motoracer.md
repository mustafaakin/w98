# Moto Racer

| | |
|---|---|
| Edition tested | European release, build 2.32 (Delphine Software, 1997; six languages) |
| Volume label | `MOTO_RACER` |
| Disc layout | Data plus 12 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | Yes. The game expects the disc and plays music from the CD audio tracks. |
| Installer | InstallShield 3 (`DISK1\DATA.Z`) behind a custom launcher |
| Install folder | `D:\MotoRacer` (about 75 MB) |
| w98 status | playable |
| No-Windows install | None. Run the original setup. |

## Why the original setup is needed

The files in `DISK1\DATA.Z` can be unpacked with `tools/install/is3.py`, but that is not enough. Setup stores a `PId` value derived from the product ID of the Windows installation it ran on, and the game checks the pair at startup. Install the game in Windows and bring both values along.

## Install in a Windows 98 VM

Set up the VM as described in [Using Windows or Wine](README.md#using-windows-or-wine), with the game drive as `D:` and the CD as `E:`.

1. Run `E:\SETUP.EXE` and click Install. Choose English if asked.
2. Set the destination to `D:\MotoRacer`.
3. Keep both components, Front End and Tracks, selected.
4. Answer No when asked to install DirectX 3.
5. Export the two registry keys:

```bat
regedit /e D:\moto.reg "HKEY_LOCAL_MACHINE\Software\DelphineSoft"
regedit /e D:\win.reg "HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion"
```

6. Shut down the VM and copy `D:\MotoRacer`, `moto.reg` and `win.reg` to the Mac.
7. Edit `win.reg` so that only the `[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion]` header and its `"ProductId"` line remain. The rest is unrelated system data.

`win.reg` now holds your Windows product ID. Keep it private.

## Run or pack

```sh
tools/pack motoracer --from ~/w98/motoracer/D/MotoRacer --disc game.cue --reg moto.reg --reg win.reg
```

To run without packing:

```sh
tools/install/install reg2tsv moto.reg > ~/w98/motoracer/registry.tsv
tools/install/install reg2tsv win.reg >> ~/w98/motoracer/registry.tsv
build/w98 motoracer --data ~/w98/motoracer --iso game.cue
```

Wine is a poor fit here: the setup is 16-bit and depends on a Windows product ID being present. Use a VM.

## Registry and C:\WINDOWS files

This is what the export should contain. The two placeholders come from your own install.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\DelphineSoft\MotoRacer\CurrentVersion\Moto]
"DataPath"="E:\\"
"SavingPath"="D:\\MotoRacer"
"InstallType"=dword:00000003
"Language"="ENGLISH"
"Version"=dword:00000000
"PId"=dword:<from your install>

[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion]
"ProductId"="<your Windows product ID>"
```

No files on `C:` are needed.

## Runtime DLLs and codecs

None.

## Known quirks

- w98 starts the game with `-D3D` to select Direct3D.
- w98 raises the race resolution from 320x240 to 640x480. This fix matches build 2.32.
- The menus use the mouse.
