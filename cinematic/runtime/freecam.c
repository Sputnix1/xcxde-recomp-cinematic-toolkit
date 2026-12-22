// Freecam (freecam.h): overrides the game camera with a pose of our own. Hooks (recomp/freecam.py, all on the game
// thread, cinematic/docs/freecam-re.md):
//   rt_freecam_lookat  main+0xa18618, the camera controller's set-look-at (s0 roll, x0 view, x1 eye, x2 target): while
//                      on, x1 and x2 point at buffers holding the freecam's eye and target and s0 is its roll, so the
//                      game builds its whole camera, culling included, from the freecam.
//   rt_freecam_camera  main+0xa17c6c, the camera update: while on, the freecam's FOV goes to camera +0x1f8, which the
//                      game sets again every frame, so nothing is left behind when the freecam turns off.
//   rt_freecam_frame   main+0x1e287c, the frame update: its step (s0, multiplied by the game's own time scale and
//                      handed to the field, battle and event updates) is scaled for freeze and game speed, and the
//                      game's HUD is hidden while the freecam flies (xcx_hud.c), given back when it stops, and
//                      the time of day is written to the game's clock (time_of_day, xcx_clock.c), and the player's
//                      position is read for the present thread (look-at, orbit, the panel's distance).
// Cutscenes: the field and battle controller reaches the camera update only through set-look-at (a tail call), so
// set-look-at marks the view it is about to update and the camera hook takes the mark. An update of the main view
// without the mark comes from another camera (an event's): the freecam, freeze and speed step aside (freecam_suspended)
// until SUSPEND_NS after the last such update, and the game runs as it would without them.
// Turning on: freecam_toggle asks; the next set-look-at call takes the game camera's own pose as the freecam's first
// one, so the view does not jump. No call within ON_WAIT_NS (title screen, a load) drops the request.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "fc_capture.h"
#include "fc_depth.h"
#include "fc_doc.h"
#include "fc_math.h"
#include "fc_player.h"
#include "freecam.h"
#include "freecam_fly.h"
#include "freecam_probe.h"
#include "host.h"
#include "input_map.h"
#include "input_wsys.h"
#include "platform/platform.h"
#include "romfs_mods.h"
#include "test_hooks.h"
#include "ui/freecam_ui.h"
#include "ui/menu.h"
#include "vk.h"
#include "xcx_clock.h"
#include "xcx_hud.h"
#include "xcx_actors.h"
#include "xcx_player.h"

#define ON_WAIT_NS 500000000ull
#define SUSPEND_NS 300000000ull
#define CAM_FOV 0x1f8u      // camera object: vertical FOV in degrees
#define VIEW_CAMERA 0x90u   // view: its camera object

enum { ST_OFF, ST_WANT, ST_ON };
static volatile int state;
static uint64_t want_ns;
static volatile uint64_t main_view;   // the view the controller's set-look-at drives
static __thread uint64_t lookat_view;   // set-look-at's view, for the camera update it tail-calls (cutscene check)
static volatile uint64_t other_cam_ns;  // the last update of the main view's camera not from set-look-at
static volatile int freeze;
static volatile double speed = 1, fixed_step;

// Why a request to turn on failed, for the log (freecam_tick): set-look-at calls seen while waiting, how many had a pose
// that fc_pose_valid refused, and the last refused one.
static volatile uint32_t want_calls, want_refused;
static FcPose want_last_refused;

// Seqlocks: one writer each (the pose: the present thread; the game pose and the player's position: the game thread).
static volatile uint32_t pose_seq, game_seq, player_seq, actors_seq;
static FcPose pose_cur, game_cur;
static double player_cur[4];   // x, y, z, and the look height above it (0: no player)

static void seq_write_n(volatile uint32_t *seq, void *dst, const void *src, size_t n) {
    __atomic_add_fetch(seq, 1, __ATOMIC_ACQ_REL);
    memcpy(dst, src, n);
    __atomic_add_fetch(seq, 1, __ATOMIC_ACQ_REL);
}

static void seq_read_n(volatile uint32_t *seq, const void *src, void *out, size_t n) {
    for (;;) {
        uint32_t s = __atomic_load_n(seq, __ATOMIC_ACQUIRE);
        if (s & 1) continue;
        memcpy(out, src, n);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(seq, __ATOMIC_RELAXED) == s) return;
    }
}
#define seq_write(seq, dst, src) seq_write_n(seq, dst, src, sizeof(FcPose))
#define seq_read(seq, src, out) seq_read_n(seq, src, out, sizeof(FcPose))

int freecam_player_look(double out[3], double *height) {
    double v[4];
    seq_read_n(&player_seq, player_cur, v, sizeof v);
    memcpy(out, v, 3 * sizeof *out);
    *height = v[3];
    return v[3] != 0;
}
int freecam_player_pos(double out[3]) {
    double h;
    return freecam_player_look(out, &h);
}

// The characters near the camera (freecam_actors): the game thread's last list, under actors_seq.
typedef struct { int n; FcActor a[FC_ACTORS_MAX]; } ActorList;
static ActorList actors_cur;
static uint32_t actors_epoch;   // game thread writes (rt_freecam_frame), any thread reads

uint32_t freecam_actors_epoch(void) { return __atomic_load_n(&actors_epoch, __ATOMIC_ACQUIRE); }

int freecam_actors(FcActor *out, int max) {
    if (max <= 0) return 0;
    for (;;) {   // seq_read_n's loop, copying only the entries the caller has room for
        uint32_t s = __atomic_load_n(&actors_seq, __ATOMIC_ACQUIRE);
        if (s & 1) continue;
        int n = actors_cur.n < max ? actors_cur.n : max;
        if (n > 0) memcpy(out, actors_cur.a, (size_t)n * sizeof *out);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&actors_seq, __ATOMIC_RELAXED) == s) return n > 0 ? n : 0;
    }
}

// What xcx_actors_scan cost since "freecam actors" last logged it (plan_actors): game thread writes, the plan reads
// (a log line; a torn read only misreports one line).
static uint64_t scan_ns, scan_max_ns, scan_count;

// Game thread, once per frame update while on: the live characters (xcx_actors_scan) within FC_ACTOR_RANGE of the
// camera, nearest first; past FC_ACTORS_MAX the farthest are dropped.
static void publish_actors(void) {
    static XcxActor all[512];   // more than a field holds (about 120 characters in the busiest runs)
    static ActorList next;
    double d2[FC_ACTORS_MAX];
    FcPose cam;
    freecam_get(&cam);
    uint64_t t0 = plat_now_ns();
    int n = xcx_actors_scan(all, (int)(sizeof all / sizeof *all));
    uint64_t dt = plat_now_ns() - t0;
    scan_ns += dt, scan_count++, scan_max_ns = dt > scan_max_ns ? dt : scan_max_ns;
    next.n = 0;
    for (int i = 0; i < n; i++) {
        double p[3] = {all[i].pos[0], all[i].pos[1], all[i].pos[2]};
        double dx = p[0] - cam.pos[0], dy = p[1] - cam.pos[1], dz = p[2] - cam.pos[2], d = dx * dx + dy * dy + dz * dz;
        if (!(d <= FC_ACTOR_RANGE * FC_ACTOR_RANGE)) continue;
        int k = next.n < FC_ACTORS_MAX ? next.n++ : FC_ACTORS_MAX;   // insert by distance
        for (; k > 0 && d2[k - 1] > d; k--)
            if (k < FC_ACTORS_MAX) next.a[k] = next.a[k - 1], d2[k] = d2[k - 1];
        if (k < FC_ACTORS_MAX) next.a[k] = (FcActor){all[i].handle, {p[0], p[1], p[2]}, all[i].height}, d2[k] = d;
    }
    seq_write_n(&actors_seq, &actors_cur, &next, sizeof next);
}

// ---- Actor targets followed by handle (freecam_actor_pos): the present thread names up to WATCH_MAX handles (a key
// of a generation and the handle: picking again makes a new generation, so a handle lost by a jump is followed afresh),
// and the game thread resolves each one at every frame update with xcx_actor_look, marks it lost for good when it no
// longer resolves or jumps more than FC_ACTOR_JUMP_MAX in one update (fc_math.h fc_actor_lost), and publishes them
// under watch_seq.
#define WATCH_MAX 16
typedef struct { uint64_t key; int ok; double pos[3], height; } Watched;
typedef struct { Watched w[WATCH_MAX]; } WatchList;
static uint64_t watch_key[WATCH_MAX];   // present thread writes (atomics), game thread reads; 0 a free slot
static uint64_t watch_used[WATCH_MAX], watch_tick;   // present thread: when each was last asked for
static uint32_t watch_gen;                            // present thread
static volatile uint32_t watch_seq;
static WatchList watch_cur;

static void publish_watch(void) {   // game thread, once per frame update while on
    static uint64_t key[WATCH_MAX];
    static double prev[WATCH_MAX][3];
    static int lost[WATCH_MAX];
    static WatchList next;
    for (int i = 0; i < WATCH_MAX; i++) {
        uint64_t k = __atomic_load_n(&watch_key[i], __ATOMIC_ACQUIRE);
        if (k != key[i]) key[i] = k, lost[i] = 0, prev[i][0] = prev[i][1] = prev[i][2] = NAN;   // asked for anew
        Watched *w = &next.w[i];
        *w = (Watched){k, 0, {0, 0, 0}, 0};
        if (!k) continue;
        float p[3], h = 0;
        int r = xcx_actor_look((uint32_t)k, p, &h);
        double now[3] = {p[0], p[1], p[2]};
        if (!lost[i] && fc_actor_lost(r, prev[i], now)) {
            lost[i] = 1;
            rt_log("freecam: actor %08x lost (%s)", (uint32_t)k, r ? "it jumped: its slot holds another actor"
                                                                  : "it no longer resolves");
        }
        if (lost[i]) continue;
        memcpy(prev[i], now, sizeof now);
        w->ok = 1, w->height = h;
        memcpy(w->pos, now, sizeof now);
    }
    seq_write_n(&watch_seq, &watch_cur, &next, sizeof next);
}

// The slot following handle h (asked for now), a free or the longest unasked one when none does; fresh: a new
// generation even when one follows it (picked again).
static int watch_slot(uint32_t h, int fresh) {
    int at = -1, free_i = -1, old = 0;
    watch_tick++;
    for (int i = 0; i < WATCH_MAX; i++) {
        uint32_t k = (uint32_t)watch_key[i];
        if (watch_key[i] && k == h) at = i;
        if (!watch_key[i] && free_i < 0) free_i = i;
        if (watch_used[i] < watch_used[old]) old = i;
    }
    if (at < 0 || fresh) {
        if (at < 0) at = free_i >= 0 ? free_i : old;
        __atomic_store_n(&watch_key[at], (uint64_t)++watch_gen << 32 | h, __ATOMIC_RELEASE);
    }
    watch_used[at] = watch_tick;
    return at;
}

