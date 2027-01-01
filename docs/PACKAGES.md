# Game packages

One file per game, `.w98`, that holds everything needed to play. There is no installer on the device:
a package is prepared on a computer from the user's own disc image, and the user drops it into the app.

```sh
tools/pack caesar3                                   # -> build/packages/caesar3.w98
build/w98 build/packages/caesar3.w98                 # or double-click it in Finder
```

## Format
A plain zip with the extension `.w98`. Any zip tool can create and inspect it.

```
game.ini        the same keys as games/<id>.ini, plus id= and format=1
registry.tsv    only the registry keys this game needs (key<TAB>name<TAB>type<TAB>hex)
D/<GameDir>/    installed files
C/...           files the game expects on C: (ini files, runtime DLLs, codecs, fonts)
dos/            C: of a DOS game
disc/           the disc image (.iso, or .cue with its .bin files, or .mds/.mdf)
art/cover.jpg, art/shot.jpg
models/         optional AI upscaler model
```

- Only `game.ini` and the executable are required.
- `id=` names the save folder and selects built-in fixups. Without it the file name is used.
- `disc=` in `game.ini` is the path inside the package (`disc/game.cue`). If it is absent, the first image in `disc/` is used.
- A missing `status=` counts as `playable`.
- Disc images and files over 256 KB are stored uncompressed and read in place with `pread`. Smaller files are deflated.
  A large deflated entry still works, but it is inflated to a scratch file first.
- Zip64 is supported for packages over 4 GB. Contents may sit inside one wrapping folder.
- File names are UTF-8 in the zip and appear to the game as Windows-1252. Lookups ignore case.
- Empty folders need their own zip entry.

## Runtime
`w98 path/to/game.w98 [flags]` mounts the package read-only as the lower layer of the VFS and as the disc.
It never falls back to `data/`, `games/` or the disc folder. All usual flags work.

Saves go to `saves/packages/<id>` in the project, or to `~/Library/Application Support/w98/saves/<id>` when
w98 runs outside the project. `--saves` overrides this. Replacing a package keeps its saves.

Code is in `src/pack/`: `zip.cpp` (zip/zip64 reader), `meta.cpp` (metadata for frontends), `pack.cpp` (mounting and
the file calls `src/vfs.cpp` goes through), `deps.cpp` (tracing).

## Building a package
```sh
tools/pack <id> [-o out.w98]                              # from the local install in data/
tools/pack <id> --from <installed dir> --disc <image>     # from your own copy
tools/pack <id> --from <id>-data --disc <image>           # from the output of tools/install/install
tools/pack mygame --from <dir> --exe game.exe [--disc <image>] [--title T]   # a game without a recipe
tools/pack --info file.w98 [--verify]
tools/pack --list
```

| Option | Meaning |
|---|---|
| `--deps <dir>` | Folder with Windows components (`msvcrt.dll`, codecs, fonts) or a copy of `C:`. Repeatable. |
| `--reg <file>` | Extra registry entries, `.reg` or `.tsv`. Repeatable. |
| `--set NAME=VALUE` | Supplies a value the recipe asks for (`regask`). |
| `--user NAME` | Player name for templated values (default `Player`). |
| `--cover`, `--shot` | Art. Defaults to `data/art/`. |
| `--check` | Only check that everything needed is present. |
| `--allow-missing`, `--no-disc` | Pack anyway. |

With `--from`, nothing is taken from the local install. If `--from` points at a data folder made by
`tools/install/install` (or at the game folder inside one), its `C:` files and `registry.tsv` are used automatically.
See [install/README.md](install/README.md).

Components are looked up in `--deps`, the install folder, and then loose on the disc image.

## DOS games
```sh
tools/pack dos-doomsw                                            # a known game from the local install
tools/pack dos-ewj --from ~/Games/EWJ [--disc game.cue]          # a known game from your own copy
tools/pack keen --dos --from ~/KEEN --run KEEN1.EXE [--disc game.iso] [--title "Commander Keen"] [--set cycles=3000]
tools/w98make ~/KEEN --run KEEN1.EXE                             # the same, followed by a smoke test
```

A DOS package has `dos=1` in `game.ini`. `dosroot=dos` names the folder that becomes `C:` (the default when absent),
`dosrun=` the commands that start the game, and `doscd=disc/game.cue` the disc image, which appears as `D:`.
`exe=` may be left out. The runtime reads both from inside the package and never looks outside it. Writes go to
`<saves>/dos`, and deleted files are remembered there too.

- DOS games need no recipe. The whole folder is packed. `--from` may also be a parent of the game folder.
- `--run` takes the start command. Repeat it or join commands with `|`: `--run 'cd GAME|GAME.EXE'`. For a known game it
  replaces the built-in commands.
- `--set KEY=VALUE` adds a setting such as `cycles`, `memsize`, `ems` or `dpmi` ([CONFIG.md](CONFIG.md)).
- A known game with a CD needs its image. `tools/pack` finds it inside `--from` when it is there, and stores it only once.
  `--disc` also accepts a folder, stored as `cdrom/`.
