# Freecam and camera sequencer: design

Status: draft for approval. Personal build, not an upstream contribution.

## Intent

A cinematic camera for *Xenoblade Chronicles X: Definitive Edition* 2.0.0 in XCX Recomp, for recording footage. The
owner flies a free camera through the world, frames shots (position, rotation, FOV, roll), records them as keyframes,
and plays them back as smooth camera moves while the game runs, is slowed or is frozen. The inspiration is
NX Optimizer's UltraCam ("Beyond" freecam and sequencer), whose XCX version is a closed binary for 1.0.1 / 1.0.2 and
cannot be reused; only its feature set informs this design.

## Goals

1. Free flight in all three dimensions, independent of the player and of collision.
2. Live FOV and tilt (roll) control.
3. A keyframe sequencer that feels like Blender's animation tools (owner's request): a frame timeline with per-channel
   rows (dope sheet), per-key interpolation, a Graph Editor with Bezier handles, auto-key, lock-camera-to-view, undo,
   markers, Blender's keys; several shots per sequence with a camera-cuts track (after Unreal's Sequencer); play, pause,
   scrub, loop; save and load sequences.
4. An ImGui panel showing every live value (position, rotation, FOV, roll, speed, keyframe index, time, play state)
   and controlling the sequencer.
5. The player character stays controllable on the gamepad while the freecam flies on the keyboard and mouse.
6. Freeze the game world and slow it down (game speed), with the camera still free.
7. Auto-hide the game's HUD while the freecam is on.
8. Smooth capture mode: a fixed time step per frame so a sequence plays back perfectly smoothly regardless of the real
   frame rate, with optional numbered full-size screenshots.
9. Keyframe the depth of field (focus distance, blur strength) and the time of day; lock the time of day.
10. Look-at and orbit modes (track the player or a fixed point), and an in-world preview of the keyframe path.

## Non-goals

- Windows support, Russian UI text, upstream docs and review rules. The code should not go out of its way to break
  Windows, but nothing is tested there.
- Game versions other than 2.0.0 (build `EC4ED46BBC4A9EBB`).
- Video encoding. Capture is OBS (real time) or numbered PNGs (smooth capture mode) assembled with ffmpeg by the owner.
- Cutscene camera override. Freecam during cutscenes is a stretch; not required in this version.
- Lua or native-provider mod API. That system deliberately exposes no game state; the freecam lives in the runtime.

## Anti-goals

- A freecam that only moves the rendered picture: if culling, LOD or shadows stay at the gameplay camera, shots away
  from the player show holes and pop-in, and the feature fails its purpose even if it "works". (Streaming following
  the camera is best effort; see "Decisions made with the owner".)