void freecam_actor_watch(uint32_t handle) {
    if (handle) watch_slot(handle, 0);
}

int freecam_actor_pos(uint32_t handle, double pos[3], double *height) {
    if (!handle) return 0;
    int i = watch_slot(handle, 0);
    Watched w;
    seq_read_n(&watch_seq, &watch_cur.w[i], &w, sizeof w);
    if (w.key == watch_key[i]) {   // the game thread has followed it since it was asked for
        if (!w.ok) return 0;
        memcpy(pos, w.pos, sizeof w.pos);
        *height = w.height;
        return 1;
    }
    static FcActor a[FC_ACTORS_MAX];   // not yet: the characters near the camera answer
    int n = freecam_actors(a, FC_ACTORS_MAX);
    for (int k = 0; k < n; k++)
        if (a[k].handle == handle) {
            memcpy(pos, a[k].pos, sizeof a[k].pos);
            *height = a[k].height;
            return 1;
        }
    return -1;
}

int freecam_aim_target(int target, const double point[3], FcActorRef *actor, double out[3]) {
    if (target == FC_AIM_ACTOR) {
        if (!actor || !actor->handle) return 0;
        if (actor->live) {
            double p[3], h;
            int r = actor->epoch != freecam_actors_epoch() ? 0 : freecam_actor_pos(actor->handle, p, &h);
            if (r > 0) actor->last[0] = p[0], actor->last[1] = p[1] + h, actor->last[2] = p[2];
            else if (r == 0) actor->live = 0;   // -1, not known yet: the last position meanwhile
        }
        memcpy(out, actor->last, 3 * sizeof *out);
        return isfinite(out[0]) && isfinite(out[1]) && isfinite(out[2]);
    }
    if (target == FC_AIM_POINT) {
        memcpy(out, point, 3 * sizeof *out);
        return isfinite(point[0]) && isfinite(point[1]) && isfinite(point[2]);
    }
    double h;
    if (target != FC_AIM_PLAYER || !freecam_player_look(out, &h)) return 0;
    out[1] += h;
    return 1;
}

// The present thread asks (freecam_tick): 1 while the camera looks at the player (look-at or orbit with the player as
// the target, or a sequence's look-at key 1 playing); the game thread then turns it toward where the player is at
// that update, so the player stays centred however the present and the update interleave.
static volatile int aim_player;

static void aim_at_player(FcPose *p) {   // game thread
    double t[3], h;
    if (!xcx_player_look(t, &h)) return;
    t[1] += h;
    fc_look_at(p->pos, t, &p->yaw, &p->pitch);
}

// A smooth capture's look-at (fc_capture.c fc_capture_aim), game thread: the target where it is at this update (the
// player, a live actor, else the point the table holds: a point target, or a lost actor's last position), followed
// with the frame's damping, one step of the capture's fixed step per sequence frame (once per update however often
// set-look-at runs), from the target itself at the first frame and at a cut. The same sequence and the same game give
// the same aims at every capture, whatever the present thread does meanwhile.
static FcFollow cap_follow;
static unsigned cap_update = ~0u, cap_gen_seen;
static uint32_t cap_handle;         // the actor followed, its last good look point, and whether it was lost
static double cap_prev[3], cap_last[3];
static int cap_lost;
static volatile int cap_log;        // the plan's "freecam capture ... actor": each frame's aim is logged

static void aim_capture(FcPose *p, const FcCapAim *a) {
    if (a->gen != cap_gen_seen) {   // a new capture: nothing of the last one's aim or actor
        cap_gen_seen = a->gen, cap_update = ~0u, cap_handle = 0, cap_lost = 0;
        cap_follow.on = 0;
    }
    if (a->update != cap_update) {
        cap_update = a->update;
        int reset = a->reset || !cap_follow.on;
        double t[3] = {NAN, NAN, NAN};
        int have = 0;
        if (a->target == FC_AIM_POINT) {
            memcpy(t, a->point, sizeof t), have = 1;
        } else if (a->target == FC_AIM_PLAYER) {
            double h = 0;
            have = xcx_player_look(t, &h);
            t[1] += h;
        } else if (a->target == FC_AIM_ACTOR) {
            if (reset || a->handle != cap_handle) {
                // lost already when it was not live, or a save or another map loaded since it was picked
                cap_handle = a->handle, cap_lost = !a->handle || a->epoch != freecam_actors_epoch();
                cap_prev[0] = cap_prev[1] = cap_prev[2] = NAN;
                memcpy(cap_last, a->point, sizeof cap_last);
            }
            float f[3], h = 0;
            int r = !cap_lost && xcx_actor_look(a->handle, f, &h);
            double now[3] = {f[0], f[1], f[2]};
            if (!cap_lost && (a->epoch != freecam_actors_epoch() || fc_actor_lost(r, cap_prev, now))) {
                cap_lost = 1;
                rt_log("freecam: capture: actor %08x lost; the camera stays on its last position", a->handle);
            }
            if (!cap_lost) memcpy(cap_prev, now, sizeof now), cap_last[0] = f[0], cap_last[1] = f[1] + h,
                cap_last[2] = f[2];
            memcpy(t, cap_last, sizeof t);
            have = 1;
        }
        have = have && isfinite(t[0]) && isfinite(t[1]) && isfinite(t[2]);
        fc_aim_frame(&cap_follow, a->target, have, t, reset, a->advance, a->damping, a->dt);
        if (cap_follow.on && a->advance && cap_log) {
            FcPose q = *p;
            fc_look_at(q.pos, cap_follow.pos, &q.yaw, &q.pitch);
            rt_log("freecam: capture aim %u: target %.4f %.4f %.4f aim %.4f %.4f %.4f yaw %.4f pitch %.4f", a->frame,
                   t[0], t[1], t[2], cap_follow.pos[0], cap_follow.pos[1], cap_follow.pos[2], q.yaw, q.pitch);
        }
    }
    if (a->target != FC_AIM_NONE && cap_follow.on) fc_look_at(p->pos, cap_follow.pos, &p->yaw, &p->pitch);
}

int freecam_on(void) { return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == ST_ON; }
void freecam_get(FcPose *out) { seq_read(&pose_seq, &pose_cur, out); }
void freecam_game_pose(FcPose *out) { seq_read(&game_seq, &game_cur, out); }
int freecam_hide_hud_now(void) {
    return freecam_on() && !freecam_suspended() && cfg_bool("XCX_FREECAM_HIDE_HUD");
}
int freecam_suspended(void) {
    uint64_t t = __atomic_load_n(&other_cam_ns, __ATOMIC_RELAXED);
    return t && !fc_want_expired(plat_now_ns(), t, SUSPEND_NS);
}

void freecam_set(const FcPose *p) {
    FcPose q = *p;
    fc_pose_sanitize(&q);
    if (fc_pose_valid(&q)) seq_write(&pose_seq, &pose_cur, &q);
}

static void time_release(void);

void freecam_toggle(void) {
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != ST_OFF) {
        __atomic_store_n(&state, ST_OFF, __ATOMIC_RELEASE);
        time_release();
        rt_log("freecam: off");
        return;
    }
    want_ns = plat_now_ns();
    want_calls = want_refused = 0;
    __atomic_store_n(&state, ST_WANT, __ATOMIC_RELEASE);
}

static float camera_fov(uint64_t view) {
    if (!view || !plat_mem_readable(view + VIEW_CAMERA, 8)) return 0;
    uint64_t cam = *(volatile uint64_t *)(uintptr_t)(view + VIEW_CAMERA);
    if (!cam || !plat_mem_readable(cam + CAM_FOV, 4)) return 0;
    return *(volatile float *)(uintptr_t)(cam + CAM_FOV);
}

static float eye_buf[4] __attribute__((aligned(16))), tgt_buf[4] __attribute__((aligned(16)));


void rt_freecam_lookat(Cpu *c) {
    if (fc_probe_on) fc_probe_lookat(c);
    int st = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (st == ST_OFF) return;
    const float *eye = (const float *)(uintptr_t)c->x[1], *tgt = (const float *)(uintptr_t)c->x[2];
    uint64_t view = c->x[0];
    lookat_view = view;
    if (!eye || !tgt || !view) return;
    float roll;
    memcpy(&roll, &c->v[0], sizeof roll);
    if (st == ST_WANT || view == main_view) {   // the game's own pose, for the first freecam pose and Home
        FcPose g;
        fc_lookat_to_pose(eye, tgt, roll, camera_fov(view), &g);
        if (st == ST_WANT) __atomic_add_fetch(&want_calls, 1, __ATOMIC_RELAXED);
        if (!fc_pose_valid(&g)) {
            if (st == ST_WANT) want_last_refused = g, __atomic_add_fetch(&want_refused, 1, __ATOMIC_RELAXED);
            return;
        }
        seq_write(&game_seq, &game_cur, &g);
        if (st == ST_WANT) {
            main_view = view;
            seq_write(&pose_seq, &pose_cur, &g);
            __atomic_store_n(&state, ST_ON, __ATOMIC_RELEASE);
            rt_log("freecam: on at %.1f %.1f %.1f, yaw %.1f pitch %.1f fov %.1f (view 0x%llx)", g.pos[0], g.pos[1],
                   g.pos[2], g.yaw, g.pitch, g.fov, (unsigned long long)view);
            st = ST_ON;
        }
    }
    if (st != ST_ON || view != main_view || freecam_suspended()) return;
    FcPose p;
    FcCapAim ca;
    if (fc_capture_pose(&p)) {   // smooth capture: this update's frame of the sequence
        if (fc_capture_aim(&ca)) aim_capture(&p, &ca);
    } else {
        freecam_get(&p);
        if (__atomic_load_n(&aim_player, __ATOMIC_ACQUIRE)) aim_at_player(&p);
    }
    if (!fc_pose_valid(&p)) return;
    float r;
    fc_pose_to_lookat(&p, FC_TARGET_DIST, eye_buf, tgt_buf, &r);
    memcpy(&c->v[0], &r, sizeof r);
    c->x[1] = (uint64_t)(uintptr_t)eye_buf;
    c->x[2] = (uint64_t)(uintptr_t)tgt_buf;
}

