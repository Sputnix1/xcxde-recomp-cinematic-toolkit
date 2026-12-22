// Freecam arithmetic without game memory, which cinematic/tests/freecam_fly_check.c runs on made-up values: the game clock
// (cinematic/runtime/xcx_clock.c writes what these give), look-at, orbit and depth of field (cinematic/runtime/freecam.c,
// runtime/vk_bokeh.c), and the projection of the path preview and camera ghosts (cinematic/ui/freecam_ghosts.cpp).
//
// The clock: the clock (2.0.0) keeps the game time packed in a u32 (the
// layout runtime/day_length.h documents): minute in bits 6-11, hour in bits 12-16, a day count from bit 17, and bits
// 0-5 as the game has them. Its float, hour * 1800 + minute * 30, is the time of day the light follows.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "freecam_fly.h"

#define FC_CLOCK_HM_MASK (0x7FFu << 6)   // the minute and hour bits

static inline double fc_clock_wrap(double minutes) {   // into [0, 1440); NAN stays NAN
    double w = fmod(minutes, 1440.0);
    if (w < 0) w += 1440.0;
    return w < 1440.0 ? w : nextafter(1440.0, 0);   // a tiny negative rounds up to 1440 when added: just under it
}

// The packed time `old` set to the minute of the day `minutes` falls in (wrapped into the day, so a sequence's
// unwrapped minutes work): only the minute and hour bits change. Neither the day count nor bits 0-5 are touched, so
// passing midnight does not start a new day, and the value saved before any of these writes undoes them all when
// written back. NAN or infinite: old unchanged.
static inline uint32_t fc_clock_pack(uint32_t old, double minutes) {
    if (!isfinite(minutes)) return old;
    uint32_t m = (uint32_t)floor(fc_clock_wrap(minutes));
    if (m > 1439) m = 1439;
    return (old & ~FC_CLOCK_HM_MASK) | (m / 60) << 12 | (m % 60) << 6;
}

static inline double fc_clock_minutes(uint32_t packed) {   // the minute of the day, 0 to 1439
    return (double)(((packed >> 12) & 31) * 60 + ((packed >> 6) & 63));
}

// The clock's float for a time of day in minutes, the part of a minute included so the light moves smoothly.
static inline double fc_clock_float(double minutes) { return fc_clock_wrap(minutes) * 30.0; }

// For keying the time of day on the sequence's unwrapped curve: the value of `minutes` (a time of day) plus whole
// days that is nearest `ref`, the curve's value there, so 01:00 keyed after 23:00 runs on into the next day instead of
// back through the whole day.
static inline double fc_time_near(double minutes, double ref) {
    return minutes + 1440.0 * round((ref - minutes) / 1440.0);
}

// The clock's time at the freecam's entry (freecam.c time_of_day), kept to write back when it turns off. step runs
// once per frame update: on, the freecam is on; readable, the clock could be read (packed is its time); load, a number
// that changes when a save loads (romfs_mods_world_loads plus rt_load_menu_loads). The freecam writes the clock only
// while have is set, and sets wrote when it does.
typedef struct { int have, wrote, session, stale; uint32_t saved, load; } FcClockEntry;
enum { FC_ENTRY_NONE, FC_ENTRY_TAKEN, FC_ENTRY_RESTORE, FC_ENTRY_DROPPED, FC_ENTRY_STALE };
// While on: taken on the first readable update; dropped while the clock can't be read, and taken again after. A save
// loaded while on (load changed since the freecam turned on) drops it for the rest of this freecam session (STALE):
// the new save's time arrives at some point during its load, which nothing here can see while the freecam writes the
// clock each frame, so the clock is left to the game until the freecam turns on again. Off: the entry is to be
// written back (RESTORE, e->saved) only when the freecam wrote the clock, the clock reads and no save loaded since;
// else it is dropped, never written into another save (with its day count and low bits).
static inline int fc_clock_entry_step(FcClockEntry *e, int on, int readable, uint32_t packed, uint32_t load) {
    if (!on) {
        int r = !e->have ? FC_ENTRY_NONE
                : readable && e->wrote && e->load == load ? FC_ENTRY_RESTORE : FC_ENTRY_DROPPED;
        uint32_t saved = e->saved;
        *e = (FcClockEntry){0};
        e->saved = saved;   // for the caller's write
        return r;
    }
    if (!e->session) e->session = 1, e->load = load;
    if (load != e->load) {
        e->load = load, e->stale = 1, e->have = e->wrote = 0;
        return FC_ENTRY_STALE;
    }
    if (e->stale) return FC_ENTRY_NONE;
    if (!readable) {
        int had = e->have;
        e->have = e->wrote = 0;
        return had ? FC_ENTRY_DROPPED : FC_ENTRY_NONE;
    }
    if (e->have) return FC_ENTRY_NONE;
    e->have = 1, e->wrote = 0, e->saved = packed;
    return FC_ENTRY_TAKEN;
}

