# Captain Claw

| | |
|---|---|
| Edition tested | Retail CD, version 1.2 (Monolith, 1998) |
| Volume label | `Claw` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes, even after a Full install. The movies stay on the disc. |
| Installer | InstallShield 3; the game files are plain files on the disc |
| Install folder | `D:\Claw` (about 120 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install claw game.iso -o ~/w98/claw
```

The recipe copies the contents of `CLAW` and `DATA\CLAW.REZ` into one folder, which is the Full install.

The exact steps are in `tools/install/games/claw.recipe`.

Then play it directly or build a package:

```sh
build/w98 claw --data ~/w98/claw --iso game.iso
tools/pack claw --from ~/w98/claw/D/Claw --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\AUTORUN.EXE` and choose Install, or run `E:\SETUP.EXE`.
2. Enter any name and location.
3. Choose Full. To skip DirectX 5, choose Custom and keep every component except DirectX.
4. Set the destination to `D:\Claw`.

## Registry and C:\WINDOWS files

Setup writes only this value. The game adds its own settings on first run.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Monolith Productions\Claw\1.0]
"WorkingDirectory"="D:\\Claw"
```

## Runtime DLLs and codecs

None required. `GM.DLS` is optional and improves MIDI music.

## Known quirks

- No special settings are needed.
