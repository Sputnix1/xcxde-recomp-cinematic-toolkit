// Freecam (cinematic/runtime/freecam.c): a cinematic camera that overrides the game camera, for recording footage. The game
// keeps running its own camera; the hooks on the camera controller's set-look-at (main+0xa18618) and the camera update
// (main+0xa17c6c) replace its eye, target, roll and FOV with the freecam's (recomp/freecam.py, cinematic/docs/freecam-re.md), so
// the game culls, streams and renders from the freecam. Threads: the hooks run on the game thread, freecam_tick on
// the present thread; the pose crosses between them under a seqlock.
#pragma once
#include <stdint.h>

// The freecam's pose in its own convention: world Y up, game units, yaw 0 looks along +Z and positive yaw turns toward
// +X, positive pitch looks up, roll in degrees (its sign as the game's roll argument); fov is the vertical field of view
// in degrees. Converted to the game's set-look-at arguments only in freecam_fly.h.
typedef struct { double pos[3]; double yaw, pitch, roll, fov; } FcPose;

int  freecam_on(void);                    // any thread: 1 while the freecam overrides the game camera
void freecam_toggle(void);                // any thread: F3, the panel's button
void freecam_get(FcPose *out);            // any thread: the pose in effect
// The present thread only (flight in freecam_tick, the sequencer and the panel all run there, in order): the pose to
// render from next. One writer keeps the seqlock sound; the hooks read it on the game thread.
void freecam_set(const FcPose *p);
void freecam_game_pose(FcPose *out);      // any thread: the game camera's own pose as last seen by the hook
int  freecam_suspended(void);             // 1 while a cutscene suspends freecam, freeze and speed
int  freecam_hide_hud_now(void);          // any thread: on, not suspended, FREECAM_HIDE_HUD set (xcx_hud.h)
void freecam_test_init(void);             // at start-up, after test_hooks_init: the plan's "freecam" lines
void freecam_set_freeze(int on);
void freecam_set_speed(double scale);     // game speed, clamped to 0.05 .. 2.0
// what the frame hook applies: FC_FREEZE_SCALE frozen (freecam_fly.h), the speed, or 1 when off or suspended
double freecam_frame_step_scale(void);
void freecam_tick(double real_dt);        // present thread, once per presented frame: hotkeys and flight
void freecam_set_fixed_step(double dt);   // capture mode: 0 off, else the game step's fixed seconds
int freecam_frozen(void);                 // F5
double freecam_game_speed(void);          // F6 / F7
double freecam_fly_speed(void);           // the mouse wheel's multiplier of the base flight speed (FREECAM_SPEED)
void freecam_set_fly_speed(double mul);   // present thread
// Time of day (spec section 7), in minutes of the day: the present thread asks, the game thread writes the clock
// (freecam.c, "Time of day"). Present thread unless said.
// The time shown and keyed: the lock's, a set not applied yet, else the clock's; NAN without a clock
double freecam_time_now(void);
double freecam_time_entry(void);          // the time at the freecam's start, put back at its end; NAN unknown
void freecam_time_set(double minutes);    // jumps the clock there; while locked, the lock holds that time instead
int  freecam_time_locked(void);
int  freecam_time_lock(int on);           // on: holds the clock at the time now; 0 when there is no clock to hold
void freecam_time_play(double minutes);   // the sequencer (fc_player.c): the keyed time written each frame, NAN none
double freecam_time_playing(void);        // the last freecam_time_play (fc_capture.c fills its table from it)
// Depth of field (spec section 7): the freecam's own, on the present thread (the panel, the sequencer's keys);
// freecam_tick hands it to the renderer (vk.h vk_bokeh_override) while the freecam is on and no cutscene suspends it.
// focus in metres (where the blur starts), strength 0..1 (fc_math.h fc_dof_look).
typedef struct { int on; double focus, strength; } FcDof;
void freecam_dof_get(FcDof *out);
void freecam_dof_set(const FcDof *d);
// Look-at and orbit (spec section 8), present thread. Look-at keeps the position and turns the camera to the target;
// orbit circles it at a radius (1..200, the wheel) and height (mouse), looking at it. Roll stays the owner's. The
// target: the player (the character they control, a Skell too: its position plus its look height), a point or a picked
// actor. FC_AIM_* are also the values of the sequence's look-at channel (fc_seq.h FC_LOOKAT).
enum { FC_MODE_FREE, FC_MODE_LOOKAT, FC_MODE_ORBIT };
enum { FC_AIM_NONE, FC_AIM_PLAYER, FC_AIM_POINT, FC_AIM_ACTOR };
#define FC_POINT_DIST 10.0   // the default distance of a point picked from the view
// A picked actor (spec "Actors"): its handle (xcx_actors.h, 0 none), the point it was last seen looking at (its feet
// plus its look height), live while it has been seen since it was picked, and the actors' epoch it was picked in
// (freecam_actors_epoch). Once lost (the handle no longer resolves, the epoch changed, or it jumped more than
// FC_ACTOR_JUMP_MAX in one update: fc_math.h fc_actor_lost) it stays lost until picked again, and the aim stays on last.
typedef struct { uint32_t handle; double last[3]; int live; uint32_t epoch; } FcActorRef;
typedef struct {
    int mode, target;            // FC_MODE_*, FC_AIM_PLAYER, FC_AIM_POINT or FC_AIM_ACTOR
    double point[3], point_dist;   // the point, and the distance freecam_aim_pick puts it at
    double radius, height, angle;  // orbit (fc_math.h fc_orbit)
    double damping;              // 0 rigid .. 1 trailing (fc_math.h fc_follow_step), the live freecam's
    FcActorRef actor;            // the actor target (Pick actor in the panel, "freecam pickactor")
} FcAim;
void freecam_aim_get(FcAim *out);
// A new mode or target: orbit starts from where the camera is (no jump); a point target with no point picked yet
// takes the one the camera looks at now.
void freecam_aim_set(const FcAim *a);
void freecam_aim_pick(void);              // the point the camera looks at now, point_dist ahead, becomes the point
// Any thread: the player's position as the game thread last read it (once per frame update), 0 when there is none
// (piloting a Skell: the Skell's); _look also gives the look height above it (xcx_actors.h)
int freecam_player_pos(double out[3]);
int freecam_player_look(double out[3], double *height);
// The characters near the camera, for picking a look-at target (spec "Actors"): handle (xcx_actors.h), position at
// the feet in game units and the look height above it. The game thread publishes them at each frame update while the
// freecam is on, those within FC_ACTOR_RANGE of the camera, nearest first, at most FC_ACTORS_MAX; any thread reads the
// last list (the count) under a seqlock, as freecam_player_pos.
#define FC_ACTORS_MAX 64
#define FC_ACTOR_RANGE 150.0
typedef struct { uint32_t handle; double pos[3]; double height; } FcActor;
int freecam_actors(FcActor *out, int max);
// Any thread: xcx_actors_epoch as the game thread last read it (every frame update, the freecam on or off); a picked
// actor keeps the epoch it was picked in and is lost when this differs.
uint32_t freecam_actors_epoch(void);
// The target's position now: the player's from freecam_player_look plus its height, point, or the actor's feet plus
// its look height (actor, which may be NULL for the other targets). A live actor is looked up (freecam_actor_pos) and
// its last updated; one that no longer resolves, or whose epoch changed, turns lost; a lost one gives its last. 0
// without a target. Present thread.
int freecam_aim_target(int target, const double point[3], FcActorRef *actor, double out[3]);
// Present thread: an actor's feet and look height now. The game thread follows every handle asked for here (and in
// freecam_actor_watch) at each frame update with xcx_actor_get, so a target is found at any distance and its jumps
// are seen update by update. 1 found, 0 lost (it no longer resolves, or it jumped: once lost a handle stays so until
// it is asked for anew after it left the list), -1 not known yet (asked for the first time: the list of characters
// near the camera, freecam_actors, answers meanwhile, else -1).
int freecam_actor_pos(uint32_t handle, double pos[3], double *height);
void freecam_actor_watch(uint32_t handle);   // present thread: keep following this handle (a shot's actor)
// The picked actor in pick mode (the panel's Pick actor): 0 idle, 1 waiting for a click on the game picture (Tab cycles
// the characters near the camera, nearest first; Esc leaves). The panel (ui/freecam_ui.cpp) does the clicking.
void freecam_pick_actor_begin(void);
int freecam_pick_actor_state(void);
void freecam_pick_actor_end(void);
// Present thread: the actor becomes the look-at target of the live freecam (FcAim.actor, target FC_AIM_ACTOR) and,
// when the shot at the playhead looks at an actor, that shot's too (one undo step), so picking again repairs it.
void freecam_pick_actor(const FcActor *a);
// Present thread: the world ray (origin, direction) through the place (ndc_x, ndc_y) of the game picture (-1..1, y up),
// from the camera the shown picture was rendered with (fc_capture.c fc_capture_view, fc_math.h fc_unproject_gl at the
// near plane and beyond), else the freecam's own pose with the picture's aspect; 0 without either.
int freecam_view_ray(double ndc_x, double ndc_y, double aspect, double origin[3], double dir[3]);
// The sequencer (fc_player.c) while it applies the sequence: the look-at key in effect (FC_AIM_*), so the game thread
// turns a camera that looks at the player toward where the player is at that update; read back by fc_capture.c
void freecam_lookat_play(int target);
int freecam_lookat_playing(void);