// The fixed time the freecam writes to the clock this update, NAN for none (freecam.c time_of_day). Of capture (this
// update's keyed time in a smooth capture), play (the sequence's keyed time while it plays), lock and set (a set asked
// for, NAN none), the first that is a time wins; play, lock and set wait while suspended (a cutscene's clock is the
// game's).
static inline double fc_clock_pick(double capture, int suspended, double play, double lock, double set) {
    if (isfinite(capture)) return capture;
    if (suspended) return NAN;
    return isfinite(play) ? play : isfinite(lock) ? lock : set;
}

// Whether the freecam drives the clock this update (fc_clock_drive), rather than leaving it to the game: a fixed time
// to write, freeze, a game speed other than 1, or a smooth capture's fixed step (whose game time is not real time).
static inline int fc_clock_drives(double fixed, int frozen, double speed, int capture_step) {
    return isfinite(fixed) || frozen || capture_step || fabs(speed - 1) > 1e-9;
}

// The freecam driving the clock (freecam.c time_of_day, xcx_clock.c xcx_clock_drive). The game's clock update
// (main+0x1e7640) runs inside the frame update, right after the freecam's frame hook, on the same thread
// (cinematic/docs/freecam-re.md, "Clock"). Each update the freecam writes the packed time and the float and holds the stamp the
// update counts real seconds from, so that update adds no minute: it only moves the float on by the real milliseconds
// since its last run (a game minute per real second, its own rate). Holding is what makes a lock exact: written back
// after the game's update had added its minute once a second, 18:59 showed 19:00 (and the night) for a frame each
// second.
//
// The freecam keeps its own time of day (model). Each update it reads how far the game's update moved the float since
// the last write (adv, minutes) and moves model on by adv * rate (rate: the game speed times Day length's speed, 0
// frozen), or by step when that is a number (a smooth capture: its fixed step's worth of game minutes), or sets it to
// fixed when that is a number (capture's keyed time, the sequence's, the lock's, a set). A packed time that differs
// from the one written (the game's own time change, a cutscene's) is followed: model starts again from the clock.
// Passing midnight while running adds a day to the day count as the game's own minute would; a fixed time keeps the
// day count (fc_clock_pack), so a sequence's unwrapped minutes do not start new days.
//
// The float written is model less (1 - rate) times the last update's adv, so after the game's update adds about the
// same adv again it shows model moved on at rate (frozen or fixed: model itself); kept within model's minute, and for
// rate < 1 two adv short of its end, so a slightly longer frame does not take the light into the next minute. A fixed
// time is held at most FC_CLOCK_FIXED_MAX into its minute (18:59.95, as a lock taken at 18:59 and a bit stores, holds
// at 18:59.75): the game adds a minute per real second to the float, so a frame up to a quarter second longer than
// the one before still leaves it in its minute; a longer one shows it past the minute for that frame only (the packed
// time, and with it the period, stays), and the frame after it, written a long advance short, at the minute's start.
#define FC_CLOCK_FIXED_MAX 0.75
typedef struct {
    int have;         // 0: the next update starts from the clock
    uint32_t packed;  // the packed time written last update
    double wrote;     // the float written last update, in minutes of the day
    double model;     // the freecam's time of day, [0, 1440)
    double adv;       // the game's own advance over the last update, in minutes
} FcClockDrive;

