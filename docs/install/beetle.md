# Beetle Crazy Cup

| | |
|---|---|
| Edition tested | European release (Infogrames / Xpiral, 2000; English, French, German, Spanish) |
| Volume label | `Beetle` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. The game looks for `E:\beetle.cd` and plays its videos from the disc. |
| Installer | Custom Xpiral installer (`data\Install.exe` with an uncompressed `data\install.dat`) |
| Install folder | `D:\Beetle` (about 344 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches the menus |

## Install on a Mac without Windows

```sh
tools/install/install beetle game.iso -o ~/w98/beetle
```

The recipe unpacks `data\install.dat` with a built-in reader, including the music. It also writes two small files the game expects:

- `Config\beetle.cfg`: display settings (640x480, 16 bit), as `VideoSetup.exe` would write them.
- `Config\dx.dat`: the marker the game writes after its DirectX 7 check passes. Without it the check probes DirectMusic and stops with "You must install DirectX 7".

The exact steps are in `tools/install/games/beetle.recipe`.

Then play it directly or build a package:

```sh
build/w98 beetle --data ~/w98/beetle --iso game.iso
tools/pack beetle --from ~/w98/beetle/D/Beetle --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\Setup.exe`, choose English and click Install.
2. Set the installation directory to `D:\Beetle` and tick "Install music into hard disk".
3. Skip the DirectX 7 and DirectX Media installers.
4. Start the game once in Windows so that `VideoSetup.exe` writes `Config\beetle.cfg` and the game writes `Config\dx.dat`.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Xpiral\Beetle Crazy Cup]
"Path"="D:\\Beetle"
```

## Runtime DLLs and codecs

None. w98 decodes the MPEG videos itself.

## Known quirks

- The first start asks you to create a player profile.
- w98 applies a timing fix to `beetle.exe` in memory. It only matches this build of the executable.
