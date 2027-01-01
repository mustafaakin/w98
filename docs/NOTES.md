# w98 build notes

A Windows 98 compatibility layer for Apple Silicon and iPad, written from scratch in one night (30–31 Dec 2026).
No Wine, no QEMU, no 86Box, no Windows install. The original game executables run directly.

**Result: 28 games from 1996–2002 playable on a Mac and on a base iPad, about 64,000 lines of code.**

![28 games](img/mac-playthrough.jpg)

## Timeline
- 22:55 Empty folder.
- 23:06 First boot. Caesar III plays its Sierra intro.
- 23:10 Five games in gameplay with software rendering.
- 23:15 The same games rendering through 3dfx Glide on Metal at 1920×1440.
- 23:22 An ARM64 JIT is running the games.
- 23:31 Scope grows from 5 games to 30. Up to nine agents work in one source tree at once.
- 00:15 Glide 3 and OpenGL land. NFS III races at 60 fps; Bugs Bunny and 18 Wheels of Steel reach gameplay.
- 00:19 Four generations of Direct3D work. Re-Volt, Rally Championship, TOCA 2 and Spider-Man are in game.
- 00:21 Eight games run back to back on a base-model iPad (A16), without a JIT. NFS II holds 60 fps.
- 00:34 Animaniacs Game Pack is playable, all five mini-games, with the original QuickTime for Windows running inside w98.
- 01:08 Each game fits in one `.w98` file. Ten games play from packages with the original data and discs locked away, and the iPad app imports them from Files.
- 01:06 One-file `.w98` game packages work on Mac and iPad. 27 games install from disc without Windows.
- 01:23 28 games playable.
- 02:08 Final Mac playthrough: 28 of 28 games pass, one after another.
- 02:35 Final iPad playthrough: 28 of 28 games pass on the device.
- 03:00 Renderer tuning takes Rally Championship on iPad from 13 to 60 fps.
- 03:17 All 16 3D games re-verified on both devices.
- 08:05 First 16-bit Windows game: Timon & Pumbaa's Jungle Games (1995) runs all five mini-games on the new NE loader and segmented CPU.
- 08:35 (next morning) A 16-bit Windows layer, built in about 80 minutes, adds Timon & Pumbaa, Lion King and Cold Shadow: 31 games.
- 10:45 A DOS PC written from scratch in about two hours runs 33 DOS games.

## How it works
- **CPU.** An x86-32 to ARM64 dynamic recompiler, plus a predecoded threaded interpreter for iPad, where JIT isn't allowed.
  Both were checked against Rosetta on 47,300 random instruction sequences each, with zero mismatches.
  12 million instructions from 293 game binaries decode with no length errors.
- **OS.** kernel32, user32, GDI, the registry, structured exceptions and a PE loader, reimplemented.
  Guest threads are cooperative fibers on one host thread, scheduled by priority like a single-core Pentium.
- **Graphics.** Glide 2 and 3, DirectDraw, Direct3D 2–7 and OpenGL 1.1 translated to Metal, rendered above native resolution with MSAA.
  GDI implements all 256 raster operations and reads the original Windows bitmap fonts.
- **Upscaling.** MetalFX, or a small neural network (ArtCNN) running as Metal compute.
- **Sound and video.** A software DirectSound mixer, a wavetable MIDI synth, CD audio straight from disc images,
  and the original Indeo video codecs running as guest code.
- **Discs.** ISO, BIN/CUE (including one file per track) and MDS/MDF are read in place. Nothing is mounted.
- **iPad.** The same engine runs on iPadOS through the interpreter. To return to the library between games, the app resets
  the whole runtime to its initial state in place. Each game has its own touch layout, and most switch between menu and
  play controls automatically by watching which files the game opens.
- **Saves.** Copy-on-write overlay, so the installed game files are never modified.

