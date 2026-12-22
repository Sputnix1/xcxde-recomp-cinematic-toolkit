// Freecam sequences (fc_seq.c): shots, each one camera with its own F-curves (fc_curve.h) on its own frames, a cuts
// track that places shots on the sequence's timeline (after Unreal's Sequencer), the time of day and markers, which
// belong to the sequence so a cut never makes the clock jump. Pure: no game, no UI (cinematic/tests/freecam_seq_check.c).
#pragma once
#include <stdint.h>

#include "fc_curve.h"
#include "freecam.h"

// Per-shot channels. Rotation is a quaternion of yaw and pitch (four curves, normalised after evaluation, as Blender
// does for quaternion rotation); roll is its own channel. FC_LOOKAT holds an FC_AIM_* value (0 none, 1 the player,
// 2 a point, 3 an actor; constant). FC_DAMP is the look-at damping (0 off) and FC_PT_X..Z the look-at point, keyable.
enum { FC_LOC_X, FC_LOC_Y, FC_LOC_Z, FC_ROT_W, FC_ROT_X, FC_ROT_Y, FC_ROT_Z, FC_ROLL, FC_FOV,
       FC_FOCUS, FC_DOF, FC_LOOKAT, FC_DAMP, FC_PT_X, FC_PT_Y, FC_PT_Z, FC_SHOT_CH };
enum { FC_G_LOC = 1, FC_G_ROT = 2, FC_G_ROLL = 4, FC_G_LENS = 8, FC_G_DOF = 16, FC_G_LOOKAT = 32,
       FC_G_DAMP = 64, FC_G_POINT = 128,
       FC_G_POSE = FC_G_LOC | FC_G_ROT | FC_G_ROLL | FC_G_LENS };

#define FC_NAME_MAX 64
// look_point is the point target where FC_PT_* has no keys. actor is the handle of the actor target (0 none) and
// actor_last its last known position; both are saved. actor_live and actor_epoch are runtime only (0 after a load,
// so a loaded reference counts as lost until the actor is picked again): actor_live is 1 while the handle was seen
// alive, actor_epoch the actors' epoch (freecam_actors_epoch) it was seen in.
typedef struct {
    char name[FC_NAME_MAX]; FcCurve ch[FC_SHOT_CH]; double look_point[3];
    uint32_t actor; double actor_last[3]; int actor_live; uint32_t actor_epoch;
} FcShot;
// [start, end) on the timeline; shot frame = offset + (f - start); a name of its own, or "" (it shows its shot's)
typedef struct { int start, end, shot, offset; char name[FC_NAME_MAX]; } FcCut;
typedef struct { int frame; char name[FC_NAME_MAX]; } FcMarker;
typedef struct {
    int fps, start, end;                 // the timeline: frames [start, end) at fps
    FcShot *shots; int nshots;
    FcCut *cuts; int ncuts;              // sorted by start, never overlapping
    FcCurve time;                        // game minutes since midnight, unwrapped (fc_time_wrap on use)
    FcMarker *markers; int nmarkers;
} FcSeq;
typedef struct {
    FcPose pose;              // the channels in `groups`; the others are 0 (fov 40)
    double focus, dof, time_min, shot_frame;
    double damping, point[3]; // the look-at damping (0 without keys), the point target (from FC_PT_*, else look_point)
    int has_time, lookat, shot;   // shot -1: a gap between cuts
    unsigned groups;          // FC_G_* with keys in the evaluated shot: the player applies only those
} FcEval;

