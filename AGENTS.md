# w98 for coding agents

w98 runs Windows 95/98 (and some 16-bit Windows and DOS) games on Apple Silicon Macs and iPad. A game is shipped as one
`.w98` file holding its installed files, settings and disc image. This file covers turning a disc image into such a package.

## Rules

- **Do not bypass DRM or copy protection.** Don't crack executables, patch out disc or license checks, fetch no-CD
  executables, or look up CD keys. Implementing ordinary disc, drive and filesystem behavior faithfully is fine. If a game
  is stopped by protection such as SafeDisc or SecuROM, set `status=blocked` with a short `note=` and tell the user.
- Work only with images the user provides. Don't download games.
- Never put CD keys, product IDs or personal names in recipes, docs or packages meant for sharing.
- Test headless (`--headless`, `W98_MUTE=1`) and kill only the w98 processes you started.

## Build

Needs an Apple Silicon Mac with the Xcode command line tools and Python 3.9 or later.

```sh
xcode-select --install            # if clang is missing
brew install unshield cabextract  # for InstallShield 5+ and Microsoft cabinets
make -j8                          # -> build/w98
```

## From disc to package

```sh
tools/w98make --detect game.cue            # which game is this?
tools/w98make game.cue -o game.w98         # detect, install, pack, smoke test
build/w98 game.w98                         # play
```

The input may be an image, a folder containing one, a folder of disc contents, or an installed game folder.
Useful flags: `--id ID`, `--recipe FILE`, `--deps DIR` (Windows DLLs), `--full-test`, `--no-test`, `--keep DIR`.

| Exit | Meaning | What to do |
|---|---|---|
| 0 | Done | Look at `build/w98make/<id>/<id>.png` to confirm. |
| 1 | Install or pack failed | Read the message. Missing DLLs go in `--deps DIR`. |
| 3 | Unknown disc or other edition | Adapt a recipe or bring the game up (below). |
| 4 | Known game without automatic install | Follow `docs/install/<id>.md`. |
| 5 | Smoke test failed | Read `build/w98make/<id>/<id>.log` and see Debugging. |

The same steps by hand:

```sh
tools/install/install <id> game.cue -o work/<id>
build/w98 <id> --data work/<id> --iso game.cue --headless --timeout 20 --shots work --script "15 shot a"
tools/pack <id> --from work/<id> --disc game.cue -o <id>.w98
```

## Adapting a recipe

Each game has up to three files:

- `tools/install/games/<id>.recipe` turns the disc into installed files (`tools/install/install --help` has the syntax).
- `recipes/<id>.ini` tells `tools/pack` what a package needs ([docs/PACKAGES.md](docs/PACKAGES.md)).
- `games/<id>.ini` holds runtime settings ([docs/CONFIG.md](docs/CONFIG.md)).

For a different edition of a known game:

1. Compare: `python3 tools/install/disc.py info game.iso` and `python3 tools/install/disc.py ls game.iso`.
2. Copy the recipe and fix the paths: `cp tools/install/games/<id>.recipe /tmp/<id>.recipe`.
   For InstallShield, `unshield g data1.cab` lists the file groups. Language folders and group names often differ.
3. Try it: `tools/w98make game.iso --id <id> --recipe /tmp/<id>.recipe --full-test`.
4. If `tools/pack` reports missing files, adjust the `require=` lines in `recipes/<id>.ini`. Add a second
   `disclabel=` line for the new label.
5. `fixup at ... skipped` in the log means a `patch=` line was written for another build. It is harmless to leave.

To support both editions permanently, make the differences optional with `copy?`, or add a new id with its own three files.

## Bringing up an unknown game

Pick a short lowercase id. Keep scratch work in `build/work/<id>/`.

**1. Inspect.** `tools/w98make --detect` already lists the installer type, programs and known protection.

```sh
W=build/work/mygame; mkdir -p $W/data/D $W/data/C/WINDOWS/SYSTEM
python3 tools/install/disc.py extract game.iso $W/disc
python3 tools/pe.py $W/disc/GAME.EXE       # 32-bit imports and sections (-v for every function)
python3 tools/ne.py $W/disc/GAME.EXE       # 16-bit imports
```

`ddraw`, `d3d*`, `glide2x`, `opengl32` in the imports suggest `gfx=`. Many games load these at run time, so also
`strings GAME.EXE | grep -i '\.dll'`. Section names like `stxt774` or `.cms_t` point to copy protection.

**2. Extract** into `$W/data/D/MyGame`.

| Format | Command |
|---|---|
| Plain files | `cp -R` |
| InstallShield 5+ (`ISc(`) | `unshield -g 'Group' -d out data1.cab` |
| InstallShield 3 (`*.Z`) | `python3 tools/install/is3.py DATA.Z out` |
| Cabinet (`MSCF`) | `cabextract -d out file.cab` |
| MSI | `msiextract` (msitools) |
| Inno Setup | `innoextract -d out setup.exe` |
| NSIS, zip | `7zz x setup.exe` |

