# TOCA 2 Touring Cars

| | |
|---|---|
| Edition tested | European release (Codemasters, 1999; English, French, German, Italian, Spanish) |
| Volume label | `TOCA2` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | A Full install started without the disc in testing. Keep the image attached anyway. |
| Installer | InstallShield 5; all files are plain files on the disc |
| Install folder | `D:\Toca2` (about 287 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install toca2 game.iso -o ~/w98/toca2
```

The recipe reproduces the Full install for English: `Game` and `Data` from the disc, the English launcher and pit radio under `Game`, and the Indeo 5 codec from `Dlls`.

The exact steps are in `tools/install/games/toca2.recipe`.

Then play it directly or build a package:

```sh
build/w98 toca2 --data ~/w98/toca2 --iso game.iso
tools/pack toca2 --from ~/w98/toca2/D/Toca2 --disc game.iso --deps ~/w98/toca2
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\go.exe` or `E:\SETUP.EXE` and choose English.
2. Set the destination to `D:\Toca2`.
3. Choose the full installation.
4. Decline DirectX 6. Accept DirectX Media, or copy `Dlls\Ir50_32.dll` yourself.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Codemasters\Toca2]
"CardHintIndex"=dword:00000000
"Language"=dword:00000000
"Install"=dword:00000002
"CD_Drive"="D:\\Toca2\\Data"
"GameDirectory"="D:\\Toca2\\Game"
"CD_Letter"="E:"
"Uninstall"="D:\\Toca2"
"Windir"="C:\\WINDOWS\\"
"Speechdir"="D:\\Toca2\\Data"
```

## Runtime DLLs and codecs

`ir50_32.dll` (Indeo 5) for the videos. The recipe copies it from `Dlls` on the disc.

## Known quirks

- `TC2.exe` refuses to start on its own. w98 passes the launcher arguments `"D:\Toca2\Game" "D:\Toca2\Data" 0 nn`, so keep that folder.
