# XCX Cinematic Toolkit

Tools for recording cinematic footage in [XCX Recomp](https://github.com/jmars125/xcx-recomp), the native PC port of
*Xenoblade Chronicles X: Definitive Edition*. This is an unofficial fork and a work in progress.

> [!IMPORTANT]
> **No game files are included.** As with XCX Recomp, you build the game from your own legally obtained copy, and the
> result is for your own use only. Build steps: [docs/building.md](docs/building.md).

## What works

- **Free camera** (F3): fly anywhere while the game keeps running, with mouse look, roll and field of view.
- **Freeze and game speed** (F5, F6, F7): stop the world for a still, or slow it down and speed it up.
- **Panels** (F4): every camera value as a field, look-at and orbit targets (the player, a point or a character),
  depth of field, time of day, and the sequencer.
- **Keyframe sequencer**: keys on a timeline, shots and cuts, a Graph Editor for the curves, undo and redo, and saved
  sequences (in `<profile>/freecam/`). The camera's path and a ghost at each key show in the picture while you edit.
- **Actor tracking**: aim at or orbit a party member, an enemy or the Skell you are driving, centred on its body.
- **Hide HUD**: the game's minimap, prompts and menus disappear while the freecam flies.
- **Smooth capture** (the timeline's Record button): plays the sequence at a fixed step, so every frame is rendered
  however slow it is, and saves each frame as a PNG. Turn the PNGs into a video in your editor.

## Keys

| Key | What it does |
|---|---|
| F3 | Freecam on and off |
| F4 | Panels shown or hidden |
| F5 | Freeze the world |
| F6, F7 | Game speed down, up |
| W A S D, Q E | Fly; Q and E go down and up |
| Mouse | Look around (with the panels shown: hold the right button over the picture) |
| Mouse wheel | Flight speed |
| Shift, Alt | Fly faster, slower |
| Z, C, R | Roll left, right, reset roll |
| + and -, keypad + and - | Zoom in and out (field of view) |
| Keypad 8 4 6 2 | Look around without a mouse |
| Space | Play and pause the sequence (Shift+Ctrl+Space: backwards) |
| Left, Right | One frame back or forward (with Shift: the start or the end) |
| Up, Down | Next or previous key |
| I, Alt+I | Insert a key, delete the key (over a panel field: only that field's group) |
| Ctrl+Z, Ctrl+Shift+Z | Undo, redo |
| Ctrl+S | Save the sequence |

Settings are in the game's `xcx.ini`, section `[freecam]`; `xcx.ini.example` explains each one.

## Known limits

- **Crash with the camera far away.** With the camera several hundred metres from the player for a long time, the game
  can crash while it decides which map objects to draw. Setting the object detail range to 0 makes it rarer. Save
  often on long flights.
- **Falling through the world.** Kilometres from the player, the game unloads the ground under them.
- **Windows is untested.** The toolkit is written for Windows and Linux, but so far it has only been built and played
  on Linux. Until [the Windows checklist](docs/windows-checklist.md) passes, expect problems there.
- **Game version 2.0.0 only.** On any other version the freecam's hooks are left out and the game runs without it.

## How it is organised

The toolkit's code is in this folder. XCX Recomp's own files keep only the calls into it, each marked with a
`cinematic:` comment and listed in [HOOKS.md](HOOKS.md); a test checks that list, so a merge of XCX Recomp's updates
cannot silently drop one. Changes meant to go back to XCX Recomp as pull requests are listed there too.

- `runtime/`, `ui/`: the freecam, the sequencer and the panels
- `tests/`: tests that run without the game; `tools/plans/`: scripted runs in the game
- `docs/`: the build guide, the Windows checklist, the designs and the camera research notes
