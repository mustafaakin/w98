# Airfix Dogfighter

| | |
|---|---|
| Edition tested | European release (Paradox Entertainment, 2000; English, French, German, Italian) |
| Volume label | `Dogfighter` |
| Disc layout | Data plus 10 CD audio tracks (use `.cue`/`.bin`) |
| Disc needed to play | Yes. The game checks the label and plays its music from the CD audio tracks. Keep the exact mixed-case label `Dogfighter`. |
| Installer | InstallShield 6 |
| Install folder | `D:\Airfix` (about 326 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install airfix game.cue -o ~/w98/airfix
```

Needs `unshield` (`brew install unshield`). The recipe extracts the groups `Airfix Dogfighter`, `grpWorldWide` and `langEnglishUS` from `data1.cab`/`data2.cab`, creates the empty `User` folders, and takes `msvcrt.dll` from `directx.cab`.

The exact steps are in `tools/install/games/airfix.recipe`.

Then play it directly or build a package:

```sh
build/w98 airfix --data ~/w98/airfix --iso game.cue
tools/pack airfix --from ~/w98/airfix/D/Airfix --disc game.cue --deps ~/w98/airfix
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\Setup.exe` and choose English.
2. Click Install Airfix Dogfighter.
3. Set the destination to `D:\Airfix` and finish. Skip the separate Install DirectX 7 button.

## Registry and C:\WINDOWS files

The recipe writes these for you.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Paradox Entertainment\Airfix Dogfighter\Path]
@="D:\\Airfix"
```

## Runtime DLLs and codecs

- `msvcrt.dll`, required. The recipe extracts it from `directx.cab` on the disc.
- `ir50_32.dll` (Indeo 5), optional, for the two intro videos. It is not on this disc. The game runs without it; pass `--runtime <folder>` to add your own copy. If `tools/pack` insists on it, add `--allow-missing`.

## Known quirks

- w98 selects the Glide renderer (`current_device=3DFX (Glide2.x)` in `system.ini`) and confirms the setup dialog automatically.
- The label check is case-sensitive, so keep the original image rather than rebuilding it with an uppercase label.