static inline void fc_clock_drive(FcClockDrive *d, uint32_t packed, double now, double fixed, double rate, double step,
                                  uint32_t *out_packed, double *out_float) {
    double adv = 0;
    if (d->have && packed == d->packed && isfinite(now)) {
        adv = now - d->wrote;
        if (!(adv >= 0 && adv <= 2)) adv = 0;   // a stall, or a float the game set some other way: no jump
    } else {
        d->model = isfinite(now) ? fc_clock_wrap(now) : fc_clock_minutes(packed);
    }
    d->adv = adv;
    double k = rate > 0 && isfinite(rate) ? rate : 0;
    uint32_t day = 0;
    if (isfinite(fixed)) {
        d->model = fc_clock_wrap(fixed), k = 0;
        double m0 = floor(d->model);
        if (d->model > m0 + FC_CLOCK_FIXED_MAX) d->model = m0 + FC_CLOCK_FIXED_MAX;
    } else {
        if (isfinite(step)) d->model += step > 0 ? step : 0, k = 0;
        else d->model += adv * k;
        if (d->model >= 1440) day = (uint32_t)(d->model / 1440), d->model = fc_clock_wrap(d->model);
    }
    uint32_t p = fc_clock_pack(packed, d->model);
    if (day) {
        uint32_t dc = (p >> 17) + day;
        p = (p & 0x1FFFFu) | (dc < 0x7FFF ? dc : 0x7FFF) << 17;
    }
    double lo = floor(d->model), f = d->model - (1 - k) * adv;
    double hi = k < 1 ? lo + 1 - 2 * adv : lo + 1 - 1e-6;
    f = f > hi ? hi : f;
    f = f < lo ? lo : f;
    d->have = 1, d->packed = p, d->wrote = f;
    *out_packed = p, *out_float = f;
}

// ---- look-at and orbit (spec section 8), in the freecam's convention (freecam.h)

// The yaw and pitch that look from `from` at `to`. Straight up or down (no horizontal direction) the yaw is kept and
// the pitch is +-FC_PITCH_MAX; at the camera's own position, or with a target that is not a number, both are kept. The
// pitch never leaves +-FC_PITCH_MAX, where the game's look-at has no up direction to roll about.
static inline void fc_look_at(const double from[3], const double to[3], double *yaw, double *pitch) {
    double d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    double h = sqrt(d[0] * d[0] + d[2] * d[2]), len = sqrt(h * h + d[1] * d[1]);
    if (!isfinite(len) || len < 1e-9) return;
    double p = atan2(d[1], h) / FC_DEG;
    if (h > len * 1e-9) *yaw = atan2(d[0], d[2]) / FC_DEG;
    *pitch = p > FC_PITCH_MAX ? FC_PITCH_MAX : p < -FC_PITCH_MAX ? -FC_PITCH_MAX : p;
}

#define FC_ORBIT_MIN 1.0
#define FC_ORBIT_MAX 200.0
#define FC_ORBIT_DEFAULT 10.0

// The orbit's camera: `radius` from the target across the ground at the angle `yaw` (0 on the target's +Z side, 90
// on its +X side), `height` above it, looking at it. Only the position, yaw and pitch are set: roll and FOV stay.
static inline void fc_orbit(const double target[3], double radius, double height, double yaw, FcPose *out) {
    out->pos[0] = target[0] + radius * sin(yaw * FC_DEG);
    out->pos[1] = target[1] + height;
    out->pos[2] = target[2] + radius * cos(yaw * FC_DEG);
    fc_look_at(out->pos, target, &out->yaw, &out->pitch);
}

// The orbit that puts the camera where it is now (the radius not clamped), so turning orbit on does not move it.
static inline void fc_orbit_from(const double target[3], const double pos[3], double *radius, double *height,
                                 double *yaw) {
    double dx = pos[0] - target[0], dz = pos[2] - target[2];
    *radius = sqrt(dx * dx + dz * dz);
    *height = pos[1] - target[1];
    *yaw = *radius > 0 ? atan2(dx, dz) / FC_DEG : 0;
}