void rt_freecam_camera(Cpu *c) {
    if (fc_probe_on) fc_probe_camera(c);
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != ST_ON) return;
    uint64_t view = c->x[0];
    int from_lookat = lookat_view == view;
    lookat_view = 0;
    if (view != main_view) return;
    if (!from_lookat) {   // an event's camera drives the main view
        if (!freecam_suspended()) rt_log("freecam: another camera (a cutscene) drives the view; freecam, freeze and speed wait");
        __atomic_store_n(&other_cam_ns, plat_now_ns(), __ATOMIC_RELAXED);
        return;
    }
    if (freecam_suspended() || !plat_mem_readable(view + VIEW_CAMERA, 8)) return;
    uint64_t cam = *(volatile uint64_t *)(uintptr_t)(view + VIEW_CAMERA);
    FcPose p;
    if (!fc_capture_pose(&p)) freecam_get(&p);
    if (!cam || !fc_pose_valid(&p) || !plat_mem_readable(cam + CAM_FOV, 4)) return;
    *(volatile float *)(uintptr_t)(cam + CAM_FOV) = (float)p.fov;
}

// ---- Time of day (spec section 7). The present thread asks (the panel's time field and Lock, the sequencer's keyed
// time, the plan) and the game thread alone writes the clock, here, once per frame update, just before the game's
// clock update runs on this thread (xcx_clock.c). Unless a cutscene suspends the freecam, the freecam drives the clock
// (fc_math.h fc_clock_drives, fc_clock_drive): to a fixed time (during a smooth capture the keyed time of the frame
// this update shows, fc_capture.c's table, so every captured frame has its own; else the keyed time while the
// sequence plays, the lock's time while locked, or once the time a set asked for: fc_clock_pick), held still while
// frozen (F5), and on at the game speed (F6 / F7) times Day length's (or a capture's fixed step) otherwise; the game's
// update adds no minute of its own meanwhile, so a lock holds exactly. At game speed 1 with none of those, the clock
// is the game's (and Day length's). The packed time is saved when the freecam turns on and written back bit for bit
// when it turns off, if anything here wrote the clock meanwhile (the owner's decision, reconfirmed 2026-12-04: lock,
// set, freeze, speed and keyed changes are undone, so a later save keeps the game's own time); a clock never written
// keeps the minutes the game added while flying. A save loaded while the freecam is on leaves the clock to the game
// until the freecam turns on again, and nothing is written back into the new save (fc_math.h fc_clock_entry_step).
static double tod_lock = NAN, tod_play = NAN, tod_set = NAN;   // present thread writes, game thread reads
static uint32_t tod_set_seq;                                    // present thread: one more per set
static uint32_t tod_set_done;                                   // game thread: the last set applied (or dropped)
static double tod_now = NAN, tod_entry = NAN;                   // game thread writes, present thread reads
static uint32_t tod_now_packed;                                 // game thread: the packed time, for the plan's log

static double ld(const double *p) {
    double v;
    __atomic_load(p, &v, __ATOMIC_ACQUIRE);
    return v;
}
static void st(double *p, double v) { __atomic_store(p, &v, __ATOMIC_RELEASE); }

static int set_pending(void) {
    return __atomic_load_n(&tod_set_seq, __ATOMIC_ACQUIRE) != __atomic_load_n(&tod_set_done, __ATOMIC_ACQUIRE);
}
double freecam_time_now(void) {
    double l = ld(&tod_lock);
    return isfinite(l) ? l : set_pending() ? ld(&tod_set) : ld(&tod_now);
}
double freecam_time_entry(void) { return ld(&tod_entry); }
int freecam_time_locked(void) { return isfinite(ld(&tod_lock)); }
void freecam_time_play(double minutes) { st(&tod_play, minutes); }
double freecam_time_playing(void) { return ld(&tod_play); }

void freecam_time_set(double minutes) {
    if (!isfinite(minutes)) return;
    minutes = fc_clock_wrap(minutes);
    if (freecam_time_locked()) {
        st(&tod_lock, minutes);
        return;
    }
    st(&tod_set, minutes);
    __atomic_add_fetch(&tod_set_seq, 1, __ATOMIC_ACQ_REL);
}

int freecam_time_lock(int on) {
    if (!on) {
        st(&tod_lock, NAN);
        return 1;
    }
    double now = freecam_time_now();
    if (!isfinite(now) || !freecam_on()) return 0;
    st(&tod_lock, now);
    return 1;
}

static void time_release(void) {   // the freecam turns off: nothing holds the clock any more
    st(&tod_lock, NAN), st(&tod_play, NAN);
}

