# Animaniacs Game Pack controls

Coordinates are in the 640x480 game screen, origin top-left. "Click" always means the left mouse button. The right button does nothing useful.
Most of this comes from the game's own scripts; the main paths were also played.

## General
- Menus in every mini-game accept a click, or Up/Down to move and Enter to choose.
- Several screens poll whether a button or key is held. Hold clicks and key presses for at least about 100-150 ms.
- Intro, outro and credits movies: any click or key skips. Esc skips the whole first logo sequence.
- High score names: letters only (most games also take Space), up to 12 characters, Backspace deletes, Enter confirms. Only Baloney also confirms with a click.
- The game's own Ctrl+Q (quit without asking) is disabled by `kidsafe=1` in `games/animaniacs.ini`, along with Alt, F1, F10, the Windows keys, hidden developer menus and launching other programs. Some screens still print "Press ControlQ to quit". Leave through Quit on the main menu or through the host.

## Main menu
| Target | Click | Area (l,t,r,b) |
|---|---|---|
| Belchinator Too (robot) | 280, 190 | 187,106,336,261 |
| Prop Shop / racing (car) | 420, 225 | 347,173,473,291 |
| Tee Off! (golf ball) | 460, 315 | 388,275,499,377 |
| Baloney's Balloon Bop (anvil) | 218, 330 | 171,273,256,393 |
| Smoocher! (heart) | 340, 398 | 294,347,381,433 |
| Volume | 85, 35 | 22,4,145,74 |
| Credits | 122, 58 | 57,23,180,82 |
| Quit | 165, 62 | 106,31,220,89 |

- Buttons react on mouse release. Hovering shows the game's name.
- Volume opens a vertical slider at x=24, y=11..70. Press and drag it. Keys 0-7 also set the volume.
- Quit asks for confirmation: Yes 174,268 or `y`; No 468,268 or `n`.
- After about 15-30 s idle an attract animation plays. Moving the mouse, clicking or a key returns to the menu.
- Each game starts with a movie; click or press a key to skip it.

## Tee Off! (mouse)
Menu at x=320: New Game y=132, Continue 183, Options 233, Instructions 283, High Scores 333, Main Menu 385.
- **Aim:** move the mouse. On the fairway only horizontal position matters; on the green the direction from the ball to the pointer matters.
- **Shoot:** press and hold. The power meter (bottom right) fills while held; release to set power. The meter then runs back down, and a second press sets accuracy. Letting it run out also works.
- Score card and in-between movies: click or any key.
- **Leave:** any key opens the menu, then Main Menu. Esc or Backspace in that menu resumes.
- Hidden: `c` during play skips to the green.

## Prop Shop racing (keyboard)
Instructions screen first: click or any key. Menu at x=240: New Game y=92, Continue 150, Options 205, Instructions 258, High Scores 320, Main Menu 383. The level title waits for a click or key.
- Left / Right: steer (hold). The vehicle accelerates by itself.
- Space: jump, or fire when driving the tank.
- Keys can be remapped in Game Options for the current session.
- **Leave:** Esc or a click opens the menu, then Main Menu.

## Smoocher! (keyboard)
Instructions screen, then an attract demo: click or press a key twice to reach the menu. Menu at x=310: New Game y=95, Continue 152, Options 208, Instructions 265, High Scores 323, Main Menu 383.
- Left / Right: walk (hold).
- Up: jump. Space: blow a kiss. Both act once per press, so they need repeated taps.
- Keys can be remapped in Game Options and are saved in `SMkeys.txt`.
- Screens between levels: click or any key, once the screen has finished appearing.
- **Leave:** Esc or a click opens the menu, then Main Menu. A goodbye movie follows.

## Baloney's Balloon Bop (mouse)
Instructions screen first: click or any key. Menu at x=320: New Game y=92, Continue 150, Options 208, Instructions 263, High Scores 322, Main Menu 380. "Level N" waits for a click.
- **Move:** the trampoline follows the pointer's horizontal position (x 40..600). No button needed.
- With the catch power-up, holding the button holds the anvil on the trampoline and releasing launches it.
- **Leave:** any key opens the menu, then Main Menu.

## Belchinator Too (keyboard)
Instructions screen first: click or any key. Then choose New Game. A briefing movie plays before each level: click, Space or Esc skips it. Enter does nothing there.
- Arrows: move (hold). Ctrl: belch. Enter: switch weapon. Tab: map (any key or click closes it).
- Keys can be remapped in Game Options and are saved in `BelOpts.txt`.
- **Leave:** Esc or a click opens the in-game menu. Choose Exit Belchinator (305, 363), then Yes (160, 327).- Esc does not close the in-game menu. Choose Continue Game (preselected, so Enter works) to resume.
- Game over and high score screens: click, Space or Esc.
- Before a game starts the menu sits lower and further right: New Game 370,152; Load 370,248; Instructions 370,280; Options 380,312; High Scores 375,344; Exit 390,408.
- In game the menu is at x=305: New Game y=107, Continue 139, Save 171, Load 203, Instructions 235, Options 267, High Scores 299, Briefing 331, Exit 363.
- Saving asks for a slot and a typed name (up to 9 characters), then Enter.
- The saved game itself is written at once. Slot names, high scores and options are written only when leaving through Exit Belchinator. After quitting from the host instead, a new save still loads but its slot is labelled EMPTY.

## Suggested mapping
| Game | Stick | Primary | Secondary | Extra |
|---|---|---|---|---|
| Tee Off! | pointer | hold/click | | Esc |
| Prop Shop | Left/Right | Space | | Esc |
| Smoocher! | Left/Right | Space | Up | Esc |
| Balloon Bop | pointer x | hold | | Esc |
| Belchinator | 4-way | Ctrl | Enter | Tab, Esc |