// The orbit's radius after `wheel` notches (forward, positive, comes closer), within FC_ORBIT_MIN..FC_ORBIT_MAX;
// FC_ORBIT_DEFAULT when radius is not a number.
static inline double fc_orbit_radius(double radius, double wheel) {
    double r = isfinite(radius) ? radius * pow(FC_WHEEL_STEP, -wheel) : FC_ORBIT_DEFAULT;
    return r < FC_ORBIT_MIN ? FC_ORBIT_MIN : r > FC_ORBIT_MAX ? FC_ORBIT_MAX : r;
}

// ---- damping and actor targets (look-at design, "Damping" and "Actors")

// Damping: the point the aim looks at follows the target with a lag instead of sitting on it, as a critically damped
// spring (the design's "Damping"): from rest it eases into the target's motion (the aim's speed has no jump when the
// target starts moving) and it closes on a target without ever passing it. tau = damping * FC_DAMP_TAU_MAX seconds,
// the spring's frequency w = 2 / tau. Each step is the spring's exact solution over dt (not an integration), so how
// the time is cut does not change where it goes, and the same sequence stepped at the same frame step gives
// bit-identical aims (captures: fc_capture.c, freecam.c aim_capture). Damping 0 is rigid: exactly the target, at
// rest. It follows the target point rather than the aim direction, so orbit circles the damped point and a camera
// moving past a still target stays on it.
#define FC_DAMP_TAU_MAX 1.0   // seconds at damping 1
typedef struct { double pos[3], vel[3]; int on; } FcFollow;

static inline void fc_follow_reset(FcFollow *f, const double target[3]) {
    memcpy(f->pos, target, sizeof f->pos);
    f->vel[0] = f->vel[1] = f->vel[2] = 0;
    f->on = 1;
}

// One step of dt seconds toward target. Off (never reset), damping 0 or less, or not a number: onto the target. A
// target that is not a number leaves it where it is.
static inline void fc_follow_step(FcFollow *f, const double target[3], double damping, double dt) {
    if (!isfinite(target[0]) || !isfinite(target[1]) || !isfinite(target[2])) return;
    if (!f->on || !(damping > 0) || !isfinite(damping) || !isfinite(dt)) {
        fc_follow_reset(f, target);
        return;
    }
    if (!(dt > 0)) return;
    double tau = (damping < 1 ? damping : 1) * FC_DAMP_TAU_MAX, w = 2 / tau, e = exp(-w * dt);
    for (int i = 0; i < 3; i++) {   // x'' = -w^2 x - 2 w x', x = pos - target, solved over dt
        double x = f->pos[i] - target[i], tmp = (f->vel[i] + w * x) * dt;
        f->vel[i] = (f->vel[i] - w * tmp) * e;
        f->pos[i] = target[i] + (x + tmp) * e;
    }
}

// A capture frame's aim (freecam.c aim_capture, game thread): target the FC_AIM_* the frame looks at, have whether t
// holds its position this update, reset its first frame (the capture's first, a cut), advance whether the update moved
// on to the next frame of the table (the first updates hold the first frame). Reset puts it on the target, each
// frame advanced is one step of dt; no position keeps it as it was (a lost actor's), no target turns it off.
static inline void fc_aim_frame(FcFollow *f, int target, int have, const double t[3], int reset, int advance,
                                double damping, double dt) {
    if (target == 0) f->on = 0;
    else if (!have) return;
    else if (reset) fc_follow_reset(f, t);
    else if (advance) fc_follow_step(f, t, damping, dt);
}

// An actor target is lost when its handle no longer resolves, or when it moved more than FC_ACTOR_JUMP_MAX in one
// update: its slot was reused by another actor (the design's call 2). last is the position of the update before (NAN
// when there was none: no jump to measure), now this update's.
#define FC_ACTOR_JUMP_MAX 50.0
static inline int fc_actor_lost(int resolved, const double last[3], const double now[3]) {
    if (!resolved || !isfinite(now[0]) || !isfinite(now[1]) || !isfinite(now[2])) return 1;
    if (!isfinite(last[0]) || !isfinite(last[1]) || !isfinite(last[2])) return 0;
    double d[3] = {now[0] - last[0], now[1] - last[1], now[2] - last[2]};
    return !(d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= FC_ACTOR_JUMP_MAX * FC_ACTOR_JUMP_MAX);
}

