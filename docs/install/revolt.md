# Re-Volt

| | |
|---|---|
| Edition tested | US release, version 1.0 (Acclaim, 1999) |
| Volume label | `REVOLT` |
| Disc layout | Data plus 14 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | Yes. The game checks the disc and plays music from the CD audio tracks. |
| Installer | InstallShield 5; all files are plain files on the disc |
| Install folder | `D:\ReVolt` (about 130 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install revolt game.cue -o ~/w98/revolt
```

The recipe copies the contents of `revolt` and the original `SecuROM\revolt.exe`, creates the `times` folders, and adds the registry keys setup writes.

The exact steps are in `tools/install/games/revolt.recipe`.

Then play it directly or build a package:

```sh
build/w98 revolt --data ~/w98/revolt --iso game.cue
tools/pack revolt --from ~/w98/revolt/D/ReVolt --disc game.cue
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\Go.exe` or `E:\SETUP.EXE`.
2. Set the destination to `D:\ReVolt`.
3. Choose Full.
4. Decline DirectX 6.1.

## Registry and C:\WINDOWS files

Setup creates the empty key `HKLM\Software\zzzzzz`. The game hangs at startup without it. All other settings get defaults on first run.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Acclaim\Re-Volt\1.0]
"Version"="v1.00"

[HKEY_LOCAL_MACHINE\Software\zzzzzz]
```

## Runtime DLLs and codecs

None.

## Known quirks

- Use a full `.cue`/`.bin` image of your disc.