- The MIDI sound bank `GM.DLS` is included when available locally or through `--deps`.
- An optional `recipes/<id>.ini` may add `require=` and `exclude=` lines.

`tools/w98make` recognizes installed DOS folders and their discs through `recipes/dos.sig`. Each line holds an id,
`files` or `disc`, and `|`-separated paths, separated by tabs. `NAME@SIZE` also requires that file size. A disc alone
is not enough, because DOS installers are not run automatically: install the game once and pass the installed folder.

## Recipes
`recipes/<id>.ini` describes what a package for that game needs. Keys may repeat.

| Key | Meaning |
|---|---|
| `install=D:\Dir` | Where the game lives. |
| `also=D:\Other` | Another installed folder. |
| `require=file` | File that must exist in the install folder. |
| `exclude=glob` | Files to leave out. |
| `disc=required\|optional\|none`, `disclabel=` | Whether a disc is needed and its expected label. |
| `regkey=KEY` | A key that must exist. |
| `reg=KEY\|NAME\|VALUE` | `VALUE` is text, `dword:N`, `hex:..`, `hex(T):..` or `expand:..`. |
| `regask=KEY\|NAME\|why` | A value tied to the user's own copy. Never stored in a recipe. |
| `ini=C:\file\|Section\|Key\|Value` | Generated ini content. |
| `blob=C:\file\|hex`, `empty=C:\file`, `dir=C:\dir` | Generated small file, empty file, folder. |
| `file=C:\file` | A file on `C:` the user supplies. |
| `dep=name.dll`, `optdep=name.dll` | Required or optional Windows component. Goes to `C:\WINDOWS\SYSTEM`, or `FONTS` for fonts. |
| `traced=play\|boot` | Whether the recipe was learned from a play script or a short boot. |

Values may use `{install}`, `{cd}` (`E:`), `{cdletter}` (`E`), `{windows}`, `{system}` and `{user}`.
Recipes hold no personal names or product keys.

Optional components (video codecs, fonts, the MIDI sound bank) are included whenever they are available, so a package
built locally is complete. Each one carries a comment naming a substitute where one exists: w98 has built-in Cinepak,
fallback MIDI instruments and host fonts, and Wine provides free replacements for several runtime DLLs.

Recipes were checked against fresh installs from `tools/install/install`. Where that installer has a recipe, its
registry and ini values are used.

To add or refresh a recipe: `tools/pack <id> --trace --recipe [--data <dir>] [--disc <image>] [--fresh <fresh install dir>] [--force]`.

## Dependency tracing
`W98_DEPS=out.tsv w98 <id>` records each distinct access once, tab-separated, ending with the calling API:

```
file    read|load|write|replace|create|stat|dir|list|delete|missing   path   base|save|disc|builtin|none
reg     open|get|over|enum|enumval|info|create|nokey|noval            key    name   type   hex
ini     get|missing                                                   file   section   key
module  load                                                          path
font    use|enum                                                      file   family
```

`tools/pack <id> --trace` runs `tests/play/<id>.txt` this way and writes `build/deps/<id>.tsv`.

## Mac
- Double-click a `.w98` in Finder to play it. `tools/bundle.sh` registers the type.
- The library lists packages in `<root>/packages`, `<root>/build/packages` and `~/Library/Application Support/w98/packages`
  (`W98_PACKAGES` overrides the last one).
- Game › Open Game Package, or dropping a package on the library window, adds it to the library.
- Packages are played in place with the settings saved for that game.
- A local install in `data/` wins over a package with the same id.

## iPad
- Import with the Import button (Files, iCloud Drive, external drives), by opening a `.w98` in Files, through AirDrop
  or the share sheet, by dragging one onto the library, or by copying it into On My iPad › w98.
- Packages are kept in `Documents/packages/<id>.w98` and played in place. Files arriving in the Inbox are moved;
  files elsewhere are copied once, after a free-space check.
- An imported package replaces the catalog entry with the same id.
- Each installed game shows its size. Remove it from its page or by long-pressing its card. Saves stay in
  `Documents/saves/packages/<id>` and return when the game is imported again.
- `ios/sync.sh` copies DOS games in the loose layout, keeping their place under `data/`.
- Games installed in the older loose layout can be removed the same way. Shared `C:` files and the registry stay.

The document type is `com.w98.package`. It conforms to `public.data` only; declaring it an archive makes Files unzip it.

## Tests
- `tests/pack/run.sh`: zip, zip64 and VFS tests.
- `GAMES="nfs2 caesar3" BIN=build/w98 tests/pack/play.sh`: plays `build/packages/<id>.w98` in a sandbox that denies
  access to `data/`, `games/` and the disc images.
- `ios/UITests/PackageUITests.swift`: import, play, remove and re-import (`TEST_RUNNER_W98_PKG=<chicken.w98>`).