static void time_of_day(int on) {
    static FcClockEntry entry;   // the time at entry (fc_math.h fc_clock_entry_step)
    static FcClockDrive drive;   // the freecam's own time while it drives the clock (fc_math.h fc_clock_drive)
    uint32_t t = 0;
    double m = NAN;
    int have = xcx_clock_read(&t, &m);
    // a save loaded from the title (romfs_mods.c) or the in-game menu's Data row (load_menu.c)
    uint32_t load = romfs_mods_world_loads() + rt_load_menu_loads();
    switch (fc_clock_entry_step(&entry, on, have, t, load)) {
    case FC_ENTRY_RESTORE: {
        xcx_clock_write(entry.saved);
        uint32_t back = 0;
        xcx_clock_read(&back, NULL);
        rt_log("freecam: time of day restored: clock 0x%08x (%02u:%02u), was 0x%08x; reads back 0x%08x", entry.saved,
               (unsigned)fc_clock_minutes(entry.saved) / 60, (unsigned)fc_clock_minutes(entry.saved) % 60, t, back);
        t = back, m = fc_clock_minutes(back);
        break;
    }
    case FC_ENTRY_TAKEN:
        rt_log("freecam: time of day at entry: clock 0x%08x (%02u:%02u)", t, (unsigned)fc_clock_minutes(t) / 60,
               (unsigned)fc_clock_minutes(t) % 60);
        break;
    case FC_ENTRY_DROPPED:   // nothing written back: the clock keeps the time it has
        rt_log("freecam: time of day: entry time dropped (%s)", on || !have ? "no clock to read"
               : "the freecam never changed the clock, or a save loaded since");
        break;
    case FC_ENTRY_STALE:
        st(&tod_lock, NAN), st(&tod_entry, NAN);   // the panel shows it unlocked; the new save's time is the game's
        rt_log("freecam: time of day: a save loaded while the freecam is on; the clock is the game's until the "
               "freecam turns on again (clock 0x%08x)", t);
        break;
    }
    int drove = 0, moved = 0;
    uint32_t moved_from = 0, moved_to = 0;
    if (!on || !entry.have) {   // off, no clock, or a save loaded since the freecam turned on: nothing is written
        if (!on) st(&tod_entry, NAN);
        __atomic_store_n(&tod_set_done, __atomic_load_n(&tod_set_seq, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);   // dropped
    } else {
        st(&tod_entry, fc_clock_minutes(entry.saved));
        double cap = NAN, set = NAN;
        fc_capture_time(&cap);
        uint32_t q = __atomic_load_n(&tod_set_seq, __ATOMIC_ACQUIRE);
        if (q != tod_set_done && !freecam_suspended()) {   // a set under playback or a lock is dropped
            set = ld(&tod_set);
            __atomic_store_n(&tod_set_done, q, __ATOMIC_RELEASE);
        }
        int sus = freecam_suspended(), fz = freeze && !sus;
        double w = fc_clock_pick(cap, sus, ld(&tod_play), ld(&tod_lock), set), sp = speed, fs = fixed_step;
        if ((!sus || isfinite(w)) && fc_clock_drives(w, fz, sp, fs > 0)) {   // a capture's time even then
            double dl = rt_day_length_speed();   // a game minute per real second times Day length's speed
            uint32_t p;
            double f;
            if (drive.have && t != drive.packed) moved = 1, moved_from = drive.packed, moved_to = t;
            fc_clock_drive(&drive, t, m, w, fz ? 0 : sp * dl, fz || !(fs > 0) ? NAN : fs * dl, &p, &f);
            // the panel shows the held time itself, not the float written a frame's advance short of it (so a lock
            // taken from it again does not creep back)
            if (xcx_clock_drive(p, f)) entry.wrote = 1, drove = 1, t = p, m = drive.model;
        }
    }
    if (!drove) drive.have = 0;   // the game's clock: the next drive starts from it
    if (drove && moved) {   // rare: the game's own time change, a cutscene's; a lock that slips would show here too
        static uint64_t said_ns;
        uint64_t ns = plat_now_ns();
        if (ns - said_ns > 2000000000ull) {
            said_ns = ns;
            rt_log("freecam: time of day: the clock changed under the freecam (0x%08x written, 0x%08x found); followed",
                   moved_from, moved_to);
        }
    }
    // the panel's time: none while the freecam may not write it (the time field shows "-", Lock is off)
    st(&tod_now, have && (!on || entry.have) ? m : NAN);
    __atomic_store_n(&tod_now_packed, have ? t : 0, __ATOMIC_RELEASE);
}

void rt_freecam_frame(Cpu *c) {
    // before the state test: turning off gives the HUD back here
    xcx_hud_hide(freecam_hide_hud_now());
    int on = __atomic_load_n(&state, __ATOMIC_ACQUIRE) == ST_ON;
    if (on) fc_capture_update();   // smooth capture: this update's pose and time from the sequence (fc_capture.c)
    time_of_day(on);               // also when off: turning off writes the entry time back here
    // also when off: a load or fast travel while off must still make a picked actor lost
    __atomic_store_n(&actors_epoch, xcx_actors_epoch(), __ATOMIC_RELEASE);
    if (!on) return;
    double pp[4] = {0, 0, 0, 0};
    if (!xcx_player_look(pp, &pp[3])) pp[3] = 0;
    seq_write_n(&player_seq, player_cur, pp, sizeof pp);
    publish_actors();
    publish_watch();
    float step;
    memcpy(&step, &c->v[0], sizeof step);
    double k = fc_step_scale(1, freecam_suspended(), freeze, speed, fixed_step, step);
    if (k == 1) return;
    step = (float)(step * k);
    memcpy(&c->v[0], &step, sizeof step);
}

#define NUMPAD_LOOK_DEG_PER_S 90.0

static FcFly fly = FC_FLY_INIT;   // flight's velocity and wheel speed; present thread

double freecam_fly_speed(void) { return fly.speed_mul; }
void freecam_set_fly_speed(double mul) {
    fly.speed_mul = mul < FC_SPEED_MUL_MIN ? FC_SPEED_MUL_MIN : mul > FC_SPEED_MUL_MAX ? FC_SPEED_MUL_MAX : mul;
}
int freecam_frozen(void) { return freeze; }
double freecam_game_speed(void) { return speed; }

// ---- Depth of field, look-at and orbit (spec sections 7 and 8): present thread state.
static FcDof dof = {0, FC_DOF_FOCUS_DEFAULT, 0.5};
static FcAim aim = {FC_MODE_FREE, FC_AIM_PLAYER, {NAN, NAN, NAN}, FC_POINT_DIST, FC_ORBIT_DEFAULT, 0, 0, 0,
                    {0, {NAN, NAN, NAN}, 0, 0}};
static FcFollow live_follow;   // the live freecam's damped target (fly_aimed), started again on a new mode or target
static int pick_state;         // Pick actor: 1 while waiting for a click (the panel)
static int lookat_play;   // the sequence's look-at key in effect while it plays (fc_player.c apply)

static void dof_push(void) {   // to the renderer, which takes it as its next frame begins (vk_bokeh.c)
    int on = freecam_on() && !freecam_suspended() && dof.on;
    vk_bokeh_override(on, (float)dof.focus, (float)dof.strength);
}

void freecam_dof_get(FcDof *out) { *out = dof; }
void freecam_dof_set(const FcDof *d) {
    dof.on = d->on != 0;
    if (isfinite(d->focus)) dof.focus = fmin(fmax(d->focus, FC_DOF_FOCUS_MIN), FC_DOF_FOCUS_MAX);
    if (isfinite(d->strength)) dof.strength = fmin(fmax(d->strength, 0), 1);
    dof_push();
}

void freecam_lookat_play(int target) { lookat_play = target; }
int freecam_lookat_playing(void) { return lookat_play; }

void freecam_aim_get(FcAim *out) { *out = aim; }

void freecam_aim_pick(void) {
    FcPose p;
    double f[3];
    freecam_get(&p);
    fc_forward(p.yaw, p.pitch, f);
    for (int i = 0; i < 3; i++) aim.point[i] = p.pos[i] + f[i] * aim.point_dist;
}

void freecam_aim_set(const FcAim *a) {
    FcAim n = *a;
    if (n.mode < FC_MODE_FREE || n.mode > FC_MODE_ORBIT) n.mode = FC_MODE_FREE;
    if (n.target != FC_AIM_POINT && n.target != FC_AIM_ACTOR) n.target = FC_AIM_PLAYER;
    n.damping = isfinite(n.damping) ? fmin(fmax(n.damping, 0), 1) : 0;
    n.point_dist = isfinite(n.point_dist) ? fmin(fmax(n.point_dist, 0.5), 10000) : FC_POINT_DIST;
    n.radius = fc_orbit_radius(n.radius, 0);
    if (!isfinite(n.height)) n.height = 0;
    if (!isfinite(n.angle)) n.angle = 0;
    int new_target = n.target != aim.target || n.actor.handle != aim.actor.handle, new_mode = n.mode != aim.mode;
    if (new_target || new_mode) live_follow.on = 0;   // the damped aim starts on the new target
    aim = n;
    if (aim.target == FC_AIM_POINT && (new_target || !isfinite(aim.point[0]))) freecam_aim_pick();
    double t[3];
    FcPose p;
    freecam_get(&p);
    if (aim.mode == FC_MODE_ORBIT && (new_mode || new_target) &&
        freecam_aim_target(aim.target, aim.point, &aim.actor, t)) {
        fc_orbit_from(t, p.pos, &aim.radius, &aim.height, &aim.angle);   // from where the camera is: no jump
        aim.radius = fc_orbit_radius(aim.radius, 0);
    }
}

// One step of live flight in the aim mode: free flight; look-at flies as free flight does, the target turning the
// camera instead of the mouse; orbit puts the camera on its circle around the target, the mouse moving it round
// (right: as flight turns right) and up and down (down: higher, looking down, as flight's pitch), the wheel its
// radius. Roll and FOV keys work in every mode. Without a target (no player) the camera flies free.
// Damping trails the target by the real frame time (the live freecam has no sequence frames); with lock camera to
// view on, the live view is undamped (the design's call 6). While lock camera to view puts a shot with pose keys on the
// view (fc_player.c fc_player_live_aim) the sequence drives it, as in playback: the mode does not aim (a look-at mode
// adopted from another shot would turn this one away from its keyed rotation, and auto-key would key the turn), and
// the camera flies free.
static void fly_aimed(FcPose *p, FcFly *s, FcFlyInput *in, double dt, const FcFlyCfg *cfg) {
    double t[3];
    int have = aim.mode != FC_MODE_FREE && fc_player_live_aim() &&
               freecam_aim_target(aim.target, aim.point, &aim.actor, t);
    double damp = fc_player()->lock_view ? 0 : aim.damping;
    if (have) fc_follow_step(&live_follow, t, damp, dt), memcpy(t, live_follow.pos, sizeof t);
    else live_follow.on = 0;
    if (have && aim.mode == FC_MODE_ORBIT) {
        double k = FC_LOOK_DEG_PER_COUNT * cfg->sens;
        aim.angle = fc_angle_diff(aim.angle - in->look_dx * k, 0);
        aim.height += in->look_dy * k * FC_DEG * aim.radius;
        aim.radius = fc_orbit_radius(aim.radius, in->wheel);
        FcFlyInput r = {0};
        r.roll_l = in->roll_l, r.roll_r = in->roll_r, r.roll_reset = in->roll_reset;
        r.fov_in = in->fov_in, r.fov_out = in->fov_out;
        fc_fly_step(p, s, &r, dt, cfg);
        fc_orbit(t, aim.radius, aim.height, aim.angle, p);
        fc_pose_sanitize(p);
    } else {
        if (have) in->look_dx = in->look_dy = 0;
        fc_fly_step(p, s, in, dt, cfg);
        if (have) fc_look_at(p->pos, t, &p->yaw, &p->pitch);
    }
    __atomic_store_n(&aim_player, have && aim.target == FC_AIM_PLAYER && !(damp > 0), __ATOMIC_RELEASE);
}

int freecam_view_ray(double nx, double ny, double aspect, double origin[3], double dir[3]) {
    float rc[28];
    double a[3], b[3];
    if (fc_capture_view(rc) && fc_unproject_gl(rc, nx, ny, 0, a) && fc_unproject_gl(rc, nx, ny, 0.5, b)) {
        for (int i = 0; i < 3; i++) origin[i] = a[i], dir[i] = b[i] - a[i];
        return 1;
    }
    FcPose cam;
    freecam_get(&cam);
    if (!fc_pose_valid(&cam) || !(aspect > 0)) return 0;
    double r[3], u[3], f[3], t = tan(cam.fov * FC_DEG / 2);
    fc_cam_basis(&cam, r, u, f);
    for (int i = 0; i < 3; i++) origin[i] = cam.pos[i], dir[i] = f[i] + r[i] * nx * t * aspect + u[i] * ny * t;
    return 1;
}

void freecam_pick_actor_begin(void) { pick_state = 1; }
int freecam_pick_actor_state(void) { return pick_state; }
void freecam_pick_actor_end(void) { pick_state = 0; }

void freecam_pick_actor(const FcActor *a) {
    pick_state = 0;
    if (!a || !a->handle) return;
    FcActorRef r = {a->handle, {a->pos[0], a->pos[1] + a->height, a->pos[2]}, 1, freecam_actors_epoch()};
    watch_slot(a->handle, 1);   // followed afresh: a handle lost by a jump is not lost for this pick
    FcAim n = aim;
    n.target = FC_AIM_ACTOR, n.actor = r;
    if (n.mode == FC_MODE_FREE) n.mode = FC_MODE_LOOKAT;
    freecam_aim_set(&n);
    live_follow.on = 0;
    double sf;
    FcShot *sh = fc_player_target(&sf);
    if (fc_shot_has_actor(sh)) {   // the shot at the playhead looks at an actor: picking again repairs it
        fc_doc_edit_begin();
        sh = fc_player_target(&sf);
        sh->actor = r.handle, sh->actor_live = 1, sh->actor_epoch = r.epoch;
        memcpy(sh->actor_last, r.last, sizeof sh->actor_last);
    }
    rt_log("freecam: picked actor %08x at %.2f %.2f %.2f (epoch %u)%s", a->handle, a->pos[0], a->pos[1], a->pos[2],
           r.epoch, fc_shot_has_actor(sh) ? ", for the shot at the playhead too" : "");
}

// Keys (spec section 2, Blender's fly mode), sampled only while the game window has the focus and the menu is closed,
// so a lost focus releases every key and the camera glides to a stop.
static void read_keys(FcFlyInput *in, double dt, double sens) {
    int32_t dx, dy;
    double wheel;
    ikb_freecam_mouse_take(&dx, &dy, &wheel);   // drained every frame, so nothing piles up while it is unused
    memset(in, 0, sizeof *in);
    if (!ikb_foreground() || menu_is_open() || freecam_ui_wants_keyboard()) return;   // typing in the panel is not flying
    // With Ctrl held the keys are shortcuts (Ctrl+S, Ctrl+Z), and over a panel they are the panel's (A, S, G):
    // only the mouse looks then
    int keys = !ikb_down(KEY_LCTRL) && !ikb_down(KEY_RCTRL) && !freecam_ui_mouse_over();
    if (!keys) {
        if (ikb_captured()) in->look_dx = dx, in->look_dy = dy, in->wheel = wheel;
        return;
    }
    in->fwd = ikb_down(KEY_W), in->back = ikb_down(KEY_S), in->left = ikb_down(KEY_A), in->right = ikb_down(KEY_D);
    in->up = ikb_down(KEY_E), in->down = ikb_down(KEY_Q);
    in->fast = ikb_down(KEY_LSHIFT) || ikb_down(KEY_RSHIFT), in->slow = ikb_down(KEY_LALT);
    in->roll_l = ikb_down(KEY_Z), in->roll_r = ikb_down(KEY_C);
    in->roll_reset = ikb_down(KEY_R) && !freecam_ui_mouse_over();   // over the panel, R resets the field under the mouse
    in->fov_in = ikb_down(KEY_EQUALS) || ikb_down(KEY_NUM_ADD);
    in->fov_out = ikb_down(KEY_MINUS) || ikb_down(KEY_NUM_SUB);
    if (ikb_captured()) in->look_dx = dx, in->look_dy = dy, in->wheel = wheel;
    double counts = NUMPAD_LOOK_DEG_PER_S * dt / (FC_LOOK_DEG_PER_COUNT * sens);   // the numpad, in mouse counts
    in->look_dx += (ikb_down(KEY_NUM6) - ikb_down(KEY_NUM4)) * counts;
    in->look_dy += (ikb_down(KEY_NUM2) - ikb_down(KEY_NUM8)) * counts;
}

// The sequencer's keys that work anywhere while the freecam flies (spec section 5; the timeline's own keys act only
// over it, ui/freecam_timeline.cpp): Space plays and pauses, Shift+Ctrl+Space plays backwards, Left / Right step a
// frame, Shift+Left / Right go to the start / end, Up / Down jump between keys, I inserts a key, Alt+I deletes it,
// Ctrl+Z / Ctrl+Shift+Z undo and redo, Ctrl+S saves.
static void sequencer_keys(void) {
    static uint8_t was[KEY_COUNT];
    static const int watched[] = {KEY_SPACE, KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN, KEY_I, KEY_Z, KEY_S};
    uint8_t now[KEY_COUNT] = {0};
    // not while a transform is live in the panels: a moved playhead would change the shot it edits, an undo or a save
    // would act on its preview
    int ok = ikb_foreground() && !menu_is_open() && !freecam_ui_wants_keyboard() && !freecam_ui_busy();
    for (size_t i = 0; i < sizeof watched / sizeof *watched; i++) now[watched[i]] = (uint8_t)(ok && ikb_down(watched[i]));
    int ctrl = ikb_down(KEY_LCTRL) || ikb_down(KEY_RCTRL), shift = ikb_down(KEY_LSHIFT) || ikb_down(KEY_RSHIFT);
    int alt = ikb_down(KEY_LALT);
#define PRESSED(k) (now[k] && !was[k])
    FcPlayer *pl = fc_player();
    const FcSeq *s = &fc_doc()->seq;
    if (PRESSED(KEY_SPACE)) {
        int dir = shift && ctrl ? -1 : 1;
        if (pl->playing && pl->dir == dir) pl->playing = 0;
        else pl->playing = 1, pl->dir = dir;
    }
    if (PRESSED(KEY_LEFT)) fc_player_goto(shift ? s->start : floor(pl->frame) - 1);
    if (PRESSED(KEY_RIGHT)) fc_player_goto(shift ? s->end - 1 : floor(pl->frame) + 1);
    if (PRESSED(KEY_UP)) fc_player_jump_key(+1);
    if (PRESSED(KEY_DOWN)) fc_player_jump_key(-1);
    if (PRESSED(KEY_I) && !ctrl) {   // over a panel field: its own group only (Blender: I over a property)
        unsigned hg = freecam_ui_key_hover();
        if (hg == FC_KEY_TIME) {   // the time of day: the sequence's own curve, not a shot's group
            if (alt) fc_player_delete_time(shift);
            else fc_player_key_time();
        } else if (hg) {
            if (alt) fc_player_delete_groups(hg, shift);
            else fc_player_insert(hg);
        } else if (alt) {
            fc_player_delete_at_playhead();
        } else {
            fc_player_insert(FC_G_POSE);
        }
    }
    if (PRESSED(KEY_Z) && ctrl) {
        if (shift) fc_doc_redo();
        else fc_doc_undo();
    }
    if (PRESSED(KEY_S) && ctrl) freecam_ui_save();
#undef PRESSED
    memcpy(was, now, sizeof was);
}

void freecam_tick(double real_dt) {
    (void)real_dt;
    static int f3_was, f4_was, home_was;
    static uint64_t last_ns;
    uint64_t now = plat_now_ns();
    double dt = last_ns ? (now - last_ns) / 1e9 : 0;
    last_ns = now;
    if (dt > 0.1) dt = 0.1;   // a stall (load, breakpoint) must not fling the camera
    int f3 = cfg_bool("XCX_FREECAM") && ikb_foreground() && !menu_is_open() && ikb_down(KEY_F3);
    if (f3 && !f3_was) freecam_toggle();
    f3_was = f3;
    int st = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (st == ST_WANT && fc_want_expired(now, want_ns, ON_WAIT_NS)) {
        __atomic_store_n(&state, ST_OFF, __ATOMIC_RELEASE);
        const FcPose *r = &want_last_refused;
        rt_log("freecam: no game camera in play (title screen, a load or a cutscene); stays off (%u set-look-at calls, %u "
               "refused; last refused %.2f %.2f %.2f yaw %.2f pitch %.2f roll %.2f fov %.2f)", want_calls, want_refused,
               r->pos[0], r->pos[1], r->pos[2], r->yaw, r->pitch, r->roll, r->fov);
    }
    FcFlyCfg cfg = {cfg_double("XCX_FREECAM_SPEED"), cfg_double("XCX_FREECAM_SENS"), 8};
    FcFlyInput in;
    read_keys(&in, dt, cfg.sens);
    dof_push();   // off, or a cutscene: the preset's depth of field again
    if (st != ST_ON) {
        __atomic_store_n(&aim_player, 0, __ATOMIC_RELEASE);
        fc_capture_stop();
        fly = (FcFly){{0, 0, 0}, fly.speed_mul};
        return;
    }
    int f4 = ikb_foreground() && !menu_is_open() && ikb_down(KEY_F4);
    if (f4 && !f4_was) {   // F4 during a capture stops it (the panels are hidden then) and shows them again
        if (fc_capture_active()) fc_capture_stop();
        else freecam_ui_toggle();
    }
    f4_was = f4;
    if (fc_capture_active()) {   // smooth capture plays the sequence one frame per update; no flying, no keys
        fly.vel[0] = fly.vel[1] = fly.vel[2] = 0;
        fc_capture_tick();
        return;
    }
    if (!fc_keyboard_owned(1, freecam_suspended())) {   // a cutscene has the keys; the pose waits where it was
        fly.vel[0] = fly.vel[1] = fly.vel[2] = 0;
        return;
    }
    sequencer_keys();
    fc_player_tick(dt);   // the sequencer first: playback or a moved playhead may put the sequence camera on
    if (fc_player_playing()) {   // playback drives the view; flying waits
        fly.vel[0] = fly.vel[1] = fly.vel[2] = 0;
        FcPlayAim pa;
        fc_player_aim(&pa);   // the game thread turns toward the player only while the playing frame is undamped
        __atomic_store_n(&aim_player, lookat_play == FC_AIM_PLAYER && !(pa.damping > 0), __ATOMIC_RELEASE);
        live_follow.on = 0;   // after playback, the live aim starts on its target
        return;
    }
    FcPose p;
    freecam_get(&p);
    int home = ikb_foreground() && !menu_is_open() && ikb_down(KEY_HOME);
    if (home && !home_was) {   // Home: back to the game camera's own pose
        FcPose g;
        freecam_game_pose(&g);
        if (fc_pose_valid(&g)) p = g, fly = (FcFly){{0, 0, 0}, fly.speed_mul};
    }
    home_was = home;
    static int f5_was, f6_was, f7_was;   // freeze, game speed down, up
    int keys = ikb_foreground() && !menu_is_open();
    int f5 = keys && ikb_down(KEY_F5), f6 = keys && ikb_down(KEY_F6), f7 = keys && ikb_down(KEY_F7);
    if (f5 && !f5_was) freecam_set_freeze(!freeze), rt_log("freecam: game %s", freeze ? "frozen" : "running");
    if (f6 && !f6_was) freecam_set_speed(fc_speed_step(speed, -1)), rt_log("freecam: game speed x%.2f", speed);
    if (f7 && !f7_was) freecam_set_speed(fc_speed_step(speed, +1)), rt_log("freecam: game speed x%.2f", speed);
    f5_was = f5, f6_was = f6, f7_was = f7;
    fly_aimed(&p, &fly, &in, dt, &cfg);
    freecam_set(&p);
    fc_player_pose_changed(&p);   // auto-key
}

void freecam_set_freeze(int on) { freeze = on; }

void freecam_set_speed(double scale) {
    speed = scale < FC_SPEED_MIN ? FC_SPEED_MIN : scale > FC_SPEED_MAX ? FC_SPEED_MAX : scale;
}

double freecam_frame_step_scale(void) {
    return fc_step_scale(freecam_on(), freecam_suspended(), freeze, speed, 0, 0);
}

// Smooth capture (fc_capture.c): the frame hook's step and the patch page's step that the rest of the game reads
// (frame_rate.c frame_step_fixed: cloth, the UI, the 30 fps updates) both become dt.
void freecam_set_fixed_step(double dt) {
    fixed_step = dt > 0 ? dt : 0;
    frame_step_fixed(fixed_step);
}

// "freecam capture <frames> [fps] [blink|nowait]": a new sequence of that many frames from 10 units above the freecam,
// level, moving 4 units a frame along the view and turning 90 degrees, captured as "plan-capture-<n>" (n counts the
// plan's captures from 1); the line waits until the capture ends, or with nowait goes on at once (the next lines act
// during the capture). blink: the frames look down and level in turn instead, so a repeated or skipped frame shows
// in the pictures' brightness. time: the time of day is keyed too, from 06:00 on the first frame to 18:00 on the last.
// dof: the depth of field is keyed too, at full strength, its focus from 2 m on the first frame to 200 m on the last.
// lookat: the camera looks at the player on every frame (a look-at key 1 on the first). actor: every frame looks at
// the live freecam's picked actor ("freecam pickactor") with its damping ("freecam damping"), and the game thread logs
// each frame's aim ("freecam: capture aim <frame>: ...") so two captures can be compared. point: every frame looks at
// a keyed point that moves at a steady speed from 8 m left of the player's head (along X) to 8 m right of it, with
// the damping "freecam damping" set, the aim logged the same way: a target that moves the same in every capture.
static int plan_capture(const char *args) {
    static int started;
    if (started) {
        if (fc_capture_active() || fc_capture_writing()) return -1;   // the writers finish the last pictures first
        started = 0;
        rt_log("freecam: plan capture: %s%s%s", fc_capture_status(), fc_capture_error()[0] ? "; error: " : "",
               fc_capture_error());
        return 0;
    }
    int n = 0, rate = 30;
    char opt[16] = "";
    if (sscanf(args, "%d %d %15s", &n, &rate, opt) < 1 || n < 2 || (rate != 24 && rate != 30 && rate != 60) ||
        (opt[0] && strcmp(opt, "blink") && strcmp(opt, "nowait") && strcmp(opt, "time") && strcmp(opt, "dof") &&
         strcmp(opt, "lookat") && strcmp(opt, "actor") && strcmp(opt, "point"))) {
        rt_log("freecam: plan line \"freecam capture%s\" not understood "
               "(capture <frames> [24|30|60] [blink|nowait|time|dof|lookat|actor|point])", args);
        return 0;
    }
    FcPose a, b;
    freecam_get(&a);
    a.pitch = 0, a.pos[1] += 10;   // level and a little higher: the first frame differs from the view before it
    b = a;
    double f[3];
    fc_forward(a.yaw, 0, f);
    for (int i = 0; i < 3; i++) b.pos[i] += f[i] * 4 * (n - 1);
    b.yaw += 90;
    fc_doc_new(rate, 0, n);
    FcShot *sh = &fc_doc()->seq.shots[0];
    if (!strcmp(opt, "blink")) {
        for (int k = 0; k < n; k++) {
            FcPose q = a;
            q.pitch = k % 2 ? 0 : -80;
            fc_shot_key(sh, k, &q, FC_G_POSE);
        }
    } else {
        fc_shot_key(sh, 0, &a, FC_G_POSE);
        fc_shot_key(sh, n - 1, &b, FC_G_POSE);
    }
    if (!strcmp(opt, "time")) {
        FcCurve *tc = &fc_doc()->seq.time;
        fc_curve_insert(tc, 0, 360), fc_curve_insert(tc, n - 1, 1080);
    }
    if (!strcmp(opt, "dof")) {
        fc_curve_insert(&sh->ch[FC_FOCUS], 0, 2), fc_curve_insert(&sh->ch[FC_FOCUS], n - 1, 200);
        fc_curve_insert(&sh->ch[FC_DOF], 0, 1);
    }
    if (!strcmp(opt, "lookat")) fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_PLAYER);
    if (!strcmp(opt, "actor")) {
        fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_ACTOR), fc_curve_insert(&sh->ch[FC_DAMP], 0, aim.damping);
        sh->actor = aim.actor.handle, sh->actor_live = aim.actor.live, sh->actor_epoch = aim.actor.epoch;
        memcpy(sh->actor_last, aim.actor.last, sizeof sh->actor_last);
    }
    double head[3];
    if (!strcmp(opt, "point") && freecam_aim_target(FC_AIM_PLAYER, NULL, NULL, head)) {
        fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_POINT), fc_curve_insert(&sh->ch[FC_DAMP], 0, aim.damping);
        fc_curve_insert(&sh->ch[FC_PT_X], 0, head[0] - 8), fc_curve_insert(&sh->ch[FC_PT_X], n - 1, head[0] + 8);
        sh->ch[FC_PT_X].k[0].interp = FC_LINEAR;
        fc_curve_insert(&sh->ch[FC_PT_Y], 0, head[1]), fc_curve_insert(&sh->ch[FC_PT_Z], 0, head[2]);
    }
    cap_log = !strcmp(opt, "actor") || !strcmp(opt, "point");
    fc_seq_touch(&fc_doc()->seq);
    static int count;
    char name[32];
    snprintf(name, sizeof name, "plan-capture-%d", ++count);
    freecam_ui_capture(name);   // as the Record button: its outcome shows in the panel
    started = fc_capture_active();
    if (!started) rt_log("freecam: plan capture did not start: %s", fc_capture_error());
    if (!strcmp(opt, "nowait")) started = 0;
    return started ? -1 : 0;
}