Strings in `setup.ins`, `*.inf`, `*.stf` or the setup executable usually reveal the folder layout, registry keys and ini
files. If nothing extracts the files, try running setup inside w98 ([docs/LIBRARY.md](docs/LIBRARY.md)), or ask the user to install in a Windows VM ([docs/install/README.md](docs/install/README.md)).

**3. Describe and run.** Create `games/mygame.ini`:

```ini
title=My Game
year=1998
exe=D:\MyGame\GAME.EXE
gfx=ddraw
controls=action
status=untested
```

```sh
W98_MUTE=1 build/w98 mygame --data $W/data --iso game.iso --saves $W/saves --shots $W \
    --headless --stats --timeout 30 --script "10 shot a; 25 shot b" > $W/run.log 2>&1
```

For a quick try without any config: `tools/pack mygame --from DIR --exe GAME.EXE --disc game.iso`.

**4. Debug** until it reaches gameplay (next section).

**5. Write the recipes.**

```sh
tools/pack mygame --trace --recipe --data $W/data --disc game.iso   # -> recipes/mygame.ini
```

Review the generated recipe: drop saved progress and personal values, and require only files a fresh install has.
Then write `tools/install/games/mygame.recipe`, starting with a distinctive `need` line so detection works:

```
dir MyGame
exe GAME.EXE
need SETUP/MYGAME.DAT
copy GAME
copy? REDIST/MSVCRT.DLL | C:/WINDOWS/SYSTEM/
reg HKLM\Software\Vendor\MyGame | Path | {dir}
```

Finish with `tools/w98make game.iso`, set `status=`, and add `docs/install/mygame.md`. For a playable game also add
`pad=` and `touch=` controls and a `tests/play/mygame.txt` script.

## DOS games

`tools/w98make` recognizes known DOS games from their installed folder. For any other DOS game, name the start command:

```sh
tools/w98make ~/Games/KEEN --run KEEN1.EXE
tools/w98make ~/Games/MYGAME --id mygame --run 'cd MYGAME|MYGAME.EXE' --disc game.cue --set cycles=8000
tools/pack mygame --dos --from ~/Games/MYGAME --run MYGAME.EXE [--disc game.cue]   # without the smoke test
```

The folder becomes `C:` and the disc `D:`. DOS installers on a disc are not run automatically; ask the user for an
installed copy, or install it in DOSBox. No recipe is needed.

To keep a game in the catalog, add `games/dos-mygame.ini` with `dos=1`, `exe=C:\`, `gfx=dos`, `dosroot=DOS/dos-mygame`, `dosrun=` and
optionally `doscd=DOS/dos-mygame/cd` (see `games/dos-*.ini` and [docs/CONFIG.md](docs/CONFIG.md)). Add a line to `recipes/dos.sig` so
`tools/w98make` finds it ([docs/PACKAGES.md](docs/PACKAGES.md)). Local paths and fixes for one copy go in
`data/local/<id>.ini`. Configure the game's own setup for Sound Blaster 16 at
220h, IRQ 7, DMA 1 and 5, and General MIDI at 330h.

If it misbehaves: `W98_DOSTRACE=1` shows DOS and BIOS calls, `W98_DPMITRACE=1` memory and CD calls. Try `cycles=`,
`memsize=32`, `ems=0`, or `dpmi=0` to let a DOS extender use its own kernel.

## Debugging

| Symptom in the log | Try |
|---|---|
| `cannot load dependency x.dll` | Find the DLL on the disc (often in a DirectX or redist folder) and put it in `C/WINDOWS/SYSTEM`. |
| `unimplemented import` | `--lenient` to continue; implement it in `src/` if the game needs it. |
| `registry: no key` / `no value` | Add the value with `reg=`. Many such lines are harmless. |
| `MessageBox [...]` | Usually names the problem: missing disc, wrong path, wrong color depth. |
| Exits silently or hangs | `W98_FILES=1` and `W98_DEPS=deps.tsv` show the last files and keys touched. |
| Stuck on a dialog | `W98_UIDUMP=1` lists its controls; `autodialog=#<id>` clicks one. |
| Wrong colors, black GDI screen | `bpp=8`, `gdi=1`. |
| Crash in 3D | `--soft`, `--nojit`, `W98_D3D_DUMP=10`. |

Heavier tools: `-v`, `--trace` (very large; prefer `--script "wait 5; trace 1; wait 0.2; trace 0"`), `--break ADDR`,
`W98_TRACE16=1`, `W98_DOSTRACE=1`, and `python3 tools/dis.py EXE ADDR` (needs `cstool` from capstone).
`--stats` prints recent calls at exit. Check sound with `--meter` or `W98_WAV=out.wav`.

To drive a game interactively: `W98_DEV=me tools/dev build`, then `tools/dev start mygame --data ... --iso ...` in the
background and `tools/dev c mygame "key enter; wait 2"`.

Fix engine bugs generically in `src/` and keep per-game workarounds in `games/<id>.ini`.
[docs/DEV.md](docs/DEV.md) describes the engine layout and how to add APIs.