## Bugs worth telling
- **The empty section.** Every EA game crashed at startup. The Watcom linker marks uninitialized data with file offset 0,
  and the loader had helpfully copied the DOS header into it.
- **"Please insert CD."** World Cup 98 checks for a real disc by trying to change a file's attributes on it.
  Our virtual CD politely said yes. The fix was to make the CD refuse, as a real one does.
- **Tarzan's silent exit.** The game quit after 90 ms without a word. It creates a named mapping and then reads the last error,
  which still held an unrelated "environment variable not found" from earlier. Clearing it on success fixed the launch.
- **A race from 1998, exposed by speed.** World Cup 98's streaming code tests a pointer for null and then loads it again.
  On a Pentium the gap is a few nanoseconds. With a JIT spinning billions of instructions per second, preemption landed
  inside that gap in most runs. The same nine bytes exist in four EA games, so the loader rewrites them to load once.
- **The off-by-one in the fix.** The first version of that patch jumped one byte early and made things worse in a new way.
- **Moto Racer remembers its PC.** Its install is tied to the Windows product ID. Leaving that one registry value out of the
  export stopped the game; putting the original back fixed it.
- **Out of memory with gigabytes free.** Six games died with C++ exceptions. One missing call, `LocalReAlloc`, made MFC
  believe the machine had no memory.
- **The PC speaker.** Bugs Bunny programs the 1981 timer chip through I/O ports to measure CPU speed.
  Other games poll the VGA retrace bit. Both are now emulated.
- **The suspicious square.** A hard-edged light patch in Tarzan's jungle looked like a renderer bug.
  The game's own software renderer draws exactly the same square.

- **Launchers as gatekeepers.** Bugs Bunny only starts with the exact arguments its launcher passes (`/opengl /full /b00`).
  18 Wheels of Steel claims its CD is missing unless the launcher starts it, so w98 runs the launcher and hands off to the game in-process.

- **Cars falling through the world.** In Re-Volt, geometry smeared and cars dropped out of the track.
  Direct3D quietly switches the x87 FPU into single precision when a device is created, and the game's physics depend on it.
  Emulating that side effect, and clipping vertices with negative w, put the cars back on the road.

- **A game inside a game.** Worms World Party generates each landscape by launching a separate program, `landgen.exe`, and waiting for it.
  Our first process handoff replaced the game with the generator. Small helper programs now run to completion inside the same process, which also works on iPad.

- **DOGFIGHTER is not Dogfighter.** Airfix Dogfighter compares the disc label case-sensitively. The ISO 9660 label is uppercase;
  Windows reports the mixed-case Joliet one.
- **One buffer, two jobs.** Hercules passes the same buffer for an MCI command and its reply. Clearing the reply first erased the command.
- **Daytona spoke German.** When a resource exists in several languages, taking the first one picked German. Windows prefers the user's language.
- **Ordinal 2.** Road Rash ran perfectly until the race began, then called a Sound Blaster AWE function by its ordinal number.

- **Resurrecting QuickTime.** Animaniacs demanded QuickTime. One DLL was missing from the install, so w98 unpacks it from the
  QuickTime installer on the game disc. The movies then failed to open because each had a hidden Mac resource fork with the same name.

- **Too fast for its own good.** Monster Truck Madness 2 never waits for vsync and ran at 390 fps until we capped it.
  Its predecessor still had a mode that writes straight into VGA memory at 0xA0000.

- **The runaway pointer.** 18 Wheels of Steel re-sends its running mouse total after every buffered event, so a modern
  high-rate mouse multiplies its own movement. Merging events per frame tames it.

- **Hit testing as game logic.** Motocross Madness decides which button is under the cursor inside WM_NCHITTEST, a message
  most programs ignore. Skipping it in fullscreen made every menu click dead.
- **Lost ticks.** Beetle Crazy Cup only counted timer ticks that arrived mid-frame. Delivering them while the game polled
  for messages dropped it to 2 fps.

