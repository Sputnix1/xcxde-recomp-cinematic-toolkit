# Freecam look-at targets and path markers: design

Extends [2026-12-01-freecam-design.md](2026-12-01-freecam-design.md) (section 8, "Look-at, orbit and path preview").
Personal Linux build, English only, as that design.

## Intent

The owner records cinematic footage with the freecam and its sequencer. After Plan 3 they found look-at hard to use:
the look-at point is invisible, so they cannot see what the camera tracks; only the player can be tracked; the
tracking is rigid ("robotic"); and the path preview shows camera ghosts only at keys, so the camera's speed and aim
between keys cannot be read. This plan makes the target visible and editable in the world, lets any actor be the
target, smooths the tracking, and spreads markers along the path in time.

## Goals

1. **Target per shot.** Each shot of a sequence stores its look-at settings: the mode (free, look at, orbit), the
   target (player, point or actor) and a damping value. One sequence can cut from tracking an enemy to a fixed point.
   (Owner's choice: per shot, not one setting for the sequence.)
2. **Visible point with a move gizmo.** A point target is drawn in the world as a small marker with X, Y and Z arrows,
   as Blender's move gizmo. Dragging an arrow moves the point along that world axis. **Stick to surface**: with it on,
   dragging the marker itself slides it over whatever surface is under the mouse (ground, walls, a Skell). The point's
   position is keyable, so it can move during a shot.
3. **Any actor as target.** "Pick actor", then a click on a character in the world, picks the nearest actor to the
   click; the picked actor is outlined in the world. Tab cycles through actors near the camera when the click lands
   between two. No names (they would need more reverse engineering).
4. **Despawn and reload.** Actors have a new identity after a reload, so actor references live for one play session.
   When the actor despawns or cannot be found, the camera keeps looking at the last position it knew and the panel
   says the actor is lost ("Lost: last seen 12 m away"); picking again repairs the shot.
5. **Damping.** How slowly the aim catches up with the target: 0 is rigid (as now), higher trails softly. Computed per
   frame from the frame step, so a smooth capture comes out the same every time, and playback, preview and capture
   agree.
6. **Markers along the path.** Besides the key ghosts, small camera markers at a fixed time interval (default every
   0.5 s, adjustable): bunched where the camera is slow, spread where it is fast, each showing where the camera points
   at that moment.

Panel sketch (the Look-at section):

```
Look at  [Actor ▾]  Lost: last seen 12 m away   [Pick actor]
Damping  [ 0.40 ]
```

## Non-goals

- Actor names or a named actor list.
- Actor references that survive a reload or a save load.
- Hitting surfaces that are not on screen (the game's collision ray test).
- Changing how the camera itself moves between keys (damping applies to the aim only).

## Anti-goals

- Any new crash risk from calling game functions: the actor walk reads memory only, with validity checks; it never
  calls game code.
- Captures that differ between runs (damping must be deterministic per frame).
- Breaking sequence files saved by Plans 2 and 3: they load as "target from their FC_LOOKAT key, no damping".
- Markers, gizmo or outline in captured frames (as the path preview: never in captures).

## Constraints

- Owner decisions carried from earlier plans: timeline frame numbers are the unit (Blender); leaving the freecam
  restores the entry time; the panel input test's UI scale pin stays.
- The overlay is drawn by the present thread as ImGui lines, projected with the camera of the frame being shown
  (`runtime/fc_capture.c` fc_capture_view, `runtime/ui/freecam_ghosts.cpp`, commit d65be3f).
- Game memory is written only by the game thread; the present thread asks through atomics (Plan 3's thread split).
- Tests: host tests for pure logic (`tests/freecam_fly_check.c`, `tests/freecam_seq_check.c`); game runs only on a
  copy of the profile (`tools/run_game.py`, plan lines in `docs/testing.md`).

## Approaches

**Stick to surface: finding the surface under the mouse.**
- *Depth of the frame on screen (chosen).* Read the depth of one pixel under the mouse from the frame's depth image
  (the bokeh pass already uses it) and unproject it with the shown frame's camera. Cheap, no new reverse engineering;
  it hits only what is visible, which is what placing a point by eye wants.
- *The game's collision ray test (rejected).* Real collision, works off screen, but needs days of reverse engineering
  and calling game code (crash risk), and collision shapes differ from what is seen.

**Finding actors.**
- *Walk the game's actor table (chosen).* `[main+0x1d55130]` (index = handle >> 19, 0x18-byte entries from `+0x10`,
  position at actor `+0x50`; `runtime/xcx_player.c`, docs/freecam-re.md "Player actor"). The work is telling live
  characters from projectiles and props; a few runs on a profile copy settle it.
- *Walk the object manager's update slots (rejected).* Less known, and tied to the code in the freeze crash.

The owner picked both chosen approaches.

## Design

### Data (sequence and shots)

- `FC_LOOKAT` (already a per-shot constant channel: 0 none, 1 player, 2 point) gains **3 actor**.
- New per-shot channels: **damping** (constant or keyed), and the point position **X, Y, Z** (keyable, replacing the
  fixed `look_point[3]`, which becomes the value of a shot without keys on those channels).
- Actor shots store the actor's **handle** and its **last known position**. The handle is valid for the play session
  only; on load it is kept but treated as lost until it matches a live actor with the same handle.
- Sequence JSON: new fields are optional; older files load with damping 0 and the point from `look_point`.

### Actors

- Runtime (game thread, once per frame update): walk the actor table, keep a small list of live candidate actors
  (handle, position, a height for the look offset) within a range of the camera; publish it to the present thread
  with a seqlock like the player position.
- Which entries are characters (party, NPCs, enemies, Skells) is found in reverse-engineering runs and recorded in
  docs/freecam-re.md.
- Picking: the click becomes a ray from the shown frame's camera; the candidate nearest to the ray (angle, then
  distance) is picked. Tab steps through candidates near the camera, nearest first.
- Tracking: each update, the target is the actor's position plus a look height. When the handle no longer resolves
  to a live actor at a plausible position, the target stays at the last known position and the panel shows "Lost".

### Point gizmo and Stick to surface

- Drawn in the overlay: the point, three axis arrows (X red, Y green, Z blue as Blender), hover highlight.
- Dragging an arrow: the mouse's motion is projected onto that axis's screen direction to move the point along the
  axis. Dragging the centre with Stick to surface on: each frame, the depth under the mouse is read and unprojected,
  and the point moves there; with it off, the centre moves in the plane facing the camera.
- Moving the point while auto-key/keying is on keys the point channels as the camera's keys are keyed (Plan 2's I
  and state colours).
