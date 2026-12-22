// The freecam sequencer's player (fc_player.c): the playhead, playback, lock camera to view, inserting keys and
// auto-key, on the open document (fc_doc.h). Present thread: freecam.c freecam_tick calls fc_player_tick before flying.
#pragma once
#include "fc_seq.h"
#include "freecam.h"

typedef struct {
    double frame;            // the playhead, on the sequence's timeline
    int playing, dir;        // dir +1 forward, -1 backward
    int loop;                // playback wraps within [start, end); else it stops at the end
    int autokey;             // changing the camera inserts or replaces keys at the playhead
    int lock_view;           // the freecam is the sequence camera at the playhead (applied when the playhead moves)
    int view_from_freecam;   // playback leaves the view alone (the playing camera is a ghost, Plan 3)
    int capture;             // capture mode: each tick plays exactly one frame, whatever the real time, and playback
                             // stops on the range's last frame (fc_capture.c builds its poses this way)
    int edit_shot;           // Shot only: the selected shot alone on its own frames (else the sequence with its cuts)
    int sel_shot;            // the edited shot: the one of the clip under the playhead (it follows the playhead),
                             // else the one picked in the Shots list or on the cuts track
} FcPlayer;

FcPlayer *fc_player(void);
void fc_player_tick(double real_dt);   // advances playback; puts the sequence camera on the freecam when it should
void fc_player_goto(double frame);     // within the sequence's range
void fc_player_jump_key(int dir);      // to the next (+1) or previous (-1) key of the edited shot
void fc_player_insert(unsigned groups);        // I: keys the freecam's pose at the playhead
void fc_player_delete_at_playhead(void);       // Alt+I: every key there
// I over a panel field: its group's keys at the playhead (Alt+I), or on every frame (Shift+Alt+I); one undo step
void fc_player_delete_groups(unsigned groups, int every_frame);
void fc_player_pose_changed(const FcPose *p);  // from flight: auto-key, one undo step per continuous change
// The live look-at point (FcAim.point) was moved: a gizmo drag let go, or a Point X/Y/Z field edited. With auto-key on
// and nothing playing, the point's keys (FC_G_POINT) at the playhead take it, one undo step (fc_player_insert).
void fc_player_point_changed(void);
// The time of day is the sequence's own curve (FcSeq.time, on the sequence's frames), not a shot's group: the panel's
// time field reports this as its hover (freecam_ui_key_hover), a bit no FC_G_* group uses, and freecam.c
// sequencer_keys sends I and Alt+I over it to these two, each one undo step.
#define FC_KEY_TIME 0x80000000u
void fc_player_key_time(void);                // I: the time now (freecam_time_now) keyed at the playhead
void fc_player_delete_time(int every_frame);  // Alt+I: its key at the playhead; Shift+Alt+I: all of them
// The shot keys go into and the frame of it under the playhead: in Shot only the selected shot on its own frames; else
// the clip's shot playing there; in a gap the selected shot through its nearest clip (its own frames without clips).
FcShot *fc_player_target(double *shot_frame);
int fc_player_playing(void);           // playing and driving the view (flight waits)
// The pose an evaluation of shot e->shot gives as playback and lock camera to view put it on the freecam: channels the
// shot does not key are the freecam's own, and a look-at key's orientation is computed toward its target now. 0 in a
// gap or when the shot has no keys. (The ghosts of a shot's keys, ui/freecam_ghosts.cpp, evaluate with fc_shot_eval.)
int fc_player_pose(const FcEval *e, FcPose *out);
int fc_player_eval(FcEval *e, FcPose *out);   // the sequence camera at the playhead: evaluated, then as fc_player_pose
// The look-at the last playback or capture frame put on the view, which fc_capture.c copies into its table for the
// game thread: target FC_AIM_*, its position then (an actor's: its last known look point), the actor's handle while it
// is live (else 0) and the actors' epoch it was picked in, the damping in effect (0 when not playing: lock camera to view is undamped),
// and reset when the damped aim started again on the target there (playback starting, another cut or shot, a jump
// back). Damping (fc_math.h fc_follow_step) steps by the sequence frames the playhead advanced over the fps, so real
// time playback, preview and capture agree.
typedef struct { int target; double point[3]; uint32_t handle, epoch; double damping; int reset; } FcPlayAim;
void fc_player_aim(FcPlayAim *out);
// The shot (from 1) a capture of the sequence would play (its clips, or in Shot only the selected shot) whose look-at
// keys name an actor that is lost or was not picked in this play session (a loaded file's); 0 when there is none.
int fc_player_lost_shot(void);
// The pose of the damped playback at a frame of the sequence, for the path markers (ui/freecam_ghosts.cpp): the frame's
// cut simulated from its first frame with playback's follow and steps (1/fps per frame; lost actors at actor_last), so
// the orientation is the aim playback and capture give there; the channels the shot does not key are the freecam's as
// it was when the run's keys last changed (as fc_player_pose puts them over the live camera, but held so the cache
// stays valid). Cached per cut and started again only when the shot's keys, the fps or an actor's or the player's place
// change (a moved target restarts the aim only, not the poses). Writes no live state and no document field. 0 in a gap or
// where the shot has no location. fc_player_path_aim_shot: the same for a shot on its own frames over the sequence's
// range (Shot only).
// Between fc_player_path_batch(budget > 0) and (0) a run is checked for changes at its first use only (the markers of
// one picture ask for many frames of the same runs while the document and the actors stand still), and at most
// `budget` simulation frames are evaluated in all: a call that would need more returns -1 and the simulation goes on
// from where it stopped in the next batch. Outside a batch every call checks and nothing is limited.
void fc_player_path_batch(int budget);
// 1 with the pose, 0 none (a gap, no location keys), -1 not simulated yet (budget).
int fc_player_path_aim(const FcSeq *s, double frame, FcPose *out);
int fc_player_path_aim_shot(const FcSeq *s, int shot, double frame, FcPose *out);
// The damped aim for a key ghost of shot `shot` at its frame shot_frame (ui/freecam_ghosts.cpp; the design's call 6,
// "path markers and ghosts show the damped aim"): in Shot only (edit_shot) the shot on its own frames
// (fc_player_path_aim_shot); else the first cut in time order that shows that frame of the shot (fc_player_path_aim
// there); else, no cut showing it, the shot on its own frames. 0 for a shot without damping (no FC_DAMP key above 0),
// whose ghost aims straight at the target (fc_player_pose); otherwise as fc_player_path_aim.
int fc_player_path_aim_key(const FcSeq *s, int shot, int edit_shot, double shot_frame, FcPose *out);
// Simulation frames evaluated so far, and marker poses (the location, rotation and the rest, fc_shot_eval) evaluated
// so far (tests and timing).
unsigned long fc_player_path_evals(void);
unsigned long fc_player_path_pose_evals(void);
// 0 while the sequence drives the view: playing, or lock camera to view on a playhead shot with pose keys (FC_G_POSE;
// as apply() evaluates it, a gap has none). freecam.c fly_aimed then does not turn the camera toward the live aim's
// target (a look-at mode lock camera to view adopted from another shot would turn a shot that keys its own rotation,
// and auto-key would key that turn into it); 1 otherwise.
int fc_player_live_aim(void);
