# Chicken Invaders

| | |
|---|---|
| Edition tested | The official freeware release, version 1.30 (InterAction studios, 2002), `ChickenInvadersInstaller130.exe` |
| Installer | Inno Setup 3.0.5 |
| Install folder | `D:\Chicken` (about 9 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install chicken ChickenInvadersInstaller130.exe -o ~/w98/chicken
```

Pass the installer `.exe` itself. The recipe unpacks its files directly. `innoextract -e -d out ChickenInvadersInstaller130.exe` (`brew install innoextract`) is the general tool for Inno Setup; copy the contents of `out/app` to `D/Chicken`. The built-in reader only knows the 1.30 installer.

The exact steps are in `tools/install/games/chicken.recipe`.

Then play it directly or build a package:

```sh
build/w98 chicken --data ~/w98/chicken
tools/pack chicken --from ~/w98/chicken/D/Chicken
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Copy the installer into the VM and run it.
2. Set the destination to `D:\Chicken` and finish.

## Registry and C:\WINDOWS files

None needed.

## Runtime DLLs and codecs

None.

## Known quirks

- No special settings are needed.