static int plan_hhmm(const char *s, double *min) {
    unsigned h, m;
    if (sscanf(s, "%u:%u", &h, &m) != 2 || h > 23 || m > 59) return 0;
    *min = h * 60.0 + m;
    return 1;
}

// "freecam time <hh:mm>" sets the time of day (as the panel's time field), "freecam lock on|off" (its Lock), "freecam
// clock" logs the clock as the game thread last read it, and "freecam timekeys <hh:mm> <hh:mm> <frames>" makes a new
// sequence of that many frames whose time of day is keyed from the first time to the second (on into the next day
// when the second is earlier) and plays it once, waiting until it ends.
static int plan_time(const char *op, const char *args) {
    double a, b;
    if (!strcmp(op, "clock")) {
        uint32_t t = __atomic_load_n(&tod_now_packed, __ATOMIC_ACQUIRE);
        double now = ld(&tod_now), e = ld(&tod_entry);
        rt_log("freecam: plan clock: 0x%08x (%02u:%02u), time of day %.2f min, entry %.0f min, %s", t,
               (unsigned)fc_clock_minutes(t) / 60, (unsigned)fc_clock_minutes(t) % 60, now, e,
               freecam_time_locked() ? "locked" : "not locked");
        return 0;
    }
    if (!strcmp(op, "time") && plan_hhmm(args, &a)) {
        freecam_time_set(a);
        return 0;
    }
    if (!strcmp(op, "lock") && (!strcmp(args, "on") || !strcmp(args, "off"))) {
        if (!freecam_time_lock(!strcmp(args, "on"))) rt_log("freecam: plan lock: no clock to lock");
        return 0;
    }
    static int started;
    if (!strcmp(op, "timekeys")) {
        FcPlayer *pl = fc_player();
        if (started) {
            if (pl->playing) return -1;
            started = 0;
            rt_log("freecam: plan timekeys: played");
            return 0;
        }
        char ta[8], tb[8];
        int n = 0;
        if (sscanf(args, "%7s %7s %d", ta, tb, &n) != 3 || !plan_hhmm(ta, &a) || !plan_hhmm(tb, &b) || n < 2) {
            rt_log("freecam: plan line \"freecam timekeys %s\" not understood (timekeys <hh:mm> <hh:mm> <frames>)",
                   args);
            return 0;
        }
        fc_doc_new(30, 0, n);
        FcSeq *sq = &fc_doc()->seq;
        fc_curve_insert(&sq->time, 0, a), fc_curve_insert(&sq->time, n - 1, b < a ? b + 1440 : b);
        fc_seq_touch(sq);
        pl->loop = 0, pl->view_from_freecam = 0, pl->lock_view = 0;
        fc_player_goto(0);
        pl->playing = 1, pl->dir = 1;
        started = 1;
        rt_log("freecam: plan timekeys: %s to %s over %d frames", ta, tb, n);
        return -1;
    }
    rt_log("freecam: plan line \"freecam %s %s\" not understood", op, args);
    return 0;
}

