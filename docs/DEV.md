# Contributing to w98

The engine is C++20 and Objective-C++. The iOS app is Swift, and the tools are Python and shell.

## Building and testing

```sh
make -j8                 # build/w98
make app                 # build/w98.app
make test                # engine test suites
make play                # scripted play tests for every installed game
ios/build.sh sim         # iOS simulator build
```

Some suites need extra tools such as `lld-link` or `ffmpeg` and say so when they are missing.
`tools/dev` keeps a separate build in `build/dev/<name>`:

```sh
export W98_DEV=me
tools/dev build
tools/dev run <game> 20 "wait 10; shot a"            # log and shots in /tmp/w98dev/me
tools/dev start <game>                               # interactive session; run it in the background
tools/dev c <game> "key enter; wait 2; click 100 200"  # prints the path of a screenshot
tools/dev sheet out.png a.png b.png
```

## Guidelines

- Fix root causes in the engine. Keep per-game workarounds in `games/<id>.ini` ([CONFIG.md](CONFIG.md)).
- Everything must build for iOS too. AppKit stays in `src/host/host.mm` and `src/mac/`, shaders are embedded strings,
  and nothing may assume a JIT.
- Don't start background threads in `src/`. The iOS app frees the whole runtime heap when a session ends.
- Read game files through the VFS, so they also work from `.w98` packages.
- Write original code. Other emulators may be consulted for hardware behavior, but don't copy GPL or LGPL code.
- Never commit game files, disc images or Windows binaries.
- Don't bypass copy protection, including manual and code-wheel checks.
- Keep machine-specific paths and fixes for a single copy in `data/local/<id>.ini`.

## Layout

| Path | Contents |
|---|---|
| `src/cpu.h`, `src/rt.h`, `src/host.h`, `src/core.h` | Shared interfaces. Start here. |
| `src/cpu/` | x86 interpreter and ARM64 JIT |
| `src/core.cpp` | Scheduler, API table, memory, COM |
| `src/kernel.cpp`, `src/loader.cpp`, `src/vfs.cpp`, `src/win32/` | kernel32, advapi32, PE loader, filesystem, other system DLLs |
| `src/user.cpp`, `src/ui/` | Windows, messages, dialogs, controls |
| `src/gdi/` | gdi32 |
| `src/ddraw.cpp`, `src/d3d/`, `src/glide/`, `src/gl/` | DirectDraw, Direct3D, Glide and OpenGL on Metal |
| `src/dinput.cpp`, `src/mouse.cpp` | Input and automatic cursor steering |
| `src/audio/`, `src/media/` | Sound, MIDI, CD audio, video |
| `src/win16/` | 16-bit Windows |
| `src/dos/` | DOS PC |
| `src/pack/` | `.w98` packages and dependency tracing |
| `src/host/`, `src/mac/` | Host window and Mac library |
| `ios/` | iOS app and touch layouts |
| `games/`, `recipes/`, `tools/` | Catalog, package recipes, installer and packager |

## Adding APIs

```cpp
API("kernel32.dll", Foo, 2) { return a[0]; }   // stdcall with 2 arguments; -1 for cdecl
```

- `API_AS` handles unusual names. The macro creates `api_Foo`, so names must be unique in a file.
- If a name is registered twice the last one wins. Search first.
- `BUILTIN_DLL(foo, "foo.dll")` declares a DLL that isn't built in yet.
- `src/apispec.inc` maps ordinals to names and records argument counts.
- COM: `com_vtable`, `com_new`, and `com_register` for `CoCreateInstance`.
- Initialize new modules lazily, or with a static constructor that only registers.
- Per-game options are read with `g_game.get("key")` and `g_game.num_opt("key", 0)`. Document new ones in CONFIG.md.

## 16-bit Windows

The interface is `src/win16/w16.h`. `cpu16*` is the segmented CPU, `core16*`, `ne*` and `krnl16*` the loader and KERNEL,
`user16*` USER, `gdi16*` GDI, `mm16*` MMSYSTEM and MSVIDEO, and `thunk16*` the 32/16-bit thunks.
NE executables start through `w16_main()`. `core16_spec.inc` supplies signatures for lenient stubs.