- **Installing without Windows.** 27 games install straight from their disc image on a Mac. That took small custom extractors
  for InstallShield 3, QuickTime 2 and two home-grown installer formats.
- **Files ate the package.** Tapping a `.w98` in the iPad Files app unzipped it into a folder instead of opening w98. The document type had been declared as a kind of archive, and Files claims those for itself.

- **Finding what a game needs.** To pack a game into one self-contained file, w98 traces every registry key, system file and
  font the game touches during a scripted play session, and ships only those.

- **Too capable.** Moto Racer sizes its draw batches from the maximum vertex count the driver reports, then overflows its own
  64K buffer. Reporting a humbler 1997-sized limit fixed the dropped frames.
- **Stuck in neutral.** The Rally Championship car revved to the redline and went nowhere. After suspecting input and physics,
  the cause was a saved setting: semi-automatic gearbox, waiting for someone to shift up.

- **Plugins that never came back.** UEFA Champions League restarts its audio engine around every movie. Because FreeLibrary
  was a no-op, the 3D audio plugins never re-registered. Really unloading them brought the sound back.
- **450 MB of nothing.** Spider-Man opens all its archives for writing and never writes. Copying only on the first actual write
  keeps saves small.

- **One key in six.** NFS II's menu code reads a key and then discards the rest of the queue. A press landing between those
  steps vanished. It looked like flaky test timing for hours.
- **Tests that watch the game.** The play tests wait for the game itself: a file being opened, a line being logged, a value
  in guest memory. Each run is checked for crashes, black screens, the wrong scene and silence.

- **Unloading matters.** Hercules swaps engine DLLs between the menu and each level. Handing back the old copy on reload
  left its "already initialized" flag set, and leaving a level crashed.

- **Waiting in line for the screen.** On the iPad, reading back a frame queued behind the previous frame's trip to the display.
  Giving presentation its own queue took Moto Racer to 60 fps.

- **One shader to rule them all was too slow.** The first Direct3D and Glide renderers interpreted each game's blending setup
  per pixel in one large shader. Games that read the frame back every frame exposed the cost on iPad. Compiling a small
  specialized shader per setup cut Rally Championship from 37 ms to 6 ms of GPU time per frame.

- **The file that is nothing.** NFS III crashed only when opening the track screen. It opens `nul`, the DOS null device.
- **Skipping the BIOS.** Cold Shadow reached VGA memory through 16-bit thunks and real-mode BIOS calls. It used six functions,
  so replacing those six natively was enough.

- **FIFA 94 needs a prefetch queue.** Its startup code modifies instructions the CPU has already fetched. Emulating a
  16-byte prefetch queue, as a real 386 had, lets it run.
- **BASIC trusts the BIOS.** Xonix crashed at random until the timer interrupt preserved AX, DX and DS the way IBM's BIOS did.
- **Finding a cursor in someone else's memory.** Games that read raw mouse deltas keep the pointer position to themselves,
  so a tap on the iPad landed anywhere. w98 now wiggles the mouse for a third of a second, scans guest memory for the two
  values that follow, checks on screen that a cursor shows up there, and steers it closed-loop. Airfix squares every delta;
  the same probes measure that curve and invert it.

## Numbers
| | |
|---|---|
| JIT, integer benchmark | ~7,400 MIPS |
| Interpreter (iPad path), benchmark | 1,000–1,850 MIPS |
| MMX in the JIT, before → after native translation | 133 → 13,000 MIPS |
| 5,000 Glide triangles at 1920×1440, 4x MSAA | ~1 ms |
| Need for Speed II SE in a race | 60 fps using ~130 MIPS |
| Need for Speed II SE on an iPad (A16), interpreter only | 60 fps |
| Rally Championship on iPad, before → after shader specialization | 13 → 60 fps |
| Final playthrough | 28/28 Mac, 28/28 iPad |

## Touch controls, before and after

![Touch controls](img/compare-1.jpg)