// "freecam dof <focus> <strength>" turns the freecam's depth of field on with those (as the panel), "freecam dof off"
// turns it off; "freecam mode free|lookat|orbit [player|point]" sets the mode and target as the panel does; "freecam
// orbit <angle> [radius] [height]" puts the orbit there (as the mouse and wheel would); "freecam where" logs the
// camera, the player and how far the view points from the player's head; "freecam dofkeys <focus> <focus> <frames>" makes
// a new sequence of that many frames whose focus is keyed from the first distance to the second at full strength, and
// plays it once, waiting until it ends.
static int plan_aim(const char *op, const char *args) {
    FcAim a;
    freecam_aim_get(&a);
    if (!strcmp(op, "dof")) {
        double f, st;
        if (!strcmp(args, "off")) freecam_dof_set(&(FcDof){0, dof.focus, dof.strength});
        else if (sscanf(args, "%lf %lf", &f, &st) == 2) freecam_dof_set(&(FcDof){1, f, st});
        else rt_log("freecam: plan line \"freecam dof %s\" not understood (dof <focus> <strength> | off)", args);
        return 0;
    }
    if (!strcmp(op, "mode")) {
        char m[16] = "", t[16] = "";
        sscanf(args, "%15s %15s", m, t);
        int mode = !strcmp(m, "free") ? FC_MODE_FREE : !strcmp(m, "lookat") ? FC_MODE_LOOKAT
                 : !strcmp(m, "orbit") ? FC_MODE_ORBIT : -1;
        int target = !t[0] ? a.target : !strcmp(t, "player") ? FC_AIM_PLAYER : !strcmp(t, "point") ? FC_AIM_POINT
                   : !strcmp(t, "actor") ? FC_AIM_ACTOR : -1;
        if (mode < 0 || target < 0) {
            rt_log("freecam: plan line \"freecam mode %s\" not understood (mode free|lookat|orbit [player|point|actor])",
                   args);
            return 0;
        }
        a.mode = mode, a.target = target;
        freecam_aim_set(&a);
        rt_log("freecam: plan mode %s, target %s (orbit radius %.1f height %.1f angle %.1f)", m,
               a.target == FC_AIM_PLAYER ? "player" : a.target == FC_AIM_POINT ? "point" : "actor", aim.radius,
               aim.height, aim.angle);
        return 0;
    }
    if (!strcmp(op, "damping")) {
        char *end;
        double v = strtod(args, &end);
        if (end == args || *end) {
            rt_log("freecam: plan line \"freecam damping %s\" not understood (damping <0..1>)", args);
            return 0;
        }
        a.damping = v;
        freecam_aim_set(&a);
        rt_log("freecam: plan damping %.2f", aim.damping);
        return 0;
    }
    if (!strcmp(op, "pickat")) {   // a click on that place of the game picture (0..1 from its top left)
        static FcActor list[FC_ACTORS_MAX];
        static uint64_t asked_ns;
        double u, v, o[3], d[3];
        if (sscanf(args, "%lf %lf", &u, &v) != 2) {
            rt_log("freecam: plan line \"freecam pickat %s\" not understood (pickat <u> <v>)", args);
            return 0;
        }
        float rc[28];   // wait (up to a second) for the shown picture's camera, as a click in the panels has it
        uint64_t now = plat_now_ns();
        if (!asked_ns) asked_ns = now;
        if (!fc_capture_view(rc) && now - asked_ns < 1000000000ull) return -1;
        asked_ns = 0;
        int n = freecam_actors(list, FC_ACTORS_MAX), i = -1;
        if (freecam_view_ray(2 * u - 1, 1 - 2 * v, 16.0 / 9, o, d)) i = fc_pick_nearest(o, d, list, n);
        if (i < 0) rt_log("freecam: plan pickat %.2f %.2f: no character there", u, v);
        else freecam_pick_actor(&list[i]);
        return 0;
    }
    if (!strcmp(op, "pickactor")) {
        static FcActor list[FC_ACTORS_MAX];
        int n = freecam_actors(list, FC_ACTORS_MAX), i = -1;
        if (sscanf(args, "%d", &i) != 1 || i < 0 || i >= n) {
            rt_log("freecam: plan pickactor %s: no such actor (%d near the camera)", args, n);
            return 0;
        }
        freecam_pick_actor(&list[i]);
        return 0;
    }
    if (!strcmp(op, "orbit")) {
        int n = sscanf(args, "%lf %lf %lf", &a.angle, &a.radius, &a.height);
        if (n < 1) rt_log("freecam: plan line \"freecam orbit %s\" not understood (orbit <angle> [radius] [height])", args);
        else aim.angle = a.angle, aim.radius = fc_orbit_radius(a.radius, 0), aim.height = a.height;
        return 0;
    }
    if (!strcmp(op, "where")) {
        FcPose p;
        double pl[3], t[3], f[3], h;
        freecam_get(&p);
        int have = freecam_player_look(pl, &h);
        double off = NAN, d = NAN;
        if (have) {
            memcpy(t, pl, sizeof t), t[1] += h;
            double v[3] = {t[0] - p.pos[0], t[1] - p.pos[1], t[2] - p.pos[2]};
            d = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            fc_forward(p.yaw, p.pitch, f);
            double c = (f[0] * v[0] + f[1] * v[1] + f[2] * v[2]) / d;
            off = acos(c > 1 ? 1 : c < -1 ? -1 : c) / FC_DEG;
        }
        rt_log("freecam: plan where: camera %.2f %.2f %.2f yaw %.2f pitch %.2f; player %s %.2f %.2f %.2f, %.2f m away, "
               "view %.2f deg from the player's head; mode %d target %d; dof %s focus %.1f strength %.2f",
               p.pos[0], p.pos[1], p.pos[2], p.yaw, p.pitch, have ? "at" : "none", pl[0], pl[1], pl[2], d, off, aim.mode,
               aim.target, dof.on ? "on" : "off", dof.focus, dof.strength);
        if (aim.actor.handle) {   // the picked actor: as the panel's status says it, and how far the view is off it
            double at[3];
            int ok = freecam_aim_target(FC_AIM_ACTOR, aim.point, &aim.actor, at);
            double v[3] = {at[0] - p.pos[0], at[1] - p.pos[1], at[2] - p.pos[2]};
            double dl = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            fc_forward(p.yaw, p.pitch, f);
            double c = dl > 0 ? (f[0] * v[0] + f[1] * v[1] + f[2] * v[2]) / dl : 1;
            rt_log("freecam: plan where: actor %08x %s at %.2f %.2f %.2f, %.2f m away, view %.2f deg from it; damping "
                   "%.2f", aim.actor.handle, !ok ? "none" : aim.actor.live ? "tracking" : "lost", at[0], at[1], at[2],
                   dl, acos(c > 1 ? 1 : c < -1 ? -1 : c) / FC_DEG, aim.damping);
        }
        return 0;
    }
    static int started;
    if (!strcmp(op, "dofkeys")) {
        FcPlayer *pl = fc_player();
        if (started) {
            if (pl->playing) return -1;
            started = 0;
            rt_log("freecam: plan dofkeys: played");
            return 0;
        }
        double fa, fb;
        int n = 0;
        if (sscanf(args, "%lf %lf %d", &fa, &fb, &n) != 3 || n < 2) {
            rt_log("freecam: plan line \"freecam dofkeys %s\" not understood (dofkeys <focus> <focus> <frames>)", args);
            return 0;
        }
        fc_doc_new(30, 0, n);
        FcShot *sh = &fc_doc()->seq.shots[0];
        fc_curve_insert(&sh->ch[FC_FOCUS], 0, fa), fc_curve_insert(&sh->ch[FC_FOCUS], n - 1, fb);
        fc_curve_insert(&sh->ch[FC_DOF], 0, 1);
        fc_seq_touch(&fc_doc()->seq);
        pl->loop = 0, pl->view_from_freecam = 0, pl->lock_view = 0;
        fc_player_goto(0);
        pl->playing = 1, pl->dir = 1;
        started = 1;
        rt_log("freecam: plan dofkeys: focus %.1f to %.1f m over %d frames", fa, fb, n);
        return -1;
    }
    return 0;
}