// Pick actor: the index of the actor nearest the ray from origin along dir (a click turned into a ray), measured at
// the middle of its body (half its look height above its feet): the smallest angle off the ray, then the nearer; only
// actors in front of the camera. -1 when there is none.
static inline int fc_pick_nearest(const double origin[3], const double dir[3], const FcActor *a, int n) {
    double dl = sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (!(dl > 0) || !isfinite(dl)) return -1;
    int best = -1;
    double best_cos = -2, best_d = INFINITY;
    for (int i = 0; i < n; i++) {
        double v[3] = {a[i].pos[0] - origin[0], a[i].pos[1] + a[i].height * 0.5 - origin[1], a[i].pos[2] - origin[2]};
        double d = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!(d > 1e-6) || !isfinite(d)) continue;
        double c = (v[0] * dir[0] + v[1] * dir[1] + v[2] * dir[2]) / (d * dl);
        if (!(c > 0)) continue;   // behind the camera, or beside it
        if (c > best_cos + 1e-12 || (fabs(c - best_cos) <= 1e-12 && d < best_d)) best = i, best_cos = c, best_d = d;
    }
    return best;
}

// ---- depth of field (spec section 7): the freecam's focus distance (metres, the game's units) and strength (0..1)
// as runtime/vk_bokeh.c's look. Its blur grows with distance only (a far field: what is nearer than the focus stays
// sharp; its gather keeps sharp near objects out of the blur behind them on that assumption), so the focus is where
// the blur starts, it is full at FC_DOF_FULL times that, and the strength scales its largest radius, FC_DOF_SIZE
// pixels at 1440p (the portrait preset's 12, a little more for close-ups).
#define FC_DOF_FULL 3.0
#define FC_DOF_SIZE 16.0
#define FC_DOF_FOCUS_MIN 0.5
#define FC_DOF_FOCUS_MAX 5000.0
#define FC_DOF_FOCUS_DEFAULT 10.0

static inline void fc_dof_look(double focus, double strength, double *start, double *end, double *size) {
    if (!isfinite(focus)) focus = FC_DOF_FOCUS_DEFAULT;
    focus = focus < FC_DOF_FOCUS_MIN ? FC_DOF_FOCUS_MIN : focus > FC_DOF_FOCUS_MAX ? FC_DOF_FOCUS_MAX : focus;
    strength = !isfinite(strength) || strength < 0 ? 0 : strength > 1 ? 1 : strength;
    *start = focus, *end = focus * FC_DOF_FULL, *size = FC_DOF_SIZE * strength;
}

// ---- path preview and camera ghosts (spec section 8; ui/freecam_ghosts.cpp): the sequence drawn into the picture as
// lines, projected with the view the shown picture was rendered with (fc_view_proj_gl), or the freecam's own.

// The camera's right, up and forward (unit vectors) for a pose: forward from yaw and pitch, right level (fc_fly_step's
// strafe direction), up completing them, then right and up turned about forward by the roll: a positive roll turns
// right toward up, as the game's roll argument turns its picture (the rolled views of
// cinematic/tools/plans/freecam_ghosts.txt keep the ghosts on the same ground).
static inline void fc_cam_basis(const FcPose *p, double r[3], double u[3], double f[3]) {
    double r0[3], u0[3];
    fc_forward(p->yaw, p->pitch, f);
    fc_forward(p->yaw - 90, 0, r0);
    u0[0] = r0[1] * f[2] - r0[2] * f[1], u0[1] = r0[2] * f[0] - r0[0] * f[2], u0[2] = r0[0] * f[1] - r0[1] * f[0];
    double c = cos(p->roll * FC_DEG), s = sin(p->roll * FC_DEG);
    for (int i = 0; i < 3; i++) r[i] = r0[i] * c + u0[i] * s, u[i] = u0[i] * c - r0[i] * s;
}