## DOS

The interface is `src/dos/dos.h`. `dcpu*` is the CPU; `dmach*`, `dkbd*`, `dmouse*` and `dkern*` the machine, input and
kernel; `dvga*` video; `dsnd*` sound; `dmem*` XMS and EMS; `dpmi*` DPMI; `dcd*` MSCDEX.

- Sound: PC speaker, OPL3 at 388h, Sound Blaster 16 at 220h (IRQ 7, DMA 1 and 5), MPU-401 at 330h.
- Memory: XMS 3.0, EMS 4.0, DPMI 0.9. MSCDEX 2.23 with CD audio.
- DOS RAM appears at guest address 0x40000000 for `peek` and `waitfor mem`.
- Without `cycles=`, speed adapts under a cap chosen by release year.

## Inspection tools

```sh
python3 tools/pe.py game.exe              # PE imports
python3 tools/ne.py game.exe              # 16-bit imports
python3 tools/dis.py game.exe 401000      # disassemble (needs cstool from capstone)
python3 tools/dis.py game.exe x 401000    # cross references; c for callers, s <regex> for strings
python3 tools/vt.py ddraw.h IDirectDraw   # COM vtable order from a header
```

## Adding a game

[AGENTS.md](../AGENTS.md) walks through the process. Before marking a game `status=playable`:

- Play for a minute or two and confirm that input and sound work.
- Make it start in one step, skipping launchers with `args=`, `reg=` or seeded settings.
- Add `pad=`, `touch=` and `touch2=` for the game's real default keys. For DOS games, tune `cycles=`.
- Add a play test in `tests/play/<id>.txt` ending in `fps; wait 4; fps; shot <id>`.
- Add an install guide in `docs/install/`.

## Play tests

`tests/play/run.sh` plays every installed game, or those in `GAMES="a b"`, `JOBS=4` at a time. Results go to
`OUT/summary.md` and `OUT/sheet.jpg`. A run fails on a crash, a timeout, a black or unexpected screen, or silence.

- `REF=1 GAMES=id tests/play/run.sh` records reference screens (`REF=add` keeps earlier ones).
- `python3 tests/play/check.py reject id menu.png` adds a screen that must fail.
- `# timeout=N` in a script overrides the computed timeout.
- `CHECK=1 OUT=dir tests/play/run.sh` judges results from another run, such as `ios/bench.sh`.

### Waiting on game state

Prefer these over fixed sleeps. They keep working on slower devices.

```
waitfor <cond> [timeout=60] [soft]
repeat <action> until <cond> [every=2] [timeout=60] [soft]   action: esc, key esc 200, click x y, g,q
waitfile <name> [secs] [key]
forget                                                       forget files and output seen so far
```

Conditions, negated with `!`:

| Condition | Holds when |
|---|---|
| `file <substr>` | The game tried to open a matching path. |
| `output <text>` | The game printed this (`_` matches a space). |
| `frames [n]` | n more frames were shown. |
| `idle [s]` | No new file was opened for s seconds. |
| `visible`, `black` | The screen is, or is not, showing something. |
| `still [s]`, `change [d]` | The picture held still, or changed. |
| `color x y w h rrggbb [tol]` | The average color of that area matches. |
| `mode WxH` | The display mode matches. |
| `mem <addr> <hex>` | Guest memory matches. |
| `mouse` | The steered cursor has arrived. |

`W98_FILES=1` logs opened files and script commands, which helps find markers. A timeout fails the test unless `soft` is given.

## Touch layouts

Layouts live in `ios/layouts/<id>.ini`; the format is in [ios/layouts/README.md](../ios/layouts/README.md).

- Put actions held together on opposite thumbs, or combine or latch them.
- Make the most frequent action the largest and closest.
- Check the keys in the game itself.
- Make every menu usable by touch.
- Review with `ios/osdcap.py` on a large and a small screen.
