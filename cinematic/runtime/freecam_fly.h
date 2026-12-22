// Freecam arithmetic without game memory (cinematic/runtime/freecam.c uses it; cinematic/tests/freecam_fly_check.c runs it on made-up
// input): the pose <-> the arguments of the game's set-look-at (main+0xa18618: eye, target, roll in radians), and pose
// validation. A bad value written into the game camera can lose the GPU device (cinematic/docs/freecam-re.md), so every pose is
// checked before it reaches the game.
#pragma once
#include <math.h>
#include <stdint.h>

#include "freecam.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FC_DEG (M_PI / 180.0)
#define FC_FOV_MIN 5.0
#define FC_FOV_MAX 120.0
#define FC_PITCH_MAX 89.0
#define FC_POS_MAX 1.0e6   // game units; the maps span a few tens of thousands
// How far ahead of the eye the freecam puts the look-at target. The game keeps both as floats, which at map
// coordinates near 10^4 are good to about 1e-3; 100 units keeps the aim within a few thousandths of a degree.
#define FC_TARGET_DIST 100.0

// a - b wrapped into (-180, 180]
static inline double fc_angle_diff(double a, double b) {
    double d = fmod(a - b, 360.0);
    if (d <= -180) d += 360;
    if (d > 180) d -= 360;
    return d;
}

static inline int fc_pose_valid(const FcPose *p) {
    for (int i = 0; i < 3; i++)
        if (!isfinite(p->pos[i]) || fabs(p->pos[i]) > FC_POS_MAX) return 0;
    if (!isfinite(p->yaw) || !isfinite(p->pitch) || !isfinite(p->roll) || !isfinite(p->fov)) return 0;
    return fabs(p->pitch) <= 90 && p->fov >= FC_FOV_MIN && p->fov <= FC_FOV_MAX;
}

// Yaw and roll into (-180, 180], pitch to +-FC_PITCH_MAX (straight up or down has no yaw), FOV into its range.
static inline void fc_pose_sanitize(FcPose *p) {
    p->yaw = fc_angle_diff(p->yaw, 0);
    p->roll = fc_angle_diff(p->roll, 0);
    p->pitch = p->pitch > FC_PITCH_MAX ? FC_PITCH_MAX : p->pitch < -FC_PITCH_MAX ? -FC_PITCH_MAX : p->pitch;
    p->fov = p->fov > FC_FOV_MAX ? FC_FOV_MAX : p->fov < FC_FOV_MIN ? FC_FOV_MIN : p->fov;
}

// The unit forward vector of yaw and pitch (degrees).
static inline void fc_forward(double yaw, double pitch, double f[3]) {
    double cp = cos(pitch * FC_DEG);
    f[0] = sin(yaw * FC_DEG) * cp;
    f[1] = sin(pitch * FC_DEG);
    f[2] = cos(yaw * FC_DEG) * cp;
}

// ---- flight (freecam.c freecam_tick; spec section 2): Blender fly-mode keys, mouse look, smoothed movement.
typedef struct {
    int fwd, back, left, right, up, down, fast, slow;   // W S A D E Q, Shift x4, Alt x0.25
    int roll_l, roll_r, roll_reset, fov_in, fov_out;     // Z C R, + -
    double look_dx, look_dy, wheel;                      // mouse counts (dy down positive, as SDL), wheel notches
} FcFlyInput;
typedef struct { double speed, sens, accel; } FcFlyCfg;   // units/s, mouse sensitivity, 1/s toward the target velocity
typedef struct { double vel[3]; double speed_mul; } FcFly;
#define FC_FLY_INIT {{0, 0, 0}, 1}

#define FC_LOOK_DEG_PER_COUNT 0.1   // at sensitivity 1
#define FC_ROLL_DEG_PER_S 45.0
#define FC_FOV_DEG_PER_S 30.0
#define FC_WHEEL_STEP 1.25
#define FC_SPEED_MUL_MIN 0.01
#define FC_SPEED_MUL_MAX 100.0

// One flight step of dt seconds (real time, so freeze and game speed do not slow the camera). Forward and back follow
// the view, pitch included; strafing stays level; up and down are world Y. The velocity eases toward the keys' target
// with rate accel, so the camera starts and stops smoothly and stops when the input goes to zero (focus lost).
static inline void fc_fly_step(FcPose *p, FcFly *s, const FcFlyInput *in, double dt, const FcFlyCfg *cfg) {
    s->speed_mul *= pow(FC_WHEEL_STEP, in->wheel);
    s->speed_mul = s->speed_mul < FC_SPEED_MUL_MIN ? FC_SPEED_MUL_MIN
                 : s->speed_mul > FC_SPEED_MUL_MAX ? FC_SPEED_MUL_MAX : s->speed_mul;
    double k = FC_LOOK_DEG_PER_COUNT * cfg->sens;
    p->yaw -= in->look_dx * k;     // positive yaw turns left (toward +X when facing +Z), so mouse right lowers it
    p->pitch -= in->look_dy * k;   // SDL's dy grows downward
    if (p->pitch > FC_PITCH_MAX) p->pitch = FC_PITCH_MAX;
    if (p->pitch < -FC_PITCH_MAX) p->pitch = -FC_PITCH_MAX;
    p->roll = in->roll_reset ? 0 : p->roll + (in->roll_r - in->roll_l) * FC_ROLL_DEG_PER_S * dt;
    p->fov += (in->fov_out - in->fov_in) * FC_FOV_DEG_PER_S * dt;
    double f[3], r[3];
    fc_forward(p->yaw, p->pitch, f);
    fc_forward(p->yaw - 90, 0, r);   // the camera's right
    double d[3];
    for (int i = 0; i < 3; i++) d[i] = (in->fwd - in->back) * f[i] + (in->right - in->left) * r[i];
    d[1] += in->up - in->down;
    double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    double v = cfg->speed * s->speed_mul * (in->fast ? 4 : 1) * (in->slow ? 0.25 : 1) / (len > 1 ? len : 1);
    double a = 1 - exp(-cfg->accel * dt);
    for (int i = 0; i < 3; i++) {
        s->vel[i] += (d[i] * v - s->vel[i]) * a;
        p->pos[i] += s->vel[i] * dt;
    }
    fc_pose_sanitize(p);
}