// The view-projection of a pose, a 4x4 matrix in rows applied to (x, y, z, 1): x and y over w are the screen from -1
// to 1 (y up; aspect is the picture's width over its height, the FOV vertical), w is the depth along the view, and
// the third row is the depth past the near plane (negative in front of it), which fc_clip_segment clips at.
static inline void fc_view_proj(const FcPose *p, double aspect, double near_m, double m[16]) {
    double r[3], u[3], f[3], t = tan(p->fov * FC_DEG / 2);
    fc_cam_basis(p, r, u, f);
    double sx = 1 / (t * aspect), sy = 1 / t;
    const double *axis[4] = {r, u, f, f};
    double scale[4] = {sx, sy, 1, 1};
    for (int row = 0; row < 4; row++) {
        double d = 0;
        for (int i = 0; i < 3; i++) m[row * 4 + i] = axis[row][i] * scale[row], d += m[row * 4 + i] * p->pos[i];
        m[row * 4 + 3] = -d - (row == 2 ? near_m : 0);
    }
}

// The same matrix from a camera the game rendered with (fc_capture.c fc_capture_view): its scene camera block's first
// 28 floats, rows of four: 0-2 the view (world to view space, OpenGL's: x right, y up, looking down -z), 3-6 the
// OpenGL projection, whose last row is (0, 0, -1, 0). The rows are the projection times the view, but for the third,
// which is the fourth (the depth along the view) less near_m, as fc_view_proj's. 0 for a block that is not a
// perspective camera, or not numbers.
static inline int fc_view_proj_gl(const float cam[28], double near_m, double m[16]) {
    const float *w = cam + 24;
    if (w[0] != 0 || w[1] != 0 || w[2] != -1.0f || w[3] != 0) return 0;
    for (int row = 0; row < 4; row++) {
        const float *pr = cam + 12 + 4 * (row == 2 ? 3 : row);   // the third row is built from the w row
        for (int col = 0; col < 4; col++) {
            double v = 0;
            for (int k = 0; k < 3; k++) v += (double)pr[k] * cam[4 * k + col];
            m[row * 4 + col] = v + (col == 3 ? pr[3] : 0);
        }
        if (row == 2) m[11] -= near_m;
    }
    for (int i = 0; i < 16; i++)
        if (!isfinite(m[i])) return 0;
    return 1;
}

// x solving the 3x3 system a x = b (rows of a): 0 when it has no single solution or it is not a number.
static inline int fc_solve3(const double a[9], const double b[3], double x[3]) {
    double c0 = a[4] * a[8] - a[5] * a[7], c1 = a[5] * a[6] - a[3] * a[8], c2 = a[3] * a[7] - a[4] * a[6];
    double det = a[0] * c0 + a[1] * c1 + a[2] * c2;
    if (!isfinite(det) || fabs(det) < 1e-300) return 0;
    double r[3];
    for (int k = 0; k < 3; k++) {   // Cramer's rule: column k replaced by b
        double m[9];
        memcpy(m, a, sizeof m);
        m[k] = b[0], m[3 + k] = b[1], m[6 + k] = b[2];
        r[k] = (m[0] * (m[4] * m[8] - m[5] * m[7]) + m[1] * (m[5] * m[6] - m[3] * m[8]) +
                m[2] * (m[3] * m[7] - m[4] * m[6])) / det;
        if (!isfinite(r[k])) return 0;
    }
    memcpy(x, r, sizeof r);
    return 1;
}