// "freecam ghosts" makes a two-shot sequence around the player for the path preview (ui/freecam_ghosts.cpp): shot 1
// has six keys (frames 0, 12 ... 60) on an arc 6 m from the player's head on the camera's side, each looking at the
// head, its roll from -20 to 20 degrees and its FOV from 30 to 70, shown by the cut [0, 61); shot 2 two keys 10 m
// away on the far side, shown by the cut [61, 90). Key 3 is selected, lock camera to view is off and the playhead is on
// frame 30.
// "freecam view key <n>" puts the freecam on shot 1's key n; "freecam view <right> <up> <back> [roll]" at that offset
// from the player's head (back along the line from the head to the freecam when the sequence was made, right of it),
// looking at the head; "freecam play" plays the sequence once from its start and goes on at once.
static double gh_head[3], gh_dir[3];   // the player's head and the level direction from it to the camera
static int plan_ghosts(const char *op, const char *args) {
    FcPlayer *pl = fc_player();
    FcSeq *sq = &fc_doc()->seq;
    if (!strcmp(op, "play")) {
        pl->loop = 0, pl->view_from_freecam = 0, pl->lock_view = 0;
        fc_player_goto(sq->start);
        pl->playing = 1, pl->dir = 1;
        return 0;
    }
    FcPose c;
    freecam_get(&c);
    if (!strcmp(op, "ghosts")) {
        if (!freecam_aim_target(FC_AIM_PLAYER, NULL, NULL, gh_head)) {
            rt_log("freecam: plan ghosts: no player");
            return 0;
        }
        double dx = c.pos[0] - gh_head[0], dz = c.pos[2] - gh_head[2], l = sqrt(dx * dx + dz * dz);
        gh_dir[0] = l > 1e-6 ? dx / l : 0, gh_dir[1] = 0, gh_dir[2] = l > 1e-6 ? dz / l : 1;
        double base = atan2(gh_dir[0], gh_dir[2]) / FC_DEG;
        fc_doc_new(30, 0, 90);
        fc_seq_add_shot(sq, "Shot 2");
        fc_seq_cut_set(sq, 0, 0, 61);
        fc_seq_add_cut(sq, (FcCut){61, 90, 1, 0, ""});
        for (int k = 0; k < 8; k++) {
            int s2 = k >= 6;
            double a = (s2 ? 150 + 60 * (k - 6) : -75 + 30 * k) + base, r = s2 ? 10 : 6;
            FcPose q = {{gh_head[0] + r * sin(a * FC_DEG), gh_head[1] + (s2 ? 3 : 1 + 0.3 * k),
                         gh_head[2] + r * cos(a * FC_DEG)}, 0, 0, s2 ? 0 : (k - 2.5) * 8, s2 ? 40 : 30 + 8 * k};
            fc_look_at(q.pos, gh_head, &q.yaw, &q.pitch);
            fc_shot_key(&sq->shots[s2], s2 ? 29 * (k - 6) : 12 * k, &q, FC_G_POSE);
        }
        if (strstr(args, "aim")) {   // shot 1 looks at the player, damped, so its path markers show the trailing aim
            fc_curve_insert(&sq->shots[0].ch[FC_LOOKAT], 0, FC_AIM_PLAYER);
            fc_curve_insert(&sq->shots[0].ch[FC_DAMP], 0, 0.8);
        }
        fc_seq_touch(sq);
        for (int ch = 0; ch < FC_SHOT_CH; ch++) {
            FcCurve *cv = &sq->shots[0].ch[ch];
            for (int i = 0; i < cv->n; i++) cv->k[i].sel = cv->k[i].f == 24;   // key 3
        }
        pl->lock_view = 0, pl->edit_shot = 0;
        fc_player_goto(30);
        rt_log("freecam: plan ghosts: around the player's head at %.1f %.1f %.1f", gh_head[0], gh_head[1], gh_head[2]);
        return 0;
    }
    int n;
    double rt, up, back, roll = 0;
    if (sscanf(args, "key %d", &n) == 1 && n >= 1 && n <= 6) {
        FcEval e;
        memset(&e, 0, sizeof e);
        fc_shot_eval(&sq->shots[0], 12 * (n - 1), &e);
        e.shot = 0;
        if (fc_player_pose(&e, &c)) freecam_set(&c);
        rt_log("freecam: plan view key %d: %.2f %.2f %.2f yaw %.2f pitch %.2f roll %.2f fov %.2f", n, c.pos[0], c.pos[1],
               c.pos[2], c.yaw, c.pitch, c.roll, c.fov);
        return 0;
    }
    if (sscanf(args, "%lf %lf %lf %lf", &rt, &up, &back, &roll) >= 3) {
        double side[3] = {-gh_dir[2], 0, gh_dir[0]};   // right of someone at the head looking along gh_dir
        for (int i = 0; i < 3; i++) c.pos[i] = gh_head[i] + gh_dir[i] * back + side[i] * rt + (i == 1 ? up : 0);
        fc_look_at(c.pos, gh_head, &c.yaw, &c.pitch);
        c.roll = roll;
        freecam_set(&c);
        return 0;
    }
    rt_log("freecam: plan line \"freecam view %s\" not understood (view key <1-6> | view <right> <up> <back> [roll])",
           args);
    return 0;
}

// "freecam actors" logs the characters the game thread last published (freecam_actors): their count, then each one's
// handle, position, look height and distance from the camera and from the player.
static int plan_actors(void) {
    static FcActor a[FC_ACTORS_MAX];
    FcPose p;
    double pl[3] = {0, 0, 0};
    freecam_get(&p);
    int have = freecam_player_pos(pl), n = freecam_actors(a, FC_ACTORS_MAX);
    rt_log("freecam: actors: %d (epoch %u); the scan took %.1f us on average, %.1f us at most, over %llu updates", n,
           freecam_actors_epoch(), scan_count ? scan_ns / 1e3 / scan_count : 0.0, scan_max_ns / 1e3,
           (unsigned long long)scan_count);
    scan_ns = scan_max_ns = scan_count = 0;
    for (int i = 0; i < n; i++) {
        double dc = 0, dp = 0;
        for (int j = 0; j < 3; j++) {
            dc += (a[i].pos[j] - p.pos[j]) * (a[i].pos[j] - p.pos[j]);
            dp += (a[i].pos[j] - pl[j]) * (a[i].pos[j] - pl[j]);
        }
        if (have) rt_log("freecam: actor %08x at %.2f %.2f %.2f height %.1f, %.2f m from the camera, %.2f m from the player",
                         a[i].handle, a[i].pos[0], a[i].pos[1], a[i].pos[2], a[i].height, sqrt(dc), sqrt(dp));
        else rt_log("freecam: actor %08x at %.2f %.2f %.2f height %.1f, %.2f m from the camera, no player", a[i].handle,
                    a[i].pos[0], a[i].pos[1], a[i].pos[2], a[i].height, sqrt(dc));
    }
    return 0;
}

// "freecam reload" saves the open sequence to <profile>/freecam/plan-reload.json and loads it back, as the panel's
// Save and Load do (actor targets come back lost); "freecam record <name>" captures the open sequence under that name
// as the Record button does, waiting until it ends, logging each frame's aim as "freecam capture ... actor" does, and
// logs its outcome or why it did not start.
static int plan_doc(const char *args) {
    static int started;
    if (!strcmp(args, "reload")) {
        const RtConfig *c = rt_config();
        char dir[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 32], err[128];
        snprintf(dir, sizeof dir, "%s/freecam", c && c->profile && c->profile[0] ? c->profile : rt_default_profile);
        plat_file_mkdir_p(dir);
        snprintf(path, sizeof path, "%s/plan-reload.json", dir);
        if (fc_doc_save(path) || fc_doc_load(path, err, sizeof err))
            rt_log("freecam: plan reload: could not save and load %s", path);
        else rt_log("freecam: plan reload: %s saved and loaded", path);
        return 0;
    }
    if (started) {
        if (fc_capture_active() || fc_capture_writing()) return -1;
        started = 0;
        rt_log("freecam: plan record: %s", fc_capture_status());
        return 0;
    }
    cap_log = 1;   // each frame's aim, to compare with another capture of the same sequence
    freecam_ui_capture(args + 7);
    started = fc_capture_active();
    if (!started) rt_log("freecam: plan record did not start: %s", fc_capture_error());
    return started ? -1 : 0;
}

