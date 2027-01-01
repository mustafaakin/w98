# UEFA Champions League 99/00

| | |
|---|---|
| Edition tested | European release (Eidos / Silicon Dreams, 2000) |
| Volume label | `UEFA2000` |
| Disc layout | Data plus 1 CD audio track (use `.cue`/`.bin`) |
| Disc needed to play | Yes. All game data is read from `E:\Gamedata`. |
| Installer | InstallShield 5.1 |
| Install folder | `D:\UEFACL` (about 3 MB) |
| w98 status | reaches the menus |
| No-Windows install | Verified: the result boots in w98 and reaches the menus |

## Install on a Mac without Windows

```sh
tools/install/install uefa game.cue -o ~/w98/uefa
```

Needs `unshield` (`brew install unshield`). The recipe extracts the `Program Executable Files` group of `Setup\disk1\data1.cab`.

The exact steps are in `tools/install/games/uefa.recipe`.

Then play it directly or build a package:

```sh
build/w98 uefa --data ~/w98/uefa --iso game.cue
tools/pack uefa --from ~/w98/uefa/D/UEFACL --disc game.cue
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\backdrop.exe` or `E:\Setup\disk1\SETUP.EXE`.
2. Accept the license and set the destination to `D:\UEFACL`.
3. Let setup finish. It may run the DirectX 7 and DirectX Media installers.

## Registry and C:\WINDOWS files

The game creates `C:\UEFA2000.cfg` itself.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Silicon Dreams Studio Ltd\UEFA Champions League Season 1999-00\GENERAL]
"SRCDIR"="E:\\SETUP\\DISK1\\"
"TARGETDIR"="D:\\UEFACL"
"SHORTCUTDIR"="D:\\UEFACL\\ShortCuts"
"SRCDRIVE"="E"
"LANGUAGE"="ENGLISH"
"D3DCONFIG"="AUTO"
"CARD"=""
"RUNVERSION"=""
"VIDEOCARD"="3dfx Voodoo3"
```

## Runtime DLLs and codecs

None. w98 decodes the MPEG videos itself.

## Known quirks

- No special settings are needed.
