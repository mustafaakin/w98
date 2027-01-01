# Configuration reference

## Per-machine settings

`w98.local` in the project root holds settings for one machine. It is not checked in. Each line is `KEY=VALUE`, and an
environment variable of the same name wins.

| Setting | Default | Meaning |
|---|---|---|
| `W98_DISCS` | `<root>/discs` | Folder that `disc=` paths are relative to. `~/` is expanded. |
| `W98_TEAM` | team of your Apple Development certificate | Apple developer team for signing the iPad app. |
| `W98_BUNDLE_ID` | `dev.w98.t<team>.app` | Bundle id of the iPad app. |
| `W98_DEVICE` | first connected iPad, else iPhone | UDID of the device used by `ios/*.sh`. |

The project root is found by walking up from the executable to a folder that has `games/` beside `src/games.h`,
`recipes/` or `data/`. `W98_ROOT` overrides it.

### Local game settings

The catalog in `games/` uses conventional locations:

- `disc=<id>` finds `<discs>/<id>.cue`, `.mds`, `.iso`, `.bin` or `.img`, or the first image inside `<discs>/<id>/`.
- Windows games are installed in `data/D/<folder>`.
- DOS games live in `data/DOS/<id>/`, with their disc image at `data/DOS/<id>/cd.<ext>` or inside `data/DOS/<id>/cd/`.

To point elsewhere, or to keep settings that only fit your copy, create `data/local/<id>.ini` with the same syntax.
Its keys override those in `games/<id>.ini` (`reg` and `patch` lines are added):

```ini
disc=Classics/Caesar III.iso
```

## games/<id>.ini

One `key=value` per line, no spaces around `=`, comments on their own lines starting with `#`. Only `exe` is required.
`reg`, `patch` may repeat; for every other key the last line wins. The same keys go into `game.ini` inside a package.

### Identity and launch

| Key | Meaning |
|---|---|
| `title` | Name shown to the user. |
| `year` | Release year. DOS games also use it to pick a default speed. |
| `num` | Sort order in the catalog. |
| `exe` | Windows path of the executable, such as `D:\Game\game.exe` or `E:\game.exe`. |
| `alt` | Executable used instead with `--soft`. |
| `args` | Command line arguments. |
| `disc` | Disc image relative to the disc folder, or a name without extension (see above). Mounted as `E:`. |
| `gfx` | `glide`, `d3d`, `opengl`, `ddraw`, `gdi` or `dos`. `gdi` turns on window presentation from the start. |
| `controls` | `race`, `action`, `soccer`, `flight` or `mouse`. Selects default controls. |
| `status` | `untested`, `boots`, `menus`, `playable`, `broken` or `blocked`. Anything but `playable` implies `--lenient`. |
| `note` | One short line shown to the user. |
| `id`, `format` | Written by `tools/pack` into a package's `game.ini`. `id` names the save folder. |

### Fixups and seeded settings

| Key | Meaning |
|---|---|
| `reg=KEY\|NAME\|VALUE` | Override a registry value. `VALUE` is text or `dword:N`. Repeatable. |
| `patch=ADDR:OLD:NEW` | Replace bytes in the loaded executable (hex). Skipped when `OLD` does not match. Repeatable. |
| `copy.N=SRC\|DST` | Copy a game file into the save overlay before launch. |
| `ini.N=FILE\|SECTION\|KEY\|VALUE` | Set an ini value in the save overlay. Relative paths start at the executable's folder. |

`reg`, `copy.N` and `ini.N` are not applied with `--soft`.

### Display and windows

| Key | Default | Meaning |
|---|---|---|
| `bpp` | 16 | Desktop color depth: 8, 16, 24 or 32. |
| `desktopw`, `desktoph` | 640, 480 | Desktop size. `desktoph` defaults to 3/4 of `desktopw`. |
| `gdi` | auto | `1` presents GDI drawing as the main output, `0` never does. On for `gfx=gdi`. |
| `ui` | auto | `1` enables the window system at start, `0` disables it. On for `gfx=gdi`. |
| `legacyui` | 0 | `1` uses the older minimal window layer (on for nfs2, wc98, tarzan, caesar3, fifa98). |
| `syspal` | 0 | `1` answers `GetSystemPaletteEntries` on truecolor desktops too. |
| `fsmenu` | 0 | `1` lets the menu bar open over a fullscreen game. |
| `autodialog` | off | Click through dialogs: `1` for common buttons, or a comma list of labels and `#id`s. |
| `openfile`, `savefile` | cancel | Path returned by file open and save dialogs. |
| `startcmd` | | Menu command id posted once a WinDirect game starts. |