// The world point a pixel of the scene shows (cinematic/runtime/fc_depth.c, the Stick to surface option): ndc_x and ndc_y its
// place on the picture from -1 to 1 (y up, OpenGL's), depth the value the scene depth holds there, which the game
// writes as OpenGL clip depth (-w..w) stored as z_ndc * 0.5 + 0.5 (vk_bokeh.c's notes, nvn_depth_minus_w), and cam the
// camera block it was rendered with (fc_view_proj_gl's). The projection's far plane is infinite (its depth row is
// (0, 0, a, b) with a = -1): depth runs from 0 at the near plane to 1 infinitely far, so the sky, where nothing wrote
// depth, holds 1. 1 with the point in out; 0 for the sky (depth 1 or more), a depth below 0 (nearer than the near
// plane: no depth buffer holds one), a point not in front of the camera, a
// block that is not a perspective camera, or a result that is not a number, and out is left as it was.
static inline int fc_unproject_gl(const float cam[28], double ndc_x, double ndc_y, double depth, double out[3]) {
    const float *w = cam + 24;
    if (w[0] != 0 || w[1] != 0 || w[2] != -1.0f || w[3] != 0) return 0;
    if (!isfinite(ndc_x) || !isfinite(ndc_y) || !isfinite(depth) || depth < 0 || depth >= 1) return 0;
    // view space v: each clip row P_i . (v, 1) equals its NDC value times w = -v.z
    const double ndc[3] = {ndc_x, ndc_y, depth * 2 - 1};
    double a[9], b[3], v[3], m[9], t[3], p[3];
    for (int i = 0; i < 3; i++) {
        const float *pr = cam + 12 + 4 * i;
        a[3 * i] = pr[0], a[3 * i + 1] = pr[1], a[3 * i + 2] = (double)pr[2] + ndc[i], b[i] = -(double)pr[3];
    }
    if (!fc_solve3(a, b, v) || !(v[2] < 0)) return 0;
    // the view's rows 0-2 take the world to view space: world = R^-1 (v - t)
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) m[3 * i + k] = cam[4 * i + k];
        t[i] = v[i] - (double)cam[4 * i + 3];
    }
    if (!fc_solve3(m, t, p)) return 0;
    memcpy(out, p, sizeof p);
    return 1;
}

static inline double fc_mrow(const double m[16], int row, const double p[3]) {
    const double *k = m + row * 4;
    return k[0] * p[0] + k[1] * p[1] + k[2] * p[2] + k[3];
}

// The segment a-b cut where it passes behind the near plane: the end behind it moves onto it. 0 when the segment is
// wholly behind it (or not a number), so nothing behind the camera is ever projected (where it would come out
// mirrored and streak across the screen).
static inline int fc_clip_segment(const double m[16], double a[3], double b[3]) {
    double za = fc_mrow(m, 2, a), zb = fc_mrow(m, 2, b);
    if (!isfinite(za) || !isfinite(zb) || (za < 0 && zb < 0)) return 0;
    double *back = za < 0 ? a : zb < 0 ? b : NULL;
    if (back) {
        double t = za / (za - zb), d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        for (int i = 0; i < 3; i++) back[i] = a[i] + d[i] * t;
    }
    return 1;
}

// Point p on a w x h picture (pixels, y down): 0 when it is not in front of the camera.
static inline int fc_project(const double m[16], const double p[3], double w, double h, double out[2]) {
    double cw = fc_mrow(m, 3, p);
    if (!(cw > 1e-9)) return 0;   // behind the eye, or not a number
    out[0] = (1 + fc_mrow(m, 0, p) / cw) * 0.5 * w;
    out[1] = (1 - fc_mrow(m, 1, p) / cw) * 0.5 * h;
    return isfinite(out[0]) && isfinite(out[1]);
}

