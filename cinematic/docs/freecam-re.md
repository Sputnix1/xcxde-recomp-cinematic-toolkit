# Freecam reverse-engineering notes (XCX DE 2.0.0 main)

Offsets are from `main`'s base (`0x7000000000` in the recomp; the Ghidra Switch loader may load it elsewhere, so
these notes always give `main+offset`). Only offsets, field layouts and instruction words go here: no dumped data.

## Baseline

- 2026-12-01: checkout 0.1.22 (newer than the installed release 0.1.22+f0b2310) built on Linux Mint 22.3 with the
  release's clang 23, Vulkan-Headers 1.4.341 and SDL 3.4.18 headers (`toolchain/build-linux.sh`); plays as the
  release did.

## Known anchors

| What | Where | Source |
|---|---|---|
| Gameplay camera rotation update | `main+0xab514`; turn speed loaded from `+0xb4` of the camera parameters at `main+0xab700`; pitch `main+0xab74c`, yaw `main+0xabab8` | `recomp/patches-upd.txt` (right-stick camera turn) |
| Game frame update (once per frame, game thread) | `main+0x1e287c`, a virtual reached through `main+0x1e2b44`; passes its step to field, battle and event updates | `recomp/dev_warp.py`, `recomp/patches-upd.txt` |
| Event (cutscene) running | the global flag byte's low 3 bits, as tested at `main+0x2b2b84` | `recomp/patches-upd.txt` (#264, #265) |
| Event clock | frame at `+0x14` of the object at `[main+0x26d4d48]`; event step = 30 * frame time (`main+0xeb408`) | `recomp/patches-upd.txt` (#233) |
| Player actor | party slot 0 at `[main+0x1d55110]` (0x14 per slot, the pilot's at `+0xc`, their Skell's at `+0x10`, `+0x16` 1 while on foot: `main+0x174d14` picks by it); actor table `[main+0x1d55130]` (index = handle >> 19, 0x18-byte entries from `+0x10`); position at actor `+0x50` | `cinematic/runtime/xcx_player.c` |
| Actors (characters) | the table above, both arrays; kind at object `+0xb4`, own handle `+0x130`; "Actors" below | `cinematic/runtime/xcx_actors.c` |
| Zone | `+0xac` of `[[main+0x1d55148]]` (getZone `main+0x3ed2d0`) | `runtime/dev_warp.c` |
| Scene camera block (GPU) | vertex stage constant buffer c3, 0x300 bytes: view and projection of the scene draws | `runtime/vk_dlss.c` (camera motion vectors) |
| Menu manager frame info / UI root | `main+0x927e10` / `main+0xa1f044`; the root at `[main+0x1dbfcc0]` | `recomp/patches-upd.txt` (#63, #107); HUD below |

## Camera

Found 2026-12-01/02 with the probe (`cinematic/runtime/freecam_probe.c`, `XCX_FREECAM_PROBE=1`), gdb hardware watchpoints
(`cinematic/tools/freecam_re/*.py`, run under gdb with the game as a child) and Ghidra (`cinematic/tools/freecam_re/Decomp.java`).

- **Hook point: `main+0xa18618`, the camera controller's set-look-at.** Arguments: `s0` roll (radians), `x0` the
  view, `x1` eye (3 floats), `x2` target (3 floats). It stores the eye at camera `+0x0`, the target at `+0x140`, the
  roll at `+0xf8`, derives pitch (`+0xf0`), yaw (`+0xf4`, `-atan2(dx, -dz)`) and distance (`+0x20c`), then calls the
  camera update `main+0xa17c6c(view, 1)`. Entry word `0xd10103ff`.
  Replacing `x1`, `x2` (pointing at buffers of our own; the exe's static data lies below 2^39) and `s0` moved and
  turned the rendered camera exactly (eye x +20, y +60, target +5, roll +0.3), with no feedback into the controller.
- Field and battle (2026-12-01, the save on the cliff after the intro): one controller path,
  `main+0xa2a60` <- `0xa2a1c` <- `0x207360` <- `0x1b82a0` <- `0x190e14` (game thread). Cutscene and title cameras call
  the update through other paths (`0x3158a0` <- `0x315700`; `0xa1832c` <- `0xa17a1c`). Skell: not seen yet.
- **Camera update `main+0xa17c6c`** (x0 = view, w1 = 1 when called from set-look-at). Camera object
  `cam = *(view + 0x90)`. Entry word `0xfc1a0fee`. It reads the **vertical FOV in degrees at `cam+0x1f8`** (aspect
  `+0x200`, near `+0x204`, far `+0x208`), then builds the matrices in `main+0x13ca2fc`. Writing `+0x1f8` at its entry
  changed the GPU's FOV exactly (40 -> 60); the game sets it again every frame.
- Camera object fields: `+0x0` eye (input), `+0x10` and `+0xa0` eye copies, `+0x70..+0xac` camera-to-world matrix
  (rows of 16 bytes, translation at `+0xa0`), `+0xb0..+0xec` its inverse (view), `+0xf0/+0xf4/+0xf8` pitch, yaw,
  roll, `+0x100` Euler and `+0x120` quaternion (outputs of `0x13ca2fc`), `+0x130` mode word (0x8 in the field),
  `+0x140` target, `+0x150` up, `+0x20c` eye-target distance. `+0x20..+0x6c` are not per-frame camera data:
  writing them persists (do not touch).
- The view `0x3401b5810` (deterministic heap in these runs) swaps between two camera objects every frame
  (`0x3401b58b0`, `0x3401b5c40`). The render side copies camera data in `main+0xa19200` (from `0x13d8f10`).
- Render side: `main+0x272414` (render thread) packs each view's matrices from `*(main+0xa164bc(mgr, i) + 0x90)` into
  `[main+0x1d57e80] + i * 0x200` (`main+0x20d34a0`), the source of the c3 scene camera block.
- **Risk:** a bad camera value can lose the GPU device (a probe write of +20 to the derived target at `+0x144`
  inside the update did once, VK_ERROR_DEVICE_LOST). Write only validated, finite values.

Streaming (owner's observation, 2026-12-02, freecam frozen while the player walked away): grass, terrain and shadows
are placed around the camera and follow the freecam; some objects (the time-of-day building and its map icon, likely
NPCs and collectibles) spawn around the player character only. Shots of such objects need the character nearby.

Known issue (2026-12-02): with the freecam's FOV away from the game's, screen-facing cards keep the game's projection:
waterfall mist, distant fog cards, field item markers and the far item diamonds (proxies shown while the player is
far), the NLA tower's battery indicator. On screen they keep a constant size and drift when the camera turns. Not the camera objects: the render packer sees only
view index 0 and its camera's FOV follows the freecam (5..120, `cinematic/tools/freecam_re/trace_views.py`). Writing the field
controller's FOV (+0x434) as well did not help. Next step: search the effect draws' constant data for the game FOV's
1/tan(fov/2) and watch its writer.

World units: one unit is about a metre, and this document gives world distances in metres. The early by-eye estimate
(a 60-unit move looking like about 20 m, so a unit well under a metre) did not hold up against the Plan 4 runs
(2026-12-04): a character's face sits about 1.6 to 1.7 units above the feet (`xcx_actors.c`'s position `+0x50`): the
depth probe aimed at the player's head 1.6 units above the feet from 10.00 units away hit the face 9.83 units away, 0.1
units higher ("Depth under the mouse"); Tatsu stands about a unit from the player and the party a few units apart
("Actors"). Not measured against a known length in the game's data.

## Actors

Found 2026-12-04 with Ghidra (`cinematic/tools/freecam_re/Decomp.java`) and runs that logged every live entry of the table with a
temporary probe (four places: Primordia at the save's spot and at `XCX_DEV_WARP=60`, New Los Angeles at
`XCX_DEV_WARP=20`, the BLADE Barracks at `XCX_DEV_WARP=1`). Read by `cinematic/runtime/xcx_actors.c`.

- **Table:** `[main+0x1d55130]`, built once under a guard (`main+0x15af8`, `main+0x19fd8`, `main+0x1a2dc`). Two arrays
  of 4096 entries of 0x18 bytes: object pointer `+0x0`, deleter `+0x8`, serial `+0x10` (u32). Handles with bit 31
  clear index the array at `+0x10`, handles with bit 31 set the one at `+0x1a038`; index = `(handle >> 19) & 0xfff`,
  serial = `handle & 0x7ffff`. Free lists of u16 indices follow each array (`+0x18010`, `+0x3203c`).
- **Handles carry a serial.** The create (`main+0x1f2150`, object, kind, ..., serial): with a serial of 0 the entry goes
  to the bit-31 array and takes the next of a counter (1 to 0x7ffff, wrapping), so a reused slot gets a new serial;
  with a non-zero serial the entry goes to the low array under the caller's serial (the party: 2 to 5 after a load, 6
  to 9 after a fast travel, so the party gets new handles when the map changes). The free (`main+0x1f63bc`) runs the
  deleter and zeroes the entry. A handle resolves when the entry's serial equals its low 19 bits (as `main+0x1a2dc`).
- **Objects:** all one 0x2d0-byte base (`main+0x1ecc54`): position `+0x50` (floats, metres, the camera's world space:
  the player's matched `freecam where` to 0.00 m in every list), scale `+0xb8`, the object's own handle `+0x130`,
  components at `+0x1d8 + 8 * slot` (`main+0x1ed56c`). **Kind byte `+0xb4`**: the factory's second argument; each kind
  has its own factory (`main+0x106db0` to `main+0x10a3b4`, `main+0x154dfc`, `main+0x1e9710`, `main+0x3871f8`) that
  installs its component set.
- **Kinds seen in runs:** 2 the party (low array; the player is the entry the party slot names), 3 named NPCs (New Los
  Angeles), 5 enemies (moved between lists; Lv. 18 creatures at the logged distances), 6 the crowd (walkers, 20 to 40
  m away in New Los Angeles), 0x10 Tatsu (bit-31 array, about a metre from the player). Not characters: 7 (twelve
  near the party, three per member: weapons; the rest pooled at 0,0,0), 9, 0xa, 0xb, 0xd and 0xe (0xd and 0xe at the
  player's position), 1, 8, 0x13 (props, effects and controllers by their component sets: no slot 1, 3 or 4 together).
- **Kinds from the factories alone:** 4 and 0x15 have the character component sets with a larger slot-1 component
  (0x1420 bytes against the party's 0x13c8): taken as Skells. 0x14 is a second party-member form (the party's slot-1
  component), 0x16 an enemy form. The owner confirmed the
  Skell in play (below); the fake pad could not call one (Y opens the map; X, the D-pad and R + D-pad did nothing).
- **Epoch (reuse across loads):** a low-array serial is the caller's, so after a later load or fast travel the same
  index and serial can name another party member. `xcx_actors_epoch` (game thread; `freecam_actors_epoch` for the
  present thread) goes up when a save loads (`romfs_mods_world_loads` + `rt_load_menu_loads`, the count the time of
  day uses), the zone changes (`+0xac` of `[[main+0x1d55148]]`) or the player's handle in party slot 0 changes (the one
  `xcx_player.c` resolves: `+0xc`, since `+0x16` is set in play; `+0x10` read 0 there). A picked actor stores the epoch with its handle and counts as lost
  once it differs. Runs 2026-12-04: a load gave epoch 1; `XCX_DEV_WARP=20` (zone 1501 to 1301) gave 2 (new party) and
  3 (new zone); `XCX_DEV_WARP=60` (inside zone 1501) gave 2 (new party); the five lists of a run without a warp all
  read epoch 1.
- **Go:** a live character is an entry whose serial is non-zero and matches, whose object's `+0x130` is the handle,
  whose kind is one of 2, 3, 4, 5, 6, 0x10, 0x14, 0x15, 0x16, and whose position is finite and within 20 km
  horizontally and 5 km vertically of the origin (Mira lies within about 10 km). Look heights above the feet: people
  1.6 m, Tatsu 0.8 m, Skells 5.0 m, enemies the middle of their body (below). Every read goes through
  `plat_mem_read`; no game function is called.

- **Body points:** the component at object `+0x200` (slot 5) holds two world points that every character keeps up to
  date: the top of the head `+0x30` (steady) and the middle of the body `+0x50` (moves with the animation). Above the
  feet they read 1.9 and 1.0 m for the party, 59.7 and 32.7 m for a Millesaur, whose middle is also 17 m to the side of
  its position. Tatsu's are not filled in. The collision capsule (slot 4, `+0x1f8`: radius `+0x154`, height `+0x158`)
  is only a size class: 8.8 m for that Millesaur. (Dumps of 34 enemies in Primordia, 2026-12-12.)
- **Skells** (owner, in play, 2026-12-12): a Skell is found and followed, at 5.0 m. The look-at target Player did not
  follow a boarded one: party slot 0 then names it (`+0x10`), and `xcx_player.c` refused handles with bit 31 set, which a
  Skell's would have as every non-party actor seen does. It now resolves both arrays; checked by putting Tatsu's handle
  there in a run (the camera followed Tatsu, then the player again), not yet with a real Skell.

## Event (cutscene) state

`main+0x2b2b84(obj)` tests `(*(u8 *)(**(u64 **)(obj + 0xb28) + 0x20) & 7) != 0` for "an event runs". Which global
holds `obj` is still to be resolved (Task 7).

## Frame step

From the lifted C of `main+0x1e287c` (`build/dev/*/gen/main/main_0010.c`):

- `x0` at entry is the frame object (kept in `x19`). The step is the float at `+0x38` of it (`ldr s0, [x19, #0x38]`
  at about `main+0x1e28a0`, kept in `s8`).
- `main+0xf3308(0x10)` returns a flag word; bit 0 decides a factor of 1.0 or 0.0 (`s9`), and the step is multiplied
  by it (`main+0x1e28d4`): the game's own "no step" gate.
- `main+0x30fa84()` bit 0 picks one of two paths. Path A passes `s8 * page+0x4c` (xcx60 on) to `main+0xebeb0`; path B
  bumps a counter at `+0x3c`, calls `main+0x1e2950` and `main+0xeb33c`, then passes the step to `main+0xa164b0` with
  `[x19+0x18]`. Both then call `main+0x13a250c` (the frame-time getter) and write 0 to `+0x28` of `[main+0x1df60d8]`.
- **Used (Task 7):** the step is the function's float argument `s0` (`fmov s8, s0` at `main+0x1e2894`); the game
  multiplies it by its own time scale `[x0+0x38]`, or by 0 when `main+0xf3308(0x10)` bit 0 is set (its pause).
  `rt_freecam_frame` scales `s0` at entry: freeze 0.001 (never 0, below), speed 0.05..2. Owner test 2026-12-02:
  world, creatures and the player freeze and slow; the freecam flies on. Still moving: the cloud cards, which advance
  on the sky's own step (`main+0xa16eec` sets it, `recomp/patches-upd.txt` #89).
- **Never a step of 0 (2026-12-04):** freeze first handed the frame update a step of exactly 0, and turning it on
  crashed the game (an access violation in `main+0x1c6e60`). The game never makes that combination itself: its own
  pause (`main+0xf3308(0x10)` bit 0) zeroes the step *and* sets the flag the slot update tests. With a step of 0 and the
  flag clear, CfObjManager's post update (`main+0x1f4920`) takes its `!(0 < step)` path, while `main+0xeb51c` (which
  tests the pause flag, not the step) still runs every slot's main update and about ten field systems at step 0. A
  weapon-attachment component (vtable `main+0x1c30c18`, joints `buki%02d`, about 20 entries, likely a Skell's) was
  then read with entries still full of 0xdc bytes, and a state index of 0xdcdcdcdc faulted in `main+0x1c6e60`. So
  freeze uses a tiny positive factor (`cinematic/runtime/freecam_fly.h` `FC_FREEZE_SCALE`, 1e-3: a second of game time in about
  17 real minutes), and the game takes the same paths as at speed 0.05, which the owner uses without trouble. The time
  of day does not follow the step (the game's clock counts real time), so freeze holds it on its own
  (`cinematic/runtime/freecam.c` time_of_day). Not confirmed against the original crash: it never reproduced in a run, before
  or after the change. The frozen step is 50 times smaller than at speed 0.05, so game code that divides by the step
  sees values 50 times larger than at the slowest speed.
- Earlier candidate (not used): scale the value loaded from `+0x38` (an instruction patch with a page value, as the
  xcx60 sites do), rather than writing `+0x38` itself, which would persist if it is not recomputed each frame.
  Who writes `+0x38` is still to be checked.

## Clock

Found 2026-12-04 with gdb (breakpoints on the lifted functions, a backtrace and the clock's fields before and after
its update, in a world run) and the lifted C of `main+0x1e7640` (`build/dev/*/gen/main/main_0010.c`). The clock object
and its fields are in `runtime/day_length.c`.

- **Where its update runs:** `main+0x1e7640` is called once a frame from `main+0xec250`, under `main+0xeb51c` and
  `main+0xeb33c`, inside the frame update `main+0x1e287c`, on the game thread, after `rt_freecam_frame` (the hook at
  the frame update's entry). So whatever the freecam writes to the clock is what that frame's update starts from.
- **What it does:** unless its own hold flag (`+0x8` bit 0) is set, it gets the time now, stores it as the stamp
  (`+0x18`, every frame) and counts whole real seconds from the stamp it replaced. One or more: it adds that many
  minutes to the packed time `+0x2C` and sets the float `+0x30` to the new minute; less: it adds the milliseconds
  between the two stamps, times 30 / 1000, to the float. Either way it then sets the time period (`+0x40`, 5 in the
  evening) from the packed hour and minute (`main+0x1e795c`). The step does not enter it: game speed and freeze do not
  change the clock.
- **The 18:59 lock flicker:** the freecam wrote the locked time at the frame update's entry; once a real second the
  update right after added its minute (19:00, the night period) and that frame was drawn so, before the next write
  took it back.
- **Used:** while the freecam drives the clock (`cinematic/runtime/fc_math.h` fc_clock_drive) it writes the packed time and the
  float and holds the stamp (`runtime/day_length.h` dl_stamp_held) just before the update, so the update adds no
  minute and only moves the float on by the frame's milliseconds, which the freecam reads back the next frame and
  scales by the game speed. Run 2026-12-04 (`freecam time 18:59`, `freecam lock on`, 25 s): the packed time stayed
  0x00452ec0 (18:59) and the float 1139.13 minutes at every reading; speed 0.5 moved the clock 10 minutes in 20 s,
  speed 2 20 minutes in 10 s, and freeze none.

## HUD

Found 2026-12-03 with Ghidra (`cinematic/tools/freecam_re/Decomp.java` and scripts of the same kind for strings, references and
whole address ranges) and two world runs that changed the flags below and took pictures.

- **UI root:** the object whose pointer is at `main+0x1dbfcc0` (`main+0xa1f044` sets its frame rate; vtable around
  `main+0x1c93dc8`). `[main+0x1d54ba0]` holds the address `main+0x1dbfcc0` (checked in a run).
- **Flags word at `+0x68`:** bit 0 while the UI loads (`main+0xa1f290`); **bit 1: the layouts are drawn**, tested by
  the root's render callback `main+0xa1f120`, which draws `[+0x48]` and `[+0x50]` only while it is set; bit 2 gates a
  further draw in the callbacks `main+0xa1f1a0` and `main+0xa1f218`; bit 3, when set, skips a draw in
  `main+0xa37320`. In the field the word reads 0x6. Clearing bit 1 removed the whole HUD (minimap, clock, prompts,
  targeting labels, the distance marker) and nothing of the scene.
- **Requests:** the root's update `main+0xa1f2e4` reads the word at `+0x70 + 4 * [[main+0x1d65df8]]`: bits 0/1 set /
  clear flag bit 1, bits 2/3 flag bit 2, bit 4 a new speed (`+0x88`), bits 5/6 flag bit 3; then it zeroes the word.
  The game thread writes into the word `[[main+0x1d65dd8]]` picks, as the one game setter found does:
  `main+0xa1c898(root, on)` for bit 2 (with its state mirrored at `+0x6c`), called by the screenshot task around
  `main+0x819570` (`nn::album::SaveCurrentScreenshot`). No code found requests bits 0/1: flag bit 1 stays set from boot.
- **The UI must go on rendering.** The root's update queues text while its buffers come from fixed pools of small blocks
  (`[[main+0x1d64de0]]`, five pools of 0x50 bytes from `+0x43e8`: base, bitmap, block size, count in use, hint, count;
  blocks of 0x80, 0x100, 0x200, 0x300 and 0x400 bytes, 2730 of 0x300; take `main+0x94f434`, give back
  `main+0x94f9ac`), and only the render empties them. Until 2026-12-12 the freecam cleared flag bit 1, which
  stopped it: with the HUD hidden and the player standing still the 0x300 pool rose from 168 to 241
  blocks in 90 s, and fell back once the HUD showed. A full pool answers -1, and the taker uses base - 0x300 as a 32-bit
  offset: the crash of 2026-12-12 14:49 (`main+0xa21280` writing 0x5457a1d00, with that pool's base at 0x4457a2000 in
  every run).
- **Where the draws are recorded:** `main+0xa1f120` only prepares the layouts; `main+0xa1f218` (and `main+0xa1f1a0`,
  which draws the same way into another pass) walks them and records the draws (a trace of every NVN draw's callers,
  2026-12-12).
- **Used:** a hook at both (`recomp/freecam.py`, `cinematic/runtime/xcx_hud.c` rt_xcx_hud_draw) runs the callback
  with the thread marked, and the NVN draws it records meanwhile are left out of the command buffer
  (`runtime/nvn_api_cmd.c`). `XCX_HIDE_UI` and the plan's `hideui` hide it the same way. Skipping every draw into the
  presented image instead does not work: the last pass of the scene draws into it too, and the picture turned black.
  The game's own menus are layouts of the same root and hide with it; the freecam panels and the F1 menu are our own
  overlay.

## Open: the map culling crash

Not fixed, cause not proven. A worker thread walking the map object tree (`main+0x9fa400`, its level-of-detail pick
`main+0x9fa5a0`, under `main+0x9ad0a0`) reads a garbage index and faults.

- **Seen twice:** the owner's play on 2026-12-12 14:25 (the camera about 300 m from the player, picking actors one after
  another), reading 0xc5e8484c0 in the pick; and once in `cinematic/tools/plans/freecam_far_soak.txt`, about four minutes in,
  reading 0x51c2e6888 in the walk (the address of a node's child list).
- **What it looks like:** in the first, the object's record index `+0x5c` must have held about 0xee0bxxxx to 0xee10xxxx,
  the low half of an address in that same block of memory: the map data was probably freed and used again while the
  worker still read it. Not proven; who frees it has not been found.
- **The object detail range is a suspect:** it adds its metres to the range tests in both functions (`runtime/objlod.c`),
  so the walk goes into nodes the game would skip. The same flight crashed in 1 of 3 runs at 1000 m and in 0 of 2 at 0.
- **Not the cause:** the HUD's text pool (its stray write always lands outside the game's memory).
- **On upstream's newer code (9f267d9, 2026-12-12):** the same flight, three times at the same settings (about seven
  minutes each), did not crash. Upstream fixed a different map crash there (`runtime/render_lists.c`); with this one at
  about 1 in 5 before, three clean runs do not show it is gone.

The plan's `freecam view` needs a `freecam ghosts` line first; without it the camera goes to the world's origin. 6.4 km
from the player the ground under them was unloaded, they fell and the game stayed on its loading screen. Up to 3 km in
two directions they stayed on the ground.

## Panel tests

Two test hooks (`runtime/cfg_rows/test_hooks.inc`, environment only) check the panels in the running game; each logs a
summary line and quits.

- Layout: `XCX_FREECAM_UI_TEST=900:45 XCX_FREECAM_UI_TEST_DIR=<dir> ./xcx` shows the panels at the title screen with
  a sample sequence and writes one picture per UI scale (0.2 to 2). The log ends with `freecam ui test: done, N
  overflowing item(s)`: every widget that runs past its panel's visible area, by label. `XCX_FREECAM_UI_CHECK=1`
  runs the same check in normal play.
- Input: `XCX_FREECAM_INPUT_TEST=900 ./xcx` (title screen), or in the world on a profile copy:
  `XCX_INPUT_SCRIPT=<repo>/tools/input/load_save_fast.txt XCX_ASSUME_FOCUS=1 XCX_FREECAM_INPUT_TEST=world ./xcx
  --profile <copy>`. SDL events pushed into the window's queue double-click and type into fields, flip the window
  focus, play and pause with Space, and cancel with Escape; each step logs ok or FAILED, then `freecam input test:
  done, N failure(s)`. It caught the dropped key releases (a held Enter ended every later edit as it started) and
  Escape opening the settings menu from a field.

## Catching a picture glitch

The flight recorder keeps the last presented frames, the freecam panels and the settings menu included, and F8 writes
them as PNGs (the 30 frames after the press too). At its default 320x180 a UI glitch is unreadable, so start the game
with larger pictures, a short ring and the slow-frame trigger off:
`XCX_FLIGHT=1 XCX_FLIGHT_FRAMES=150 XCX_FLIGHT_SPIKE_MS=0 ./xcx` (the 2026-12 runs also had a local patch for 1280x720 thumbnails, not kept). Press F8 right after the
glitch; the dump goes to `<game>/../flight/<date>-f<frame>/` (`XCX_FLIGHT_DIR` moves it). Cost while it runs: one GPU
blit and a 3.7 MB copy into host memory per frame, and w x h x 4 bytes of host memory per frame kept (150 frames at
1280x720: 550 MB); nothing at all when `XCX_FLIGHT` is off.

## Smooth capture pictures

The pictures of a smooth capture (`cinematic/runtime/fc_capture.c`) are the size of the game window, letterbox bars included: the
game picture is fitted into the window and the bars are part of the saved frame. Use an even window width and height
when the frames go to ffmpeg as yuv420p, which needs both even. Each frame is queued as RGBA for the writer threads, so
the peak memory of a capture is about 0.6 GB at 4K. The panel and the log say "Captured" only when the writers have
saved the last picture; quit the game before that and the last frames are cut short.

## Depth under the mouse

Go for Stick to surface (2026-12-04, Plan 4 Task 2). `cinematic/runtime/fc_depth.c` copies the 3x3 scene-depth texels round an
asked place of the game picture as the frame's G-buffer pass ends (`fc_depth_copy`, called from `runtime/vk_exec.c`
vk_exec_pass_end; the pass and its camera are the ones `cinematic/runtime/fc_capture.c` fc_capture_pass finds for the overlay,
read by fc_capture_pass_cam, so the texels and the camera are always the same frame's), and the present thread
unprojects the nearest of the nine with that camera (`cinematic/runtime/fc_math.h` fc_unproject_gl).

- The depth: D32F_S8, OpenGL clip depth stored as z_ndc * 0.5 + 0.5 (the game sets NEAR_IS_MINUS_W; nothing is read
  under any other mode). The projection's depth row is (0, 0, a, b) with a = -1, an infinite far plane: the depth is 0
  at the near plane and 1 infinitely far, so it is not a reversed depth. Where nothing wrote depth (the sky, the
  clouds, the moons) it holds 1, which fc_unproject_gl returns as 0, "sky".
- The size: the depth image is the render size, not the window's or the output's. With window 1600x900, output 1920x1080
  and render scale 67 it was 1288x728; u, v from 0 to 1 across the picture map to the same fraction of it.
- The rows run from the top of the picture down: probes below the centre hit ground nearer the camera, above it
  farther, and the top row of a level view hits the sky.
- u, v are across the shown game picture (its rectangle: `ui/freecam_ghosts.cpp` gfx_fit_rect, then
  freecam_ui_game_rect), not the window: with the panels docked the picture is only part of the window, and a probe of
  the window's centre would miss it. The look-at point's code turns the mouse into that rectangle.

Measured (`cinematic/tools/plans/freecam_probe.txt`, the settings above, world 15, orbit round the player; the detail line's
"plane" is the distance along the same line to the level plane at the player's feet):

| View | Place | Point's distance | Expected | Note |
| --- | --- | --- | --- | --- |
| pitch -37, 10.00 m from the head | 0.5 0.5 | 9.83 m, y -47.61 | the head at 10.00 m, y -47.71 | on the face, its x and z the player's within 0.02 m |
| | 0.5 0.7 | 10.687 m | 10.710 m | ground, 0.2% |
| | 0.5 0.85 | 9.689 m | 9.752 m | ground, 0.6% |
| | 0.25 0.85 | 10.055 m | 10.234 m | 1.7%, grass |
| | 0.75 0.95 | 9.370 m | 9.704 m | 3.4%, y 0.26 m above the feet: a grass tuft |
| | 0.5 0.3 | 15.876 m | 15.910 m | ground, 0.2% |
| pitch -76 | 0.5 0.75 | 13.416 m | 13.629 m | 1.6% |
| | 0.2 0.2 | 16.586 m | 16.221 m | 2.2% farther, y 0.31 m below the feet: the ground falls away there |
| pitch -2 | 0.5 0.02 | sky | sky | |
| | 0.1 0.02 | 899 m | | the cliff at the top left |
| | 0.5 0.9 | 5.812 m | 6.003 m | 3.2%, y 0.06 m above the feet: at a grazing view a few centimetres of height move the point tenths of a metre |

Every probe of bare, flat ground was within 2% of the plane, and the point's height matched the feet's to a few
centimetres; the misses are grass and tufts standing above the plane or ground falling away from it, and grass is what the
nearest of the 3x3 texels picks on purpose (a thin thing under the mouse is what the user points at). Water and other
things drawn after the G-buffer pass are not in this depth: the point lands on what is under them. Cost: nothing unless
asked; while asked, one 36-byte copy and two barriers per frame.