- Depth read: the renderer copies one depth texel (or a small block, taking the nearest) under the mouse from the
  frame's G-buffer depth into a host-visible buffer at the frame's end, only while a drag or pick asks for it; the
  present thread gets the value a frame later and unprojects it with that same frame's camera. The sky (infinite
  depth) gives no surface: the point does not move.

### Damping

- A critically damped follow of the aim direction (or of the target position the aim points at; the builder picks
  the one that looks better for orbit as well as look-at), with a time constant from the damping value. Stepped with
  the sequence's frame step during playback and capture, so it is deterministic; reset at a cut and when playback
  starts, so a shot starts aimed at its target.

### Path markers

- While editing (not during playback or capture), at every interval along the sequence (default 0.5 s, a field next
  to the ghost toggle), draw a small camera marker oriented by the sampled pose, lighter than the key ghosts.
- Uses the same sampling as the path line; markers are skipped where they would overlap the key ghosts.

### Panel

- Look-at section: Mode, Target (Player / Point / Actor), the actor status ("Tracking", "Lost: last seen N m away"),
  Pick actor, Damping, Stick to surface; the point's X, Y, Z fields with Plan 2's key state colours.
- Path preview: the marker interval field.

## Calls made during design review (controller's, for the owner to check)

1. **Reverse-engineering gate first.** The plan starts with two spikes on a profile copy, each with a go/no-go:
   (a) the actor table: which entries are characters, whether handles carry a generation (reuse safety), and that
   `+0x50` is the same world space as the camera for party, NPCs, enemies and Skells (the player's tracking already
   shows it for the party); (b) the depth read: that the G-buffer depth can be copied under the mouse after its pass
   and unprojects to the right point with `fc_capture_view`'s camera of the same frame (reversed depth, infinite far
   plane, render resolution against window size with DLSS and scaling). Fallbacks: no character filter → every live
   entry in range is a candidate (Tab matters more); no depth → the gizmo ships with axis and camera-plane drag only,
   and Stick to surface is dropped.
2. **Lost rule.** An actor is lost when its handle no longer resolves (generation mismatch, freed slot) or its position
   jumps more than 50 m in one update (slot reused by another actor without a generation). Lost keeps the last known
   position.
3. **Lost actors and capture.** A capture whose range holds an actor shot that is lost does not start; the panel says
   "Pick the actor again for shot N". Playback runs anyway (aiming at the last known position) so the shot can be
   checked. Sequences loaded from a file start with all actor shots lost.
4. **Target changes inside a shot.** `FC_LOOKAT` stays a stepped channel, so the target can still switch inside a
   shot (as Plan 3); an old file with several look-at keys keeps them all. One actor per shot.
5. **Damping's time base.** Damping steps in sequence frames (1/fps per sequence frame advanced) during playback,
   capture and preview, so real-time playback matches the capture; the live freecam (no sequence) steps by the real
   frame time. It is reset at a cut and at playback start.
6. **Markers and damping.** Path markers and ghosts show the damped aim: the shot is simulated from its start at the
   sequence frame rate (cheap: a few thousand steps), recomputed only when the sequence or a target changes; lost
   actors use their last known position. In edit mode with "lock camera to view", the live view is undamped.
7. **Input.** Pick actor and the gizmo work with the cursor free (panels shown). A click that picks or grabs the
   gizmo does not recapture the mouse for flight; Esc leaves pick mode.
8. **Outline.** The picked actor is marked with an overlay ring at its position and a short line to its look height
   (ImGui lines, no renderer change), not a silhouette outline.
9. **Acceptance.** Host tests for the damping step (deterministic, reset), the unproject (against fc_view_proj_gl),
   the lost rule and the JSON round trip including old files; game runs on a profile copy for the RE gates, picking,
   a capture with an actor shot (frames identical across two runs), and a capture with markers on showing none in the
   pictures.

## Left to the builder

- The exact actor-table validity checks and the look height per actor kind (from the RE runs).
- Damping's curve mapping (0..1 to a time constant) and whether the follow runs on the direction or the target point.
- Gizmo sizes and hit tolerances (scaled with the UI scale).
- How the depth texel is copied (a copy command after the G-buffer pass, or reading the bokeh pass's depth input).

## Risks

- The actor table may hold entries that look alive but are not (pooled, freed); reads must be bounds- and
  plausibility-checked so a stale entry only gives a "Lost", never a crash.
- The depth image's format and the camera match must agree (reversed depth, infinite far plane); a wrong unproject
  puts the point at a wrong distance. Host-test the unproject against fc_view_proj_gl.