// Dragging an arrow of the look-at point's gizmo (spec "Point gizmo and Stick to surface"): the metres along world axis
// `axis` (0 X, 1 Y, 2 Z) from origin for a mouse move of du, dv across the game picture (its width and height are 1, v
// grows down), with the camera the picture was rendered with (fc_view_proj_gl's cam) and the picture's aspect (width
// over height). Blender's way: the move's part along the arrow's direction on the picture, at the rate the arrow moves
// there per metre (the projection's derivative at origin). 0 for an arrow seen within about 3 degrees of end on (it
// points at or away from the camera: a tiny move would throw the point far, so it does not move), an origin not in
// front of the camera, or anything not a number.
#define FC_AXIS_END_ON 0.05   // the arrow's picture rate, over the rate of one across the view: below it, end on
static inline double fc_axis_drag(const float cam[28], const double origin[3], int axis, double du, double dv,
                                  double aspect) {
    double m[16];
    if (axis < 0 || axis > 2 || !(aspect > 0) || !isfinite(du) || !isfinite(dv) || !fc_view_proj_gl(cam, 0, m))
        return 0;
    double cx = fc_mrow(m, 0, origin), cy = fc_mrow(m, 1, origin), w = fc_mrow(m, 3, origin);
    if (!(w > 1e-6) || !isfinite(cx) || !isfinite(cy)) return 0;
    // d(ndc)/d(metre) along the axis, x scaled by the aspect so both picture directions count the same
    double ax = m[axis], ay = m[4 + axis], aw = m[12 + axis];
    double sx = (ax * w - cx * aw) / (w * w) * aspect, sy = (ay * w - cy * aw) / (w * w);
    double len = sqrt(sx * sx + sy * sy), across = fabs((double)cam[17]) / w;   // cam[17]: 1 / tan(fov / 2)
    if (!isfinite(len) || !(len >= FC_AXIS_END_ON * across)) return 0;
    double mx = 2 * du * aspect, my = -2 * dv;   // the move in the same units (ndc, y up)
    double d = (mx * sx + my * sy) / (len * len);
    return isfinite(d) ? d : 0;
}

// A camera ghost's lines (out[i] = {start, end}, world positions), at most cap of them; returns how many. A box body
// behind the eye, a lens in front of it narrowing to the eye, the view frustum from the eye to a far rectangle size
// ahead (its opening the pose's FOV and the aspect), and a triangle on the rectangle's top edge (Blender's camera's)
// so the roll reads even upside down. 0 for a pose that is not a number.
static inline int fc_ghost_lines(const FcPose *p, double size, double aspect, double out[][2][3], int cap) {
    if (!fc_pose_valid(p) || !isfinite(size) || !isfinite(aspect) || size <= 0 || aspect <= 0) return 0;
    double r[3], u[3], f[3];
    fc_cam_basis(p, r, u, f);
    double hh = size * tan(p->fov * FC_DEG / 2), hw = hh * aspect;
    // camera-space points (right, up, forward) in units of size, except the frustum's
    const double bx = 0.18, by = 0.13, b0 = -0.6, b1 = -0.15, lx = 0.08;
    double pts[][3] = {
        {-bx, -by, b0}, {bx, -by, b0}, {bx, by, b0}, {-bx, by, b0},   // 0-3 the body's back
        {-bx, -by, b1}, {bx, -by, b1}, {bx, by, b1}, {-bx, by, b1},   // 4-7 its front
        {-lx, -lx, 0}, {lx, -lx, 0}, {lx, lx, 0}, {-lx, lx, 0},       // 8-11 the lens's rim, around the eye
        {0, 0, 0},                                                    // 12 the eye
        {-hw, -hh, size}, {hw, -hh, size}, {hw, hh, size}, {-hw, hh, size},   // 13-16 the far rectangle
        {-0.3 * hw, hh, size}, {0.3 * hw, hh, size}, {0, hh + 0.3 * hw, size},   // 17-19 the up triangle
    };
    for (int i = 0; i < 12; i++)
        for (int k = 0; k < 3; k++) pts[i][k] *= size;
    static const unsigned char e[][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7},   // body
        {8, 9}, {9, 10}, {10, 11}, {11, 8}, {8, 4}, {9, 5}, {10, 6}, {11, 7},                           // lens
        {12, 13}, {12, 14}, {12, 15}, {12, 16}, {13, 14}, {14, 15}, {15, 16}, {16, 13},                 // frustum
        {17, 19}, {18, 19},                                                                             // up
    };
    int n = 0;
    for (int i = 0; i < (int)(sizeof e / sizeof e[0]) && n < cap; i++, n++)
        for (int k = 0; k < 2; k++) {
            const double *q = pts[e[i][k]];
            for (int j = 0; j < 3; j++) out[n][k][j] = p->pos[j] + r[j] * q[0] + u[j] * q[1] + f[j] * q[2];
        }
    return n;
}