### 3D

| Key | Default | Meaning |
|---|---|---|
| `glidevsync` | 0 | `1` forces vsync for Glide. |
| `glvsync` | game's choice | `1` forces vsync for OpenGL, `0` forces it off. |
| `gldriver` | | Guest DLL that intercepts the pixel format and swap calls. |
| `d3d_maxtex` | 2048 | Largest texture size reported by Direct3D. |

### Loader and system

| Key | Default | Meaning |
|---|---|---|
| `unload` | | Comma list of DLLs that are really unloaded on release, so each load gets fresh globals. |
| `dllnotify` | 1 | `0` stops thread attach and detach notifications to DLLs. |
| `helpers` | 1 | `0` stops small helper executables from running in-process. |
| `comfallback` | 1 | `0` stops loading native COM servers named in the registry. |

### 16-bit Windows

| Key | Default | Meaning |
|---|---|---|
| `win16` | auto | `1` enables 16-bit painting and palette behavior, `0` disables the 16-bit loader. |
| `w16ver` | 3.95 | `3.1` reports Windows 3.1. |
| `w16cbstack` | 1 | `0` gives callbacks from other fibers a private stack. |
| `dragdrop` | 0 | `1` lets a drag finish in games that pick up on one click and drop on the next. |

### Controls

| Key | Meaning |
|---|---|
| `pad=a,b,x,y,lb,rb,lt,rt` | Eight keys for the gamepad buttons. |
| `joystick=1` | Expose the gamepad as a joystick. |
| `joytriggers` | `1` maps the triggers to the joystick's second axis. Default on for `controls=race`. |
| `forcefeedback` | `0` hides force feedback. Default 1. |
| `padmode=hybrid` | Menu keys until the game polls the joystick, then analog axes with `pad=` keys. |
| `padmode=mouse` | The d-pad moves the pointer. Mappings may use `@click` and `@mouse2`. |
| `padmenu` | Menu keys for hybrid mode, in `pad=` order. Default `enter,esc`. |
| `padscene.N=file\|file;buttons[;up,down,left,right]` | With `padmode=mouse`, switch mapping when a matching file opens. |
| `touch=LABEL:key,...` | Main touch buttons on iPad (up to four). |
| `touch2=LABEL:key,...` | Extra touch buttons. Full layouts live in `ios/layouts/`. |
| `osd.KEY` | A touch layout key, as in `ios/layouts/README.md`. |
| `alias=from:to,...` | A host key also presses another key. |
| `blockkeys=ctrl,shift+esc` | Keys and combinations the game never sees. |
| `kidsafe=1` | Block Alt, F1, F10, Ctrl+Q and the Windows key, hide menu bars, ignore `WinExec`. |
| `mousecoalesce=1` | Merge buffered DirectInput mouse motion. |
| `mouseabs=X,Y` | Hex addresses of the game's cursor, so DirectInput motion follows the host pointer. Rarely needed. |
| `mouseauto` | For games that read relative mouse motion, find the game's cursor in memory and steer it to the pointer. On by default. `0` off, `menu` off during gameplay, `home` homes to a corner when no cursor is found, `1` also for scripted `move`/`click`. |

Key names: letters, digits, `f1`-`f12`, `esc enter space tab backspace shift ctrl alt rshift rctrl ralt up down left right
home end pgup pgdn ins del`, `[ ] - = . /`, `comma semicolon quote backslash`, `kp0`-`kp9`, `kpstar kpplus kpminus kpslash`.
`left+c` presses keys together.

Touch actions: `@click`, `@mouse2`, `@rclick` (right-click toggle), `@kbd`, `@hoverX/Y` (0 to 1), `@a @b @x @y @lb @rb @lt @rt
@back @start @up @down @left @right`, `@j1`-`@j10` (joystick buttons).

### DOS

