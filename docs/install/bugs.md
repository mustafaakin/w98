# Bugs Bunny: Lost in Time

| | |
|---|---|
| Edition tested | European multilingual release, version 1.0 (Infogrames, 1999) |
| Volume label | `bblit` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. Levels and speech are read from `E:\Datas`. |
| Installer | InstallShield 5.5; nearly all files are plain files on the disc |
| Install folder | `D:\BugsBunny` (about 120 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install bugs game.iso -o ~/w98/bugs
```

The recipe copies `Datas\bin`, `Datas\data`, `Datas\track` and the launcher, then takes `bugs.ini` from the `Ini English` group of `Datas\data1.cab` with `unshield`. This matches the Recommended install.

The exact steps are in `tools/install/games/bugs.recipe`.

Then play it directly or build a package:

```sh
build/w98 bugs --data ~/w98/bugs --iso game.iso
tools/pack bugs --from ~/w98/bugs/D/BugsBunny --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\Setup.exe` and choose English.
2. Set the destination to `D:\BugsBunny`.
3. Choose Recommended.
4. Decline the DirectX installation.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_CURRENT_USER\Software\Infogrames\Bugs Bunny Lost In Time]
"installation path"="D:\\BugsBunny"
"version"="1.0"
```

## Runtime DLLs and codecs

None for the default OpenGL path. The alternative Glide renderer `hv3dfx.dll` needs `msvcrt.dll`.

## Known quirks

- w98 starts `bin\bugs.exe` directly with the arguments the launcher would pass (`/opengl /full /b00`).
- A fresh install starts at 512x384. Change the resolution in the game options.
