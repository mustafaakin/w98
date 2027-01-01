# Touch layouts

`ios/layouts/<id>.ini` describes the on-screen controls of one game. It overrides `touch=`/`touch2=`
from `games/<id>.ini`; keys left out fall back to the ini and then to the genre defaults.
The same keys work in `games/<id>.ini` with an `osd.` prefix (`osd.genre=platform`).

## Buttons
`LABEL[/sublabel][{sf.symbol}]:action[+action][*mode]`, comma separated.
Actions: a key name, `@j1`..`@j10` (joystick button), `@a @b @x @y @lb @rb @lt @rt @left @right`,
`@click`, `@mouse2`, `@rclick` (toggle), `@kbd`, `@hoverX/Y` (0..1).
Modes: `*2` double tap, `*r` auto repeat, `*t` latch.
`$NAME` as a key takes the key bound to NAME in the game's `touch=`/`touch2=`, so fixes there carry over (write `+` in NAME as `^`). `$NAME~key` falls back to key if NAME is gone.

## Per scene
- `genre` race | platform | action | soccer | flight | shooter | tactics | mouse | kids
- `steer` stick | dpad | slider | arrows | none. `dirs=up,down,left,right` remaps directions (`left+z` presses both).
- `face` main cluster, most used first. `left` extras above the stick. `quick` always in the left rail. `tray` behind MORE.
- `back` key for the BACK button (empty hides it).
- `lift`, `liftl`, `liftr` raise the clusters above the game's HUD, as a fraction of screen height (capped at 0.1 to stay in thumb reach).
- `frame` full | rails | docked
- `pointer` direct | hold | kids | follow | trackpad | pan. `playtouch=1` lets touches reach the game during play.

## Per game
- `menu` keys | mouse | none. `menupointer` (the runtime steers relative-mouse cursors itself and falls back to trackpad), `menukeys`, `ok`, `start=menu|play`, `backmenu=1`.
- `onplay`, `onmenu`: `|`-separated triggers that switch modes. A trigger matches part of an opened file path,
  `out:text` matches the game's console or debug output, `log:text` a runtime log line, `cd:N` a CD audio track.
- `passclicks=1|0`: whether a lone tap in the open middle of the picture clicks through during play (default on for `menu=mouse`).
- `resync=0`: ignore a repeated play trigger after the player switched to menu controls by hand.
- `[Scene name]` sections define extra scenes, selected by `on=`. The first section is the default.
- `padmap=a=@j2,...` remaps hardware pad buttons for joystick games.
- `edgescroll=1`, `pan2=1`, `clickhold=ms`, `sensitivity=`, `note=a|b`.

## Combining and shaping controls
Per button, options follow the action after `*`. Several can be chained (`FIRE:ctrl*r*L`).
- `*L` large (1.25x), `*S` small (0.8x), `*x1.4` any scale from 0.6 to 1.6.
- `*h=up` keeps `up` held while the button is down (`*h=up+shift` for several). Works with every mode and is not pulsed by `*r`.
- `*p` pauses cruise while held (for brakes). `*c` starts cruise when pressed.
- `*n` excludes the button from sliding.
- `*r` repeats every 160 ms; `*r300` sets the period in ms.
- `*s` sequence: `COMBO:a+b+c*s` taps a, then b, then c.
- `*o` one-shot: a short tap on touch down, however long the finger stays.

Per scene:
- `cruise=up` adds an AUTO toggle that keeps `up` held. `cruise=on:up` starts with it on. The player's choice is remembered per game.
  Cruise engages on the first touch of the steering or a button after entering play, pauses while a `*p` button or the brake is held,
  and lets go in menus, when BACK is pressed and when the keypad is open. `cruiselabel=AUTO GAS` renames the toggle.
  The toggle sits above the steering; put `AUTO:@cruise` in any list to place the toggle yourself. `manual=GAS:up,BRAKE:down,...` replaces `face` with pedals while cruise is off.
- `hold=up` keeps `up` held while any `face` button is down. `holdfor=PUNCH,KICK` limits that to the named buttons.
- `cluster=pedals|arc`: pedals is the racing default (tall first button, second beside it); arc is a big round button ringed by the others.
  With cruise on by default, race layouts use the arc, so put the main action first.
- `slide=1|0`: slide the thumb between neighbouring buttons (default 1). `chord=1`: a thumb resting between two buttons presses both.
- `reach=24`: extra touch margin in points around buttons (default 8; 20 for race layouts).
- `steersize=1.2` scales the steering control. `steerhold=up` holds `up` while steering.
- `look=left,right`: dragging sideways on the right half of the screen, or on the first `face` button while holding it, turns.
  The further from where the thumb landed, the faster. Give the stick strafing with `dirs=up,down,comma,.`.
- `bottom=MAP:m,HORN:h` puts a row of small buttons along the bottom centre.

`keypad=1|0` (per game) shows or hides the KEYPAD toggle. It is on by default except in kids games.
The KEYPAD toggle in the right rail opens the same keypad in every game: arrows, Enter, Space, Backspace, Esc and the full keyboard.
`@keys` opens it from any button. `backmenu=keys` opens it when BACK is pressed in play, for pause menus driven by the arrow keys. A capture named `cap-<id>-keypad` shows it open.