// "freecam probe <u> <v>" asks for the depth under that place of the game picture (fc_depth.c; 0..1 from its top left), waits
// for the answer (up to PROBE_NS) and logs "freecam: probe: x y z", "freecam: probe: sky" or "freecam: probe: none",
// then a detail line: the point's distance from the freecam's camera and, along the same line from the camera, the
// distance to the level plane at the player's feet (what a probe of flat ground near the player should give).
#define PROBE_NS 3000000000ull
static int plan_probe(const char *args) {
    static uint64_t asked_ns;
    double u, v, p[3];
    if (sscanf(args, "%lf %lf", &u, &v) != 2) {
        rt_log("freecam: plan line \"freecam probe %s\" not understood (probe <u> <v>)", args);
        return 0;
    }
    fc_depth_ask(u, v);   // again each frame while waiting: the replay copies only while asked
    uint64_t now = plat_now_ns();
    if (!asked_ns) asked_ns = now;
    int r = fc_depth_result(p);
    if (r < 0 && now - asked_ns < PROBE_NS) return -1;
    asked_ns = 0;
    if (r <= 0) {
        rt_log("freecam: probe: %s", r ? "none" : "sky");
        return 0;
    }
    rt_log("freecam: probe: %.3f %.3f %.3f", p[0], p[1], p[2]);
    FcPose c;
    double pl[3], d[3];
    freecam_get(&c);
    for (int i = 0; i < 3; i++) d[i] = p[i] - c.pos[i];
    double dist = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), plane = NAN;
    int have = freecam_player_pos(pl);
    if (have && dist > 0 && d[1] != 0) plane = (pl[1] - c.pos[1]) / d[1] * dist;
    rt_log("freecam: probe detail: %.3f m from the camera at %.2f %.2f %.2f; the plane y = %.3f (player's feet) %.3f m "
           "along the same line", dist, c.pos[0], c.pos[1], c.pos[2], have ? pl[1] : NAN, plane);
    return 0;
}

// "freecam point <x> <y> <z>" puts the live look-at point there, as the panel's Point X/Y/Z fields do; "freecam stick
// <u> <v>" as a drag of the point gizmo's ring with Stick to surface on, let go at that place of the game picture (0..1
// from its top left): waits for the depth there (up to PROBE_NS) and moves the point onto it, logging "freecam: stick:
// x y z", or "freecam: stick: sky" / "none" and leaves the point where it is (ui/freecam_ghosts.cpp
// freecam_gizmo_frame). Both auto-key as the gizmo does (fc_player.c fc_player_point_changed). "freecam stick
// on|off" is the panel's Stick to surface toggle. "freecam gizmo x|y|z|ring <dx> <dy> [esc]" drags the gizmo with
// real mouse events (ui/freecam_ghosts.cpp freecam_gizmo_test): grab the arrow or the ring, move by dx, dy picture
// widths and heights, Esc first when asked, let go; it waits for the log line
// "freecam: gizmo test <part>: point x y z".
#define GIZMO_NS 10000000000ull   // a gizmo test drag takes about 60 frames
static int plan_point(const char *op, const char *args) {
    static uint64_t asked_ns;
    static int dragging;
    static uint64_t drag_ns;
    FcAim a;
    freecam_aim_get(&a);
    double p[3];
    if (!strcmp(op, "gizmo")) {
        if (dragging) {   // the drag runs from the panels' layout: without it (panels hidden) give up in time
            if (freecam_gizmo_test_busy() && plat_now_ns() - drag_ns < GIZMO_NS) return -1;
            if (freecam_gizmo_test_busy()) {
                freecam_gizmo_test(-1, 0, 0, 0);
                rt_log("freecam: gizmo test: no gizmo frame in %llu s (are the panels shown?), gave up",
                       (unsigned long long)(GIZMO_NS / 1000000000ull));
            }
            dragging = 0;
            return 0;
        }
        char part[8] = "", esc[8] = "";
        double dx, dy;
        static const char *const parts[] = {"x", "y", "z", "ring"};
        int i = 4;
        if (sscanf(args, "%7s %lf %lf %7s", part, &dx, &dy, esc) >= 3)
            for (i = 0; i < 4 && strcmp(part, parts[i]); i++) {}
        if (i == 4 || (esc[0] && strcmp(esc, "esc"))) {
            rt_log("freecam: plan line \"freecam gizmo %s\" not understood (gizmo x|y|z|ring <dx> <dy> [esc])", args);
            return 0;
        }
        freecam_gizmo_test(i, dx, dy, esc[0] != 0);
        dragging = 1, drag_ns = plat_now_ns();
        return -1;
    }
    if (!strcmp(op, "stick") && (!strcmp(args, "on") || !strcmp(args, "off"))) {   // the panel's toggle
        freecam_gizmo_stick(!strcmp(args, "on"));
        rt_log("freecam: plan stick to surface %s", args);
        return 0;
    }
    if (!strcmp(op, "point")) {
        if (sscanf(args, "%lf %lf %lf", &p[0], &p[1], &p[2]) != 3) {
            rt_log("freecam: plan line \"freecam point %s\" not understood (point <x> <y> <z>)", args);
            return 0;
        }
    } else {
        double u, v;
        if (sscanf(args, "%lf %lf", &u, &v) != 2) {
            rt_log("freecam: plan line \"freecam stick %s\" not understood (stick <u> <v>)", args);
            return 0;
        }
        fc_depth_ask(u, v);   // again each frame while waiting, as the gizmo's drag asks each frame
        uint64_t now = plat_now_ns();
        if (!asked_ns) asked_ns = now;
        int r = fc_depth_result(p);
        if (r < 0 && now - asked_ns < PROBE_NS) return -1;
        asked_ns = 0;
        if (r <= 0) {
            rt_log("freecam: stick: %s; the point stays at %.3f %.3f %.3f", r ? "none" : "sky", a.point[0], a.point[1],
                   a.point[2]);
            return 0;
        }
        rt_log("freecam: stick: %.3f %.3f %.3f", p[0], p[1], p[2]);
    }
    memcpy(a.point, p, sizeof a.point);
    freecam_aim_set(&a);
    fc_player_point_changed();
    rt_log("freecam: plan point %.3f %.3f %.3f (target %s)", aim.point[0], aim.point[1], aim.point[2],
           aim.target == FC_AIM_POINT ? "point" : "not the point");
    return 0;
}

// Test plan lines (docs/testing.md): "freecam on" turns the freecam on and waits until it is, asking again each second
// (a request lapses after ON_WAIT_NS without a game camera), up to 10 times; "freecam off" turns it off; "freecam
// panels" shows or hides the panels (F4); "freecam freeze on|off" as F5; "freecam speed <x>" sets the game speed as
// F6 / F7 do; "freecam capture" as plan_capture says; the
// time of day's lines as plan_time says; the depth of field's, look-at's and orbit's as plan_aim says; the
// characters' as plan_actors says; the depth probe's as plan_probe says; the look-at point's as plan_point says;
// the path preview's as plan_ghosts says.
static int plan_freecam(const char *args, uint64_t frame) {
    (void)frame;
    static uint64_t asked_ns;
    static int tries;
    if (!strcmp(args, "panels")) {
        freecam_ui_toggle();
        return 1;
    }
    if (!strncmp(args, "capture", 7) && (!args[7] || args[7] == ' ')) return plan_capture(args + 7);
    if (!strcmp(args, "freeze on") || !strcmp(args, "freeze off")) {   // as F5
        freecam_set_freeze(!strcmp(args, "freeze on"));
        return 0;
    }
    if (!strncmp(args, "speed ", 6)) {   // as F6 / F7, to any speed they reach (clamped)
        char *end;
        double v = strtod(args + 6, &end);
        if (end == args + 6 || *end) rt_log("freecam: plan speed \"%s\" is not a number", args + 6);
        else freecam_set_speed(v), rt_log("freecam: plan speed: game speed x%.2f", speed);
        return 0;
    }
    static const char *const time_ops[] = {"time", "lock", "clock", "timekeys"};
    for (size_t i = 0; i < sizeof time_ops / sizeof *time_ops; i++) {
        size_t n = strlen(time_ops[i]);
        if (!strncmp(args, time_ops[i], n) && (!args[n] || args[n] == ' '))
            return plan_time(time_ops[i], args[n] ? args + n + 1 : "");
    }
    static const char *const aim_ops[] = {"dofkeys", "dof", "mode", "orbit", "where", "damping", "pickactor", "pickat"};
    for (size_t i = 0; i < sizeof aim_ops / sizeof *aim_ops; i++) {
        size_t n = strlen(aim_ops[i]);
        if (!strncmp(args, aim_ops[i], n) && (!args[n] || args[n] == ' '))
            return plan_aim(aim_ops[i], args[n] ? args + n + 1 : "");
    }
    if (!strcmp(args, "actors")) return plan_actors();
    if (!strcmp(args, "reload") || !strncmp(args, "record ", 7)) return plan_doc(args);
    if (!strncmp(args, "probe ", 6)) return plan_probe(args + 6);
    if (!strncmp(args, "point ", 6) || !strncmp(args, "stick ", 6) || !strncmp(args, "gizmo ", 6))
        return plan_point(args[0] == 'g' ? "gizmo" : args[1] == 'o' ? "point" : "stick", args + 6);
    static const char *const ghost_ops[] = {"ghosts", "view", "play"};
    for (size_t i = 0; i < sizeof ghost_ops / sizeof *ghost_ops; i++) {
        size_t n = strlen(ghost_ops[i]);
        if (!strncmp(args, ghost_ops[i], n) && (!args[n] || args[n] == ' '))
            return plan_ghosts(ghost_ops[i], args[n] ? args + n + 1 : "");
    }
    if (!strcmp(args, "off")) {
        if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != ST_OFF) freecam_toggle();
        return 1;
    }
    if (strcmp(args, "on")) {
        rt_log("freecam: plan line \"freecam %s\" not understood "
               "(on, off, panels, freeze, speed, capture, time, lock, clock, timekeys, dof, dofkeys, mode, orbit, where, "
               "damping, pickactor, pickat, actors, reload, record, probe, point, stick, gizmo, ghosts, view, play)",
               args);
        return 0;
    }
    if (freecam_on()) {
        asked_ns = 0, tries = 0;
        return 0;
    }
    uint64_t now = plat_now_ns();
    if (asked_ns && now - asked_ns < 1000000000ull) return -1;
    if (tries++ == 10) {
        rt_log("freecam: plan line \"freecam on\": no game camera, gave up");
        asked_ns = 0, tries = 0;
        return 0;
    }
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) == ST_OFF) freecam_toggle();
    asked_ns = now;
    return -1;
}

void freecam_test_init(void) {
    if (TEST_HOOKS_ON()) test_plan_op("freecam", plan_freecam);
}