void fc_seq_new(FcSeq *s, int fps, int start, int end);   // one shot "Shot 1", one cut covering [start, end)
void fc_seq_free(FcSeq *s);
int fc_seq_add_shot(FcSeq *s, const char *name);           // its index
int fc_seq_dup_shot(FcSeq *s, int i);                      // a deep copy named "<name> copy"; its index, -1 bad i
void fc_seq_delete_shot(FcSeq *s, int i);                  // with its cuts; later shots move down; the last one stays
void fc_seq_touch(FcSeq *s);                               // after key edits: handles recalculated
void fc_shot_key(FcShot *sh, int frame, const FcPose *p, unsigned groups);
unsigned fc_group_channels(unsigned groups);               // FC_G_* to a mask of channels (bit FC_LOC_X ...)
// The keys of the groups' channels on frame (NAN: every frame); returns how many went.
int fc_shot_delete_keys(FcShot *sh, unsigned groups, double frame);
void fc_shot_eval(const FcShot *sh, double frame, FcEval *out);
// fc_shot_eval keeping the arc-length table of the last constant-speed location segment it went through (fc_seq.c
// loc_frame: FC_ARC_SAMPLES location samples per evaluation otherwise), for a caller that evaluates many frames of a
// shot whose keys stay the same (fc_player.c path_pose). The table belongs to the keys it was built from: seg = -1
// before the first call and whenever the shot's location keys may have changed. builds counts the tables made.
#define FC_ARC_SAMPLES 256
typedef struct { int seg; unsigned builds; double len[FC_ARC_SAMPLES + 1]; } FcArc;
void fc_shot_eval_arc(const FcShot *sh, double frame, FcEval *out, FcArc *arc);
// The look-at channels only (FC_G_LOOKAT, FC_G_DAMP, FC_G_POINT): lookat, damping and point as fc_shot_eval gives
// them, the pose left as with no keys. The path markers' damping simulation (fc_player.c path_pose) needs no more,
// and a constant-speed location (fc_seq.c loc_frame, an arc-length table per call) would cost it far more.
void fc_shot_eval_aim(const FcShot *sh, double frame, FcEval *out);
int fc_shot_has_actor(const FcShot *sh);                   // 1 when a look-at key of the shot says FC_AIM_ACTOR
int fc_seq_cut_at(const FcSeq *s, double frame);           // the cut playing at frame, -1 none
void fc_seq_eval(const FcSeq *s, double frame, FcEval *out);
int fc_seq_cut_set(FcSeq *s, int i, int start, int end);   // clamped to >= 1 frame and between its neighbours; 1 ok
int fc_seq_add_cut(FcSeq *s, FcCut cut);                   // in start order; -1 when it overlaps another or is empty
void fc_seq_delete_cut(FcSeq *s, int i);
// Cut i moved by frames, its length kept, stopped by its neighbours and the range; returns the move made.
int fc_seq_cut_move(FcSeq *s, int i, int frames);
// Cut i's start (right = 0) or end set to frame, stopped by its neighbours and the range, never empty. A later start
// keeps the shot frames under the rest of the clip where they were (its offset follows).
void fc_seq_cut_trim(FcSeq *s, int i, int right, int frame);
// Ctrl+B at frame (whole frames) for shot: inside a cut, the cut is split there and its second part shows the shot
// (the same shot plays on seamlessly; another one from its own frame `frame`); on a cut's first frame, that cut shows
// the shot; in a gap, a new cut up to the next one (or the range's end). Returns the cut starting at frame, -1 none.
int fc_seq_blade(FcSeq *s, double frame, int shot);
// A new range [start, end): a cut that covered the whole old range covers the new one; the others are trimmed to it
// (a trimmed start keeps its shot frames) and dropped when nothing is left of them.
void fc_seq_set_range(FcSeq *s, int start, int end);
void fc_seq_add_marker(FcSeq *s, int frame, const char *name);   // in frame order; on a marked frame: renamed
void fc_seq_delete_marker(FcSeq *s, int i);
double fc_time_wrap(double minutes);                       // into [0, 1440)
void fc_quat_from_yp(double yaw, double pitch, double q[4]);   // w, x, y, z; the freecam's yaw and pitch (freecam.h)
void fc_quat_to_yp(const double q[4], double *yaw, double *pitch);
