# Spider-Man

| | |
|---|---|
| Edition tested | US release (Activision, 2001) |
| Volume label | `Spiderman` |
| Disc layout | Data plus 1 CD audio track (use `.cue`/`.bin`) |
| Disc needed to play | Yes. The game looks for `E:\Setup\SpideyPC.exe`. |
| Installer | Wise installer behind a DemoShield front end; the game files are plain files in `Setup` |
| Install folder | `D:\Spiderman` (about 460 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches the menus |

## Install on a Mac without Windows

```sh
tools/install/install spiderman game.cue -o ~/w98/spiderman
```

The recipe copies the executable, `binkw32.dll`, both `.pkr` archives and `texture.dat` from `Setup`, which is the largest install.

The exact steps are in `tools/install/games/spiderman.recipe`.

Then play it directly or build a package:

```sh
build/w98 spiderman --data ~/w98/spiderman --iso game.cue
tools/pack spiderman --from ~/w98/spiderman/D/Spiderman --disc game.cue
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\Autorun.exe` and click Install, or run `E:\Setup\Setup.exe`.
2. Accept the license.
3. Set the destination to `D:\Spiderman`.
4. On Select Install Size choose the largest option.
5. Skip DirectX 8 if you can.

## Registry and C:\WINDOWS files

None needed. Setup writes `HKLM\Software\Activision\Spiderman` and `C:\WINDOWS\Spidey.ini` for its launcher only.

## Runtime DLLs and codecs

None. The Bink video library ships with the game.

## Known quirks

- No special settings are needed.