- Any change that can corrupt saves. Freecam, freeze and game speed must leave nothing in the game's state that a save
  would capture once it is turned off: the player is never moved, and the clock is restored on exit (see "Decisions made
  with the owner").
- Cost when off: with the freecam off the game must behave and perform exactly as without it (hooks read one flag).

## Constraints

- The game is ARM64 code lifted to C at generation time. Code cannot be patched at run time; every hook is decided
  when the C is generated: function-entry hooks (pattern: `recomp/dev_warp.py`, `HOOKS`, verified against the 2.0.0
  build id and instruction words) and instruction-site patches (`recomp/patches-upd.txt`, run-time switchable sets).
- Generated C is never edited by hand; hooks go through `recomp/`.
- Game logic hooks run on the game thread. The ImGui panel runs on the render/present side. Shared state between them
  must be lock-free or briefly locked; the game thread must never wait on the UI.
- Build and run on Linux (the owner's platform): SDL3 window/input path (`runtime/input_sdl.c`,
  `runtime/ui/menu_sdl.cpp`), system clang, lld and Ninja, `tools/dev_build.py --game <game> --install`.
- Reserved keys: F1, F8, F10, F11, Esc (menu, flight recorder, overlay, window).
- Everything derived from the game (disassembly, notes with dumped data) stays out of shared places; offsets and short
  instruction-word checks in source are fine, as the existing patch files do.

## Approaches considered

| | Approach | Trade-off |
|---|---|---|
| A (chosen) | Override the game's own camera: hook where the game computes its final view (position, orientation, FOV) each frame and write the freecam's values there | Culling, LOD, shadows, streaming, DoF, DLSS motion vectors and the clock all follow the freecam. Costs reverse engineering up front. |
| B | Rewrite the scene camera block (vertex c3, 0x300 bytes) during the Vulkan replay | Works within days (the block is already found by `vk_dlss.c`), but the game still culls and streams around the real camera: holes and pop-in away from the player. Rejected (anti-goal). |
| C | B as a prototype, then A | Wasted work on B; its artefacts could mask problems in A. Rejected. |

The owner chose A. The sequencer and panel are built against an internal camera state, independent of the hook, so
they can progress while the reverse engineering runs.

## Decisions made with the owner

- Personal build, Linux only, English only.
- Input split: **keyboard and mouse fly the freecam, the gamepad drives the game.** While the freecam is on, keyboard
  and mouse input no longer reaches the game's virtual controller; the gamepad reaches it unchanged. The runtime today
  merges keyboard and gamepad into one Switch npad (`runtime/input.c`), so this needs a per-source gate there.
- Scope: all of goals 1 to 10 in the first version.
- Time of day and saves: when the freecam turns on, the game clock's packed time is remembered; any lock, set or
  keyframed time change is undone when the freecam turns off, so saves made after filming are unaffected. Saving while
  the freecam is on is not blocked (a save made then keeps the changed time; accepted).
- Milestone 2 pass criterion: the game renders from the freecam with visibility culling, LOD and shadows following it.
  Streaming following the camera is best effort; if it follows the player, the panel shows the camera's distance from
  the player as a warning. This is the go/no-go gate for milestones 3 onwards.
- Cutscenes (events): while an event plays, the freecam, freeze, game speed and smooth capture suspend themselves (the
  game camera, game step and clock run as normal) and resume afterwards. The freecam hook therefore needs an
  "event active" check, found during milestone 2. Freecam footage of cutscenes is out of scope for this version.

## Design

### Components

- `runtime/freecam.c` / `freecam.h`: the camera state (pose, FOV, roll, speed, mode), flight integration, hotkeys,
  the hook entry points the generated code calls, freeze / game speed / HUD state.
- `runtime/freecam_seq.c` / `.h`: keyframes, interpolation, playback clock, save/load. Pure arithmetic, testable
  without the game (as `day_length.h` is), with a small test in `tests/`.
- `recomp/freecam.py`: the verified 2.0.0 hook sites (entry hooks and patch-set sites), built like
  `recomp/dev_warp.py`: build id + SHA-256 + instruction words checked, no hooks on any other build.
- `runtime/cfg_rows/freecam.inc`: settings (on/off of the feature, default speeds, sensitivity, key binds, capture
  directory, smoothing defaults).
- `runtime/ui/freecam_page.cpp`: the ImGui panel (its own window, not a tab of F1).

### 1. Finding the camera (reverse engineering milestone)

Known anchors in 2.0.0 `main`:

- `main+0xab514`: the gameplay camera's rotation update; turn speed at `+0xb4` of the camera parameters; pitch at
  `main+0xab74c`, yaw at `main+0xabab8` (`recomp/patches-upd.txt`, right-stick camera turn).
- The scene camera block, vertex constant buffer c3, 0x300 bytes, holding the view and projection the scene draws use
  (`runtime/vk_dlss.c`, camera motion vectors). Its contents give known-good matrices to match against guest memory.
- `main+0x1e287c`: the game's frame update, already hooked by the dev warp; once per frame on the game thread.
- The player's actor and position (`runtime/dev_warp.c` header comment).

Work: find the object holding the active camera's final pose and FOV, the function that writes it each frame after
gameplay, event and battle camera logic have run, and the point after which the renderer derives view, projection and
culling frustum from it. The hook goes at that point: an entry or site hook that, while the freecam is on, overwrites
position, orientation (or look-at target + up) and FOV with the freecam's. Output of this milestone: a short notes
file (`docs/freecam-re.md`, offsets and field layouts only) and a debug hook that logs the found values next to the c3
block's, proving they match.

Tools: Ghidra with a Switch NSO loader on the 2.0.0 `main` (from `game/exefs/main`), `tools/xcx_sym.py`, objdump,
gdb on the running Linux build (guest address = host address, so guest memory is readable directly), temporary
logging hooks.

The game's coordinate system, units, handedness, and whether it stores Euler angles, a matrix or a look-at, are found
here. The freecam keeps its own pose as position + yaw/pitch/roll in degrees + FOV in degrees (vertical), and converts
to whatever the game stores at the hook.

### 2. Freecam control

- Toggle with F3 (configurable). On entry the freecam starts at the game camera's current pose and FOV, so nothing
  jumps. On exit the game camera resumes where it was.
- Keyboard, after Blender's fly mode: W/S forward/back, A/D strafe, E/Q up/down (world up), Shift x4 speed, Alt x0.25
  speed; Z/C roll; +/- or Ctrl+wheel FOV (clamped 5 to 120 degrees); mouse wheel base speed (logarithmic steps); R
  resets roll; Home returns to the player. Space is the sequencer's play key, so it does not fly. Arrow keys are the
  sequencer's (section 5); looking without the mouse uses the numpad (8/2/4/6). Every key can be rebound.
- Mouse: look while captured (the existing capture logic in `input_sdl.c`).
- Movement is smoothed (configurable acceleration / damping) and time-based on real frame time, so it is unaffected by
  freeze and game speed.
- Gamepad input passes through to the game unchanged.

### 3. Freeze and game speed

The frame update at `main+0x1e287c` passes one step to the field, battle and event updates. Freeze scales that step
by 0.001, never to 0 (a step of 0 crashed the game, `docs/freecam-re.md` "Frame step"); game speed scales it (0.05 to
2.0). Rendering, the freecam and the UI keep running. What still moves when frozen
(particles, cloth, water, the sky, audio) is found by testing; each item that matters gets its own follow-up hook only
if it spoils shots. Effect on the clock: frozen time also stops the time of day, and game speed scales its pace (times
Day length's), unless the time-of-day lock or a keyed time drives it (section 7).

### 4. HUD hiding

Find the game's HUD / layout root and suppress its draw while the freecam is on (setting `freecam_hide_hud`, default
on). Reverse engineering, like section 1. Fallback if the HUD has no clean switch: skip the HUD's draw pass in the
Vulkan replay (it is drawn after the scaling pass, which `vk_dlss.c` already locates). The runtime's own overlays
(F10, the freecam panel) are hidden separately by their own keys.

### 5. Sequencer (Blender-style)

The owner wants the sequencer to feel like Blender's animation tools. Time lives on a frame timeline, values live on
channels with their own keys, and editing works through a dope sheet, a Graph Editor and Blender's keys.

**Time.** A sequence has a frame rate (24, 30 or 60), a start and an end frame, and a playhead. Keys sit on whole
frames (sub-frame keys are not needed). Playback evaluates the curves at fractional frames, so motion is smooth at any
display rate.

**Channels.** Each has its own keys and curves (F-curves, one per scalar):

| Group | Channels |
|---|---|
| Location | X, Y, Z |
| Rotation | quaternion W, X, Y, Z (shown as yaw, pitch in the dope sheet group; edited as Euler in the Graph Editor, see below) |
| Roll | roll |
| Lens | FOV (displayable as focal length in mm on a 35 mm filmback, same value) |
| Depth of field | focus distance, strength |
| Time of day | game minutes since midnight (unwrapped: the curve may run past 1440 and wraps on write) |
| Look-at | target (none / player / point), stepped; when set, the orientation is computed and the rotation keys are ignored for that span |

Inserting a key with **I** keys the Location, Rotation, Roll and Lens groups at the playhead (Blender's "Location,
Rotation & Scale" default). The panel can key a single group, as Blender's I menu does.

**Interpolation.** Per key, applying to the segment after it, as in Blender: Constant, Linear, Bezier (default). Easing
presets (ease in, ease out, ease in-out) set the handles. Handle types per key: Auto-clamped (default: smooth, no
overshoot past neighbouring key values), Auto, Vector, Aligned, Free. Curves are 2D cubic Beziers in (frame, value), as
Blender's F-curves are, evaluated by solving for the frame then reading the value.

**Rotation.** Interpolating Euler angles per axis gives flips and gimbal problems. The rotation is stored and keyed as
a quaternion; its four F-curves are evaluated and the result normalised, as Blender does for quaternion rotation.
Consecutive keys are sign-aligned (shortest path). The Graph Editor shows yaw and pitch derived from the quaternion
curves for reading, and edits their timing (handles in frame); value edits on rotation curves are done by flying the
camera and re-keying. Yaw is unwrapped across keys so it never jumps by 360.

**Path.** The camera's location is the three location F-curves; the in-world path preview (section 8) draws the
location they produce at every frame of the range. An optional "constant speed" setting per segment re-times the
segment so the camera moves at even speed along it.

**Dope sheet / timeline.** The bottom panel. Rows per group (expandable to channels), a Summary row and a Markers row.
Keys are diamonds; selection by click, Shift+click, box select (B or drag), all (A), none (Alt+A). Grab (G) moves
selected keys in time with frame snapping; S scales their timing around the playhead; Shift+D duplicates; Ctrl+C /
Ctrl+V copy and paste at the playhead; X or Delete deletes. Scrubbing on the frame ruler moves the playhead and the
camera follows (when not flying freely, below). Ctrl+wheel zooms the time axis, middle-drag pans, Home frames all.

**Graph Editor.** A second view (toggle with Tab in the panel, or side by side when the panel is wide) showing the
selected channels' curves over frames. Keys and their two handles are selectable and draggable (G), with box select
and the same delete, copy and paste. The handle type and interpolation of the selected keys are set from the header or
with V (handle type) and T (interpolation), Blender's keys. Channel visibility toggles per curve; Home frames all,
Ctrl+wheel / Ctrl+middle-drag zooms each axis, middle-drag pans. Normalise view (each curve scaled to -1..1) as an
option, since position and FOV have very different ranges.

**Transport and navigation.** Space plays and pauses; Shift+Ctrl+Space plays backwards; Shift+Left / Shift+Right jump to
start / end; Up / Down jump to next / previous key; Left / Right step one frame. Loop is on by default within the
range.

**Auto-key.** A record toggle: while on, changing the camera (flying, FOV, roll) at a frame inserts or updates keys
for the changed groups at the playhead, as Blender's auto-keying does in "add and replace" mode.

**Lock camera to view.** When on and the playhead is still, the freecam *is* the sequence camera at the playhead: fly
it to adjust the shot, then I to key (or auto-key does it). When off, the freecam flies freely and the sequence camera
shows only as a ghost (section 8), so the path can be watched from anywhere. During playback the view follows the
sequence unless "view from freecam" is chosen (then the playing camera is a moving ghost).

**Markers.** M adds a marker at the playhead, named in the panel; markers show on the ruler and can be jumped to
from a list. They are labels only in this version.

**Shots and camera cuts (from Unreal's Sequencer, owner's request).** A sequence file holds one or more *shots* and
a *cuts* track, so one playback can cover an edited scene.

- A shot is one camera: its own name, its own Location, Rotation, Roll, Lens, Depth of field and Look-at channels on
  its own local frame range. Everything above (keys, interpolation, Graph Editor, auto-key, lock to view, ghosts)
  works on the shot being edited, chosen from the shot list or by clicking its clip.
- The *Time of day* channel and the markers belong to the sequence, not to a shot, so cutting between shots never
  makes the clock jump.
- The cuts track sits at the top of the dope sheet on the sequence's own timeline. Each cut is a clip
  `[start, end)` showing one shot from a chosen frame of that shot onwards. Clips can be added (Ctrl+B at the playhead
  adds a cut to the selected shot), moved, trimmed by dragging either edge, reordered and deleted; clips do not
  overlap, and a gap plays the freecam as it is.
- Playback walks the sequence timeline: at each frame the active clip picks the shot and its local frame (clip offset
  + frames into the clip). A cut is a hard cut on a frame boundary; there are no blends between shots in this version.
- With "Edit shot" on, the timeline shows the selected shot's own frames for detailed work. With "Edit sequence" on, it
  shows the sequence timeline with the cuts on top and the active shot's keys mapped under its clips.
- Ghosts and path (section 8): the edited shot's in full colour, other shots' paths dimmed (toggleable), so a cut's
  continuity can be judged from the freecam.
- A new sequence starts with one shot and one cut covering its whole range, so a single-shot sequence works without
  touching the cuts track at all.

**Undo.** Ctrl+Z / Ctrl+Shift+Z undo and redo every sequence edit (keys, handles, interpolation, markers, shots, cuts, range,
frame rate). Implemented as whole-sequence snapshots per edit (sequences are small), capped at 200 steps. Camera flight is
not an undo step.

**Files.** JSON in `<game>/profile/freecam/<name>.json` with a format version; save (Ctrl+S), save as, load, new, list
in the panel. Unsaved changes are marked and asked about before load, new or quit.

Playback runs on real time, or in smooth capture mode on the fixed step (section 6).

Keys are Blender's where Blender has one; all are rebindable. Sequencer keys act only while the freecam is on, and
the dope sheet / Graph Editor keys only while the mouse is over the panel (so G or S never fight with flight keys).

### 6. Smooth capture mode

While on, the game's frame step and the sequencer's clock both advance a fixed 1/N s per frame (N = 30 or 60), and
the frame limiter is told to take as long as each frame needs, so slow frames cost wall time instead of motion. Optional
full-size PNG per frame to `<capture dir>/<sequence>/f<frame>.png`, written by a background thread, reusing the
`XCX_SHOTS` readback path in `runtime/boot.c` / the present. Audio will be out of sync in this mode; that is accepted.
The frame-step side reuses the same hook as freeze and game speed.

### 7. Depth of field and time of day

- DoF: `runtime/vk_bokeh.c` today offers presets only (`BOKEH = off|horizon|vista|portrait`). Add a continuous
  control the freecam drives every frame: focus distance and blur strength (and near/far falloff if the effect needs
  it). The freecam panel exposes it; keyframes carry it.
- Time of day: lock (stop the clock at the current time) and set (jump to a time), using the clock layout documented
  in `runtime/day_length.h` / `day_length.c`. Keyframes may set time of day; playback writes it each frame.

### 8. Look-at, orbit and path preview

- Look-at: the camera keeps its position and turns to face a target: the player (actor position from the dev warp's
  lookup, plus a height offset) or a fixed point (picked as "the point the camera is looking at now" at a set
  distance). Roll stays the owner's.
- Orbit: the camera circles the target at a radius and height, mouse to orbit, wheel to change the radius.
- In the sequencer a keyframe can be marked "look at player" so the orientation is computed rather than interpolated.
- Path preview and camera ghosts (owner's request): while editing (not during playback or capture) the scene shows
  the interpolated path and, at every keyframe, a ghost of the camera: a small wireframe camera body plus its view
  frustum, oriented by the keyframe's rotation and roll, its opening set by the keyframe's FOV, with the keyframe number
  beside it. The selected keyframe's ghost is highlighted; the playhead's interpolated pose is shown as its own ghost
  while scrubbing. Because the freecam renders the world, flying the freecam away from the path shows it all from
  another point of view. Drawn by projecting with the current view-projection as ImGui overlay lines (no renderer
  changes); lines behind the camera are clipped at the near plane. Depth-tested 3D lines are a later option.

### 9. Panel

Two ImGui windows, both toggled with F4 and hidden automatically during playback when "hide UI during playback" is on
(and always hidden from smooth capture's screenshots):

- **Properties** (docked right): freecam on/off, mode (free / look-at / orbit), speed; live position, yaw, pitch, roll,
  FOV (and mm); game freeze, game speed, HUD hidden, time of day and lock, DoF focus and strength; capture settings;
  sequence file (new, load, save, save as); shot list (add, rename, duplicate, delete); the selected key's frame, interpolation, easing and handle types, editable;
  marker list.
- **Timeline** (docked bottom): transport, auto-key, lock-camera-to-view, frame, range and frame rate fields, then the
  dope sheet or the Graph Editor (Tab switches).

The cursor is released while the mouse is over a panel and recaptured for flight on click in the scene.

```
 [|<][<◆][ ▶ ][◆>][>|]  ●Auto-key  🔒Lock to view   frame 142 / 0–600 @ 30 fps   [Bezier ▾][Ease In-Out ▾]
 ────────┬─────────0────────100───────|200────────300────────400────────500────────600
 Summary │         ◆          ◆       |   ◆           ◆                  ◆
 Location│         ◆          ◆       |               ◆                  ◆
 Rotation│         ◆          ◆       |   ◆           ◆                  ◆
 FOV     │         ◆                  |               ◆
 Focus   │                    ◆       |                                  ◆
 Time    │         ◆                  |                                  ◆
 Markers │        ▲intro             ▲reveal                ▲flyover
```


### 10. Input gate

In `runtime/input.c`, while the freecam is on: keyboard and mouse state goes to the freecam and is left out of the
game's npad; gamepad state reaches the npad unchanged. The keys the menu reserves keep working. When the freecam turns
off, keyboard input to the game resumes after all keys are released (the same rule `input_menu` uses), so a held W does
not walk the player.

## Milestones

1. Toolchain on Linux (clang, lld, Ninja) and a clean dev build installed over `game/`, saves backed up.
2. Camera reverse engineering and a proven override hook (a fixed offset camera that the game renders from correctly,
   culling and streaming included).
3. Freecam flight, FOV, roll, input gate.
4. Freeze and game speed.
5. Sequencer core (channels, F-curve evaluation, quaternion rotation, file format, undo) with its arithmetic tests;
   panel with timeline, dope sheet and transport.
6. Graph Editor.
7. Shots and camera cuts.
8. HUD hiding.
9. Smooth capture mode.
10. DoF control and time of day.
11. Look-at, orbit, path preview and camera ghosts.

Milestones 5 to 7 (sequencer, panel, Graph Editor, shots) can be built against a stand-in camera while milestone 2 runs.

## Builder's calls (made during design review)

- The frame update `main+0x1e287c` gets one entry hook that calls both `rt_dev_warp_frame` and the freecam's frame
  function; `recomp/freecam.py` and `recomp/dev_warp.py` share the site through one table so neither drops the other.
  The freecam hook is built into every 2.0.0 build; it returns after one flag read while the freecam is off. The dev
  warp keeps its own `XCX_DEV_WARP` gate unchanged.
- The work is built from this checkout (VERSION 0.1.22). Milestone 1 builds it unchanged first and checks that the game
  and saves behave as the installed release (0.1.22+f0b2310) does; `--install` keeps the release exe as `xcx.release`
  to fall back to.

## Left to the builder

- Exact smoothing constants, default speeds, panel styling and default key binds beyond those listed (keep them
  configurable).
- JSON library choice (a small MIT/zlib single-header one, noted in `THIRD_PARTY_NOTICES.md`) or a hand-written writer
  and reader.
- How the hook writes the pose (Euler, matrix or look-at), decided by what milestone 2 finds.
- Which of freeze's leftover motions are worth extra hooks.

## Risks

- The camera may be split across several systems (gameplay, battle, event, Skell, map) with no single final write;
  the hook may need to sit on the renderer's view setup instead. Milestone 2 decides before anything depends on it.
- Streaming may be driven by the player's position rather than the camera's; far flights may then still show
  unloaded areas. Accepted; noted in the panel as a distance readout.
- Freeze via the frame step may leave some systems running or break physics on resume. Found by testing.
- The source checkout and the installed release (0.1.22+f0b2310) must match, or `--install` replaces more than the
  freecam changes.
