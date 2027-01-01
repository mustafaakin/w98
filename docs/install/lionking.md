# The Lion King Activity Center

| | |
|---|---|
| Edition tested | US release, version 1.0 (Disney Interactive, 1995) |
| Volume label | `LION_KING_A` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. The game runs straight from `E:\LKAC.EXE`. |
| Installer | Microsoft Setup Toolkit, 16-bit (`SETUP.MST`) |
| Install folder | `D:\LIONKING` (empty; holds saved progress) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install lionking game.iso -o ~/w98/lionking
```

No game files are copied. The recipe creates the empty save folder `D:\LIONKING` and records it in `C:\WINDOWS\LKAC.INI`.

The exact steps are in `tools/install/games/lionking.recipe`.

Then play it directly or build a package:

```sh
build/w98 lionking --data ~/w98/lionking --iso game.iso
tools/pack lionking --from ~/w98/lionking/D/LIONKING --disc game.iso --deps ~/w98/lionking
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\AUTORUN.EXE` and click Install, or run `E:\SETUP.EXE`.
2. Click Continue.
3. Enter `D:\LIONKING` as the folder for saved pictures.
4. Restart Windows when asked.

## Registry and C:\WINDOWS files

No registry entries. The recipe writes this file for you.

`C:\WINDOWS\LKAC.INI`

```ini
[Names]
Directory=D:\LIONKING
```

## Runtime DLLs and codecs

None. Setup installs the 16-bit Video for Windows runtime, but w98 decodes the game's Cinepak and Gryphon (ARBC) videos itself and loads the game's two fonts from the disc.

## Known quirks

- This is a 16-bit Windows game. w98 runs it on an 8-bit (256 color) desktop.
- Type a name, then click Done. You can drag pieces, or click one and click again where it goes.
- w98 blocks the keys that open hidden menus.