| Key | Default | Meaning |
|---|---|---|
| `dos=1` | | Run as a DOS game. Set `exe=C:\` and `gfx=dos`. In a `.w98` package `exe` is optional. |
| `dosroot` | | Folder that becomes `C:`, relative to the data folder or absolute. In a package, a folder inside it (default `dos`). |
| `dosrun` | | Commands to run, separated by `\|`. |
| `doscd` | | CD image or folder, relative to the data folder. In a package, a path inside it (default: `disc=`, then the first image in `disc/`). |
| `dosseed.N` | | `path\|hex`: writes a file into the save overlay on the first launch. `path@offset\|hex` patches part of one. |
| `dossub.N` | | `path\|regex\|replacement`: rewrites lines of a text config on the first launch. |
| `dosalias.N` | | `name\|source`: serves another installed file under `name`. Ignored when `source` is absent. |
| `doskeys` | | Keys typed at startup, such as `?:c,2:space`. `?` waits until the game asks for a key, `*` until it has polled for a second; a number waits seconds. |
| `dosboost` | 0 | `1` fast-forwards up to the first wait in `doskeys`. |
| `cdletter`, `cddev` | D, MSCD001 | CD drive letter and MSCDEX device name. |
| `cycles` | auto | Instructions per millisecond, `auto` or `max`. |
| `memsize` | 16 | RAM in MB (2-512). |
| `dosver` | 5.0 | Reported DOS version. |
| `xms` | 1 | `0` disables XMS. `hide15` hides extended memory from INT 15h. |
| `umb` | 1 | `0` disables upper memory blocks. |
| `ems` | 1 | `0` disables EMS, a larger number sets its size in MB. |
| `dpmi` | 1 | `0` disables the DPMI host. `force` makes extenders such as CauseWay use it. |
| `dpmixlate` | 2 | Translation of DOS and BIOS calls from protected mode: 0 off, 1 on, 2 for 16-bit clients only. |
| `prefetch` | 0 | Emulate a prefetch queue of this many bytes for self-modifying code. |
| `mouse` | 1 | `0` hides the mouse driver. |
| `mouserel` | 0 | `1` forces relative mouse mode. |
| `mouseabs` | 0 | `1` keeps absolute mouse mode. |
| `mousew` | auto | Width of the mouse coordinate range, such as 320. |

DOS games write to `<saves>/dos`. `tools/pack dos-<id>` or `tools/pack <id> --dos --from DIR --run CMD` builds a package;
see [PACKAGES.md](PACKAGES.md).

## Command line

```
w98 <id | file.w98> [flags]
w98 --exe 'D:\Game\game.exe' --data DIR [flags]
w98 [--library]
```

| Flag | Meaning |
|---|---|
| `--list` | List the catalog. |
| `--library` | Open the library window (default with no arguments). |
| `--data DIR` | Data folder holding `C/`, `D/` and `registry.tsv`. Default `<root>/data`. |
| `--games DIR` | Catalog folder. Default `<root>/games`. |
| `--discs DIR` | Disc folder. |
| `--iso FILE` | Disc image to mount as `E:`. |
| `--saves DIR` | Folder for saves and other writes. |
| `--exe PATH`, `--args TEXT` | Override the executable and its arguments. |
| `--fullscreen` | Start fullscreen. |
| `--scale N` | 3D resolution multiplier. 0 fits the display. |
| `--msaa N` | Multisampling. Default 4. |
| `--upscale MODE` | `off`, `sharp`, `auto` or `ai`. |
| `--soft` | Disable Glide and use `alt=`. |
| `--joystick` | Treat the gamepad as a joystick. |
| `--padkeys` | Always map the gamepad to keys. |
| `--nojit` | Use the interpreter. |
| `--nonap` | Don't sleep in busy-wait loops. |
| `--lenient` | Unknown imports return 0 instead of stopping. |
| `--headless` | Run without a window. |
| `--timeout S` | Quit after S seconds. |
| `--script TEXT\|@FILE` | Run scripted input. |
| `--ctl FILE` | Read script commands from a named pipe. |
| `--shots DIR` | Where screenshots go. |
| `--slow F` | Stretch script waits and timeouts by F. |
| `--fakepad` | Attach a virtual gamepad for the `pad` command. |
| `--meter` | Log audio levels at exit. |
| `-v` | Verbose log. |
| `--trace` | Log every API call. |
| `--stats` | Log thread state and call counts at exit. |
| `--gstat` | Log 3D counters every 3 seconds. |
| `--break HEX` | Stop at a guest address and print its caller and arguments. Repeatable. |

### Script commands

Separate commands with `;` or newlines. `<seconds> <command>` runs at a fixed time.

`key K [ms]`, `down K`, `up K`, `type TEXT`, `move X Y`, `rmove DX DY`, `click X Y [ms]`, `rclick X Y [ms]`,
`mdown B`, `mup B`, `pad X Y BITS`, `wait S`, `shot NAME`, `fps`, `dump`, `stats`, `trace 0|1`, `verbose 0|1`,
`peek ADDR N`, `poke ADDR HEX`, `quit`. `touch NX NY` (0 to 1) and `tap X Y [ms]` go through cursor steering;
`mouse [menu|play|auto|debug|reset]` inspects or steers it.
`rec start [FILE]` and `rec stop` record video (see `W98_REC`).

`waitfor COND`, `repeat ACTION until COND [every=S] [timeout=S] [soft]`, `waitfile NAME [S] [KEY]` and `forget` wait on
game state. Conditions are listed in [DEV.md](DEV.md).

## Environment variables

### General

| Variable | Meaning |
|---|---|
| `W98_ROOT` | Project root. |
| `W98_DISCS` | Disc folder. |
| `W98_MUTE=1` | No sound output. |
| `W98_WAV=FILE` | Record audio to a WAV file. |
| `W98_REC=FILE` | Record presented frames as 60 fps video through `ffmpeg`, with timestamps and `W98_WAV` offsets in `FILE.csv`. If the script uses `rec start`, recording waits for it. macOS only. |
| `W98_AUTODIALOG` | Overrides `autodialog=`. |
| `W98_NOJIT=1` | Same as `--nojit`. |
| `W98_NO_METALFX=1` | Don't use MetalFX upscaling. |
| `W98_MODEL=FILE` | AI upscaler model. |
| `W98_LOGS=DIR` | Where the library writes game logs. |
| `W98_PACKAGES=DIR` | Replaces `~/Library/Application Support/w98/packages` as a folder the Mac library scans. |
| `W98_PREFS=NAME` | Preferences domain. |

### Debugging

| Variable | Meaning |
|---|---|
| `W98_FILES=1` | Log every file opened and every script command. |
| `W98_DEPS=FILE` | Record files, registry, ini, modules and fonts used (see [PACKAGES.md](PACKAGES.md)). |
| `W98_UIDUMP=1` | Dump the window tree when a dialog opens. |
| `W98_TRACE16=1` | Trace 16-bit API and DOS calls. |
| `W98_D3D_DUMP=S` | Log the Direct3D draw calls of one frame after S seconds. |
| `W98_MOUSE=0\|1\|debug\|force` | Overrides `mouseauto=`. `force` ignores `mouseabs=`. |
| `W98_CPU=ref` | Use the reference interpreter. |
| `W98_JITDUMP=1` | Dump JIT output. |
| `W98_CI=1` | Force case-insensitive path lookup, as on iOS. |
| `FX_GLIDE_REPORT_REAL_HW=1` | Report Voodoo2 hardware to Glide games. |

### DOS

| Variable | Meaning |
|---|---|
| `W98_CYCLES`, `W98_DPMI`, `W98_PREFETCH` | Override `cycles=`, `dpmi=`, `prefetch=`. |
| `W98_DOSTRACE=N` | Trace interrupts: 1 calls, 2 polling, 3 timer, 4 ports, or a list such as `21,33`. |
| `W98_DPMITRACE=1` | Trace DPMI and memory managers. |
| `W98_VGATRACE=N` | Trace video BIOS (1) and registers (2). |
| `W98_DSND=N`, `W98_DSND_SOLO=dac\|fm\|spk\|midi` | Trace or isolate sound. |
| `W98_OPL=2` | Emulate an OPL2. |
| `W98_DOSDUMP=FILE` | Write the first MB of RAM on `dump`. |
| `W98_DOSFPS=N` | Log the game's frame rate (2 adds CPU statistics). |
| `W98_DCPU_SLOW=1` | Disable the fast DOS CPU path. |
| `W98_DOSTURBO=1` | Don't pace emulation to real time. |

### Tools and tests

| Variable | Meaning |
|---|---|
| `W98_BIN` | w98 binary used by `tools/w98make` and `tools/pack`. |
| `W98_DEV` | Name for a private build with `tools/dev`. |
| `W98_SIM`, `W98_SLOTS`, `W98_TRIES`, `W98_SRC`, `W98_ARGS` | iOS build and test scripts; see their headers. |
| `W98_GAME`, `W98_SCRIPT`, `W98_FRESH`, `W98_EXIT`, `W98_CAPTURE`, `W98_UI`, `W98_DETAIL`, `W98_FRAME`, `W98_IMPORT`, `W98_TRACEINPUT` | Automated runs of the iPad app. |
| `W98_LAUNCHER`, `W98_LAUNCHER_TEST`, `W98_LAUNCHER_SHOT`, `W98_LAUNCHER_HIDDEN`, `W98_SHOT_OFFSCREEN`, `W98_CHILD_ARGS`, `W98_HOST_TEST`, `W98_MEDIA_TEST` | Internal hooks for the library and test suites. |