// A request to turn on (made at want_ns) has waited longer than wait_ns at now. Signed: the frame's clock reading may
// be taken before the request's own, and an unsigned difference would wrap and expire it at once.
static inline int fc_want_expired(uint64_t now, uint64_t want_ns, uint64_t wait_ns) {
    return (int64_t)(now - want_ns) > (int64_t)wait_ns;
}

// Whether the freecam has the keyboard and mouse: while it flies, not while a cutscene suspends it (the game then needs
// them for dialogue and skipping, and flying would move the hidden pose).
static inline int fc_keyboard_owned(int on, int suspended) { return on && !suspended; }

// Whether this poll's keyboard and mouse go to the game (runtime/input.c poll_merged). Never while the freecam flies;
// after it turns off, not until no key is down, so a key still held from flying (W) does not move the player.
// *latched is the caller's memory, 0 at the start.
static inline int fc_kb_gate(int *latched, int freecam_on, int any_key_down) {
    if (freecam_on) return *latched = 1, 0;
    if (*latched && any_key_down) return 0;
    *latched = 0;
    return 1;
}

// ---- game time (freecam.c rt_freecam_frame): the factor the frame update's step (its s0) is multiplied by.
#define FC_SPEED_MIN 0.05
#define FC_SPEED_MAX 2.0

// Frozen, the step is this small but never 0: the game itself never updates the field with a step of 0 while its own
// pause flag is clear (main+0x1f4920, CfObjManager's post update, takes its other path at a step <= 0 while
// main+0xeb51c, which tests the pause flag and not the step, still runs every object's main update), and that mix
// crashed a weapon-attachment component (main+0x1c6e60 read a state index of 0xdcdcdcdc; cinematic/docs/freecam-re.md, "Frame
// step"). At 1e-3 the game takes the same paths as at speed 0.05 and moves a second of game time in about 17 real
// minutes, which looks frozen. The time of day does not follow the step: freeze holds it (freecam.c time_of_day).
#define FC_FREEZE_SCALE 1e-3

// 1 when the freecam is off or a cutscene suspends it (the game's own step: event scripts count on it);
// FC_FREEZE_SCALE frozen; in capture mode (fixed_dt > 0) fixed_dt / game_dt, so the game advances exactly fixed_dt
// whatever the frame took; else the game speed, clamped.
static inline double fc_step_scale(int on, int suspended, int freeze, double speed, double fixed_dt, double game_dt) {
    if (!on || suspended) return 1;
    if (freeze) return FC_FREEZE_SCALE;
    if (fixed_dt > 0 && game_dt > 0) return fixed_dt / game_dt;
    return speed < FC_SPEED_MIN ? FC_SPEED_MIN : speed > FC_SPEED_MAX ? FC_SPEED_MAX : speed;
}

// F6 / F7: the next game speed step down (dir < 0) or up from speed.
static inline double fc_speed_step(double speed, int dir) {
    static const double steps[] = {0.05, 0.1, 0.25, 0.5, 1, 2};
    const int n = (int)(sizeof steps / sizeof steps[0]);
    if (dir > 0) {
        for (int i = 0; i < n; i++)
            if (steps[i] > speed + 1e-9) return steps[i];
        return steps[n - 1];
    }
    for (int i = n - 1; i >= 0; i--)
        if (steps[i] < speed - 1e-9) return steps[i];
    return steps[0];
}

// The set-look-at arguments for a pose: the eye, a target dist units ahead, the roll in radians.
static inline void fc_pose_to_lookat(const FcPose *p, double dist, float eye[3], float tgt[3], float *roll_rad) {
    double f[3];
    fc_forward(p->yaw, p->pitch, f);
    for (int i = 0; i < 3; i++) eye[i] = (float)p->pos[i], tgt[i] = (float)(p->pos[i] + f[i] * dist);
    *roll_rad = (float)(p->roll * FC_DEG);
}

// The pose of set-look-at arguments (the game camera's own, when the freecam turns on).
static inline void fc_lookat_to_pose(const float eye[3], const float tgt[3], float roll_rad, double fov, FcPose *out) {
    double d[3] = {(double)tgt[0] - eye[0], (double)tgt[1] - eye[1], (double)tgt[2] - eye[2]};
    for (int i = 0; i < 3; i++) out->pos[i] = eye[i];
    out->yaw = atan2(d[0], d[2]) / FC_DEG;
    out->pitch = atan2(d[1], sqrt(d[0] * d[0] + d[2] * d[2])) / FC_DEG;
    out->roll = roll_rad / FC_DEG;
    out->fov = fov;
}
