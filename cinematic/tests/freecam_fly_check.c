// cinematic/runtime/freecam_fly.h without the game: the freecam pose <-> the game's set-look-at arguments, pose validation, and
// (Tasks 5 to 7) flight, the keyboard gate and the frame step rule. Each test prints its name; any failure exits 1.
// cinematic/tests/freecam_fly_test.py compiles and runs it.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fc_math.h"
#include "freecam_fly.h"

static int fails;

#define NEAR(a, b, eps) near_(#a, (double)(a), (double)(b), eps, __LINE__)
static void near_(const char *what, double a, double b, double eps, int line) {
    if (!(fabs(a - b) <= eps)) {
        printf("  FAIL line %d: %s = %.6f, want %.6f\n", line, what, a, b);
        fails++;
    }
}
#define TRUE(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static FcPose pose(double x, double y, double z, double yaw, double pitch, double roll, double fov) {
    FcPose p = {{x, y, z}, yaw, pitch, roll, fov};
    return p;
}

static void test_lookat_forward(void) {
    puts("test_lookat_forward");
    float eye[3], tgt[3], roll;
    fc_pose_to_lookat(&(FcPose){{0, 0, 0}, 0, 0, 0, 40}, 10, eye, tgt, &roll);
    NEAR(tgt[0], 0, 1e-5); NEAR(tgt[1], 0, 1e-5); NEAR(tgt[2], 10, 1e-5);   // yaw 0 looks along +Z
    FcPose p = pose(1, 2, 3, 90, 0, 0, 40);
    fc_pose_to_lookat(&p, 10, eye, tgt, &roll);
    NEAR(eye[0], 1, 1e-5); NEAR(eye[1], 2, 1e-5); NEAR(eye[2], 3, 1e-5);
    NEAR(tgt[0], 11, 1e-4); NEAR(tgt[1], 2, 1e-4); NEAR(tgt[2], 3, 1e-4);   // positive yaw turns toward +X
    p = pose(0, 0, 0, 0, 30, 0, 40);
    fc_pose_to_lookat(&p, 10, eye, tgt, &roll);
    NEAR(tgt[1], 5, 1e-4); NEAR(tgt[2], 10 * cos(30 * M_PI / 180), 1e-4);   // positive pitch looks up
}

static void test_lookat_roundtrip(void) {
    puts("test_lookat_roundtrip");
    for (int yaw = -170; yaw <= 180; yaw += 35)
        for (int pitch = -80; pitch <= 80; pitch += 20) {
            FcPose p = pose(-3954.9, 21.1, 7067.9, yaw, pitch, 12.5, 55), q;
            float eye[3], tgt[3], roll;
            fc_pose_to_lookat(&p, FC_TARGET_DIST, eye, tgt, &roll);
            fc_lookat_to_pose(eye, tgt, roll, 55, &q);
            NEAR(q.pos[0], p.pos[0], 1e-2); NEAR(q.pos[1], p.pos[1], 1e-2); NEAR(q.pos[2], p.pos[2], 1e-2);
            NEAR(fc_angle_diff(q.yaw, p.yaw), 0, 1e-2); NEAR(q.pitch, p.pitch, 1e-2);
            NEAR(q.roll, p.roll, 1e-4); NEAR(q.fov, 55, 1e-9);
        }
}

static void test_pose_valid(void) {
    puts("test_pose_valid");
    TRUE(fc_pose_valid(&(FcPose){{1, 2, 3}, 10, 20, 0, 40}));
    TRUE(!fc_pose_valid(&(FcPose){{NAN, 2, 3}, 10, 20, 0, 40}));
    TRUE(!fc_pose_valid(&(FcPose){{1, 2, 3}, INFINITY, 20, 0, 40}));
    TRUE(!fc_pose_valid(&(FcPose){{1, 2, 3}, 10, 20, 0, 2}));        // fov below 5
    TRUE(!fc_pose_valid(&(FcPose){{1, 2, 3}, 10, 20, 0, 121}));      // fov above 120
    TRUE(!fc_pose_valid(&(FcPose){{1, 2e7, 3}, 10, 20, 0, 40}));     // far outside any map
}

static void test_pose_sanitize(void) {
    puts("test_pose_sanitize");
    FcPose p = pose(0, 0, 0, 370, 95, 0, 200);
    fc_pose_sanitize(&p);
    NEAR(p.yaw, 10, 1e-9); NEAR(p.pitch, 89, 1e-9); NEAR(p.fov, 120, 1e-9);
    p = pose(0, 0, 0, -190, -95, 0, 1);
    fc_pose_sanitize(&p);
    NEAR(p.yaw, 170, 1e-9); NEAR(p.pitch, -89, 1e-9); NEAR(p.fov, 5, 1e-9);
}

// Flight: n steps of dt with the same input.
static void fly(FcPose *p, FcFly *s, const FcFlyInput *in, int n, double dt) {
    FcFlyCfg cfg = {8, 1, 1000};
    for (int i = 0; i < n; i++) fc_fly_step(p, s, in, dt, &cfg);
}

static void test_fly_forward(void) {
    puts("test_fly_forward");
    FcPose p = pose(0, 0, 0, 0, 0, 0, 40);
    FcFly s = FC_FLY_INIT;
    fly(&p, &s, &(FcFlyInput){.fwd = 1}, 60, 1 / 60.0);   // 1 s at 8 units/s along +Z
    NEAR(p.pos[2], 8, 0.2); NEAR(p.pos[0], 0, 1e-6); NEAR(p.pos[1], 0, 1e-6);
    p = pose(0, 0, 0, 90, 0, 0, 40), s = (FcFly)FC_FLY_INIT;
    fly(&p, &s, &(FcFlyInput){.fwd = 1}, 60, 1 / 60.0);
    NEAR(p.pos[0], 8, 0.2); NEAR(p.pos[2], 0, 1e-6);       // yaw 90 flies along +X
    p = pose(0, 0, 0, 0, 0, 0, 40), s = (FcFly)FC_FLY_INIT;
    fly(&p, &s, &(FcFlyInput){.right = 1}, 60, 1 / 60.0);
    NEAR(p.pos[0], -8, 0.2);                                 // right of a camera facing +Z is -X
}

static void test_fly_up_ignores_pitch(void) {
    puts("test_fly_up_ignores_pitch");
    FcPose p = pose(0, 0, 0, 30, 45, 0, 40);
    FcFly s = FC_FLY_INIT;
    fly(&p, &s, &(FcFlyInput){.up = 1}, 60, 1 / 60.0);
    NEAR(p.pos[1], 8, 0.2); NEAR(p.pos[0], 0, 1e-6); NEAR(p.pos[2], 0, 1e-6);
}

static void test_fly_speed_keys(void) {
    puts("test_fly_speed_keys");
    FcPose p = pose(0, 0, 0, 0, 0, 0, 40);
    FcFly s = FC_FLY_INIT;
    fly(&p, &s, &(FcFlyInput){.fwd = 1, .fast = 1}, 60, 1 / 60.0);
    NEAR(p.pos[2], 32, 0.8);                                 // Shift: x4
    p = pose(0, 0, 0, 0, 0, 0, 40), s = (FcFly)FC_FLY_INIT;
    fly(&p, &s, &(FcFlyInput){.wheel = 2}, 1, 1 / 60.0);     // two notches up: x1.25^2
    NEAR(s.speed_mul, 1.5625, 1e-9);
    fly(&p, &s, &(FcFlyInput){.wheel = -1000}, 1, 1 / 60.0);
    NEAR(s.speed_mul, 0.01, 1e-9);                           // clamped
}

static void test_fly_look_and_limits(void) {
    puts("test_fly_look_and_limits");
    FcPose p = pose(0, 0, 0, 0, 0, 0, 40);
    FcFly s = FC_FLY_INIT;
    fly(&p, &s, &(FcFlyInput){.look_dx = 10}, 1, 1 / 60.0);
    TRUE(p.yaw < 0);                                         // mouse right turns right
    fly(&p, &s, &(FcFlyInput){.look_dy = -1e9}, 1, 1 / 60.0);
    NEAR(p.pitch, 89, 1e-9);                                 // mouse up looks up, clamped
    fly(&p, &s, &(FcFlyInput){.fov_in = 1}, 6000, 1 / 60.0);
    NEAR(p.fov, 5, 1e-9);
    fly(&p, &s, &(FcFlyInput){.fov_out = 1}, 6000, 1 / 60.0);
    NEAR(p.fov, 120, 1e-9);
    fly(&p, &s, &(FcFlyInput){.roll_r = 1}, 60, 1 / 60.0);
    TRUE(p.roll > 0);
    fly(&p, &s, &(FcFlyInput){.roll_reset = 1}, 1, 1 / 60.0);
    NEAR(p.roll, 0, 1e-9);
    TRUE(fc_pose_valid(&p));
}

static void test_fly_stops(void) {
    puts("test_fly_stops");
    FcPose p = pose(0, 0, 0, 0, 0, 0, 40);
    FcFly s = FC_FLY_INIT;
    FcFlyCfg cfg = {8, 1, 8};
    for (int i = 0; i < 60; i++) fc_fly_step(&p, &s, &(FcFlyInput){.fwd = 1}, 1 / 60.0, &cfg);
    for (int i = 0; i < 60; i++) fc_fly_step(&p, &s, &(FcFlyInput){0}, 1 / 60.0, &cfg);   // keys released (or focus lost)
    TRUE(fabs(s.vel[0]) + fabs(s.vel[1]) + fabs(s.vel[2]) < 0.01);
}

static void test_want_expiry(void) {
    puts("test_want_expiry");
    // the frame's clock reading can come before the request's own (F3 is handled after it): never expired
    TRUE(!fc_want_expired(1000, 1500, 500000000ull));
    TRUE(!fc_want_expired(1000 + 400000000ull, 1000, 500000000ull));
    TRUE(fc_want_expired(1000 + 600000000ull, 1000, 500000000ull));
}

static void test_kb_gate(void) {
    puts("test_kb_gate");
    int latched = 0;
    TRUE(fc_kb_gate(&latched, 0, 1));    // normal play: keys reach the game
    TRUE(!fc_kb_gate(&latched, 1, 0));   // freecam on: never
    TRUE(!fc_kb_gate(&latched, 1, 1));
    TRUE(!fc_kb_gate(&latched, 0, 1));   // off with W still held: not until every key is up
    TRUE(!fc_kb_gate(&latched, 0, 1));
    TRUE(fc_kb_gate(&latched, 0, 0));    // released: back to the game
    TRUE(fc_kb_gate(&latched, 0, 1));    // and new presses count again
}

static void test_step_scale(void) {
    puts("test_step_scale");
    NEAR(fc_step_scale(1, 0, 1, 1, 0, 1 / 60.0), FC_FREEZE_SCALE, 1e-12);   // frozen: tiny, never 0
    TRUE(fc_step_scale(1, 0, 1, 1, 0, 1 / 60.0) > 0);
    TRUE(FC_FREEZE_SCALE < FC_SPEED_MIN);
    NEAR(fc_step_scale(1, 1, 1, 0.5, 0, 1 / 60.0), 1, 1e-12);      // a cutscene: the game's own step, freeze or not
    NEAR(fc_step_scale(0, 0, 1, 0.5, 0, 1 / 60.0), 1, 1e-12);      // freecam off
    NEAR(fc_step_scale(1, 0, 0, 0.5, 0, 1 / 60.0), 0.5, 1e-12);
    NEAR(fc_step_scale(1, 0, 0, 5, 0, 1 / 60.0), 2.0, 1e-12);      // clamped
    NEAR(fc_step_scale(1, 0, 0, 0.01, 0, 1 / 60.0), 0.05, 1e-12);
    // capture mode (Plan 3): the game advances exactly fixed_dt whatever the frame took
    NEAR(fc_step_scale(1, 0, 0, 1, 1 / 30.0, 1 / 60.0), 2, 1e-9);
    NEAR(fc_step_scale(1, 0, 0, 1, 1 / 30.0, 1 / 20.0), 2 / 3.0, 1e-9);
    NEAR(fc_step_scale(1, 0, 0, 1, 1 / 30.0, 1 / 5.0), 1 / 6.0, 1e-9);
    NEAR(fc_step_scale(1, 0, 1, 1, 1 / 30.0, 1 / 60.0), FC_FREEZE_SCALE, 1e-12);   // freeze wins over capture
}

static void test_speed_steps(void) {
    puts("test_speed_steps");
    NEAR(fc_speed_step(1, +1), 2, 1e-12);
    NEAR(fc_speed_step(2, +1), 2, 1e-12);       // top
    NEAR(fc_speed_step(1, -1), 0.5, 1e-12);
    NEAR(fc_speed_step(0.05, -1), 0.05, 1e-12); // bottom
    NEAR(fc_speed_step(0.3, -1), 0.25, 1e-12);  // a value between steps goes to the next one down
}

// The game clock's packed time (runtime/day_length.h layout): only the minute and hour bits change
static void test_clock_pack(void) {
    puts("test_clock_pack");
    const uint32_t xs[] = {0, 0xFFFFFFFFu, 0x0025A03Fu, 0x12345678u, 1u << 17 | 7};
    for (size_t i = 0; i < sizeof xs / sizeof *xs; i++) {
        uint32_t x = xs[i], v = fc_clock_pack(x, 1110);   // 18:30
        NEAR(fc_clock_minutes(v), 1110, 0);
        TRUE((v & 63) == (x & 63));                   // bits 0-5: the game's own
        TRUE((v >> 17) == (x >> 17));                 // the day count
        TRUE(((v >> 12) & 31) == 18 && ((v >> 6) & 63) == 30);
        NEAR(fc_clock_minutes(fc_clock_pack(x, 0)), 0, 0);
        TRUE((fc_clock_pack(x, 0) & ~(0x7FFu << 6)) == (x & ~(0x7FFu << 6)));
        uint32_t last = fc_clock_pack(x, 1439);
        TRUE(((last >> 12) & 31) == 23 && ((last >> 6) & 63) == 59 && (last >> 17) == (x >> 17));
    }
    NEAR(fc_clock_minutes(fc_clock_pack(0, 1110.75)), 1110, 0);   // the part of a minute is the float's
    NEAR(fc_clock_minutes(fc_clock_pack(0, 1440 + 61)), 61, 0);   // unwrapped sequence minutes wrap into the day
    NEAR(fc_clock_minutes(fc_clock_pack(0, -1)), 1439, 0);
    NEAR(fc_clock_minutes(fc_clock_pack(0, -1e-9)), 1439, 0);
    NEAR(fc_clock_minutes(fc_clock_pack(0, -1e-14)), 1439, 0);    // never hour 24 (1440 - 1e-14 rounds to 1440)
    TRUE(fc_clock_pack(0x12345678u, NAN) == 0x12345678u);         // no time: unchanged
    NEAR(fc_clock_float(1110.5), 1110.5 * 30, 1e-9);              // the float: hour * 1800 + minute * 30, smooth
    NEAR(fc_clock_float(1440 + 30), 900, 1e-9);
}

// Saved on entry, packed over and over across midnight, restored: the saved value bit for bit (Review Focus 2)
static void test_clock_restore(void) {
    puts("test_clock_restore");
    uint32_t saved = 5u << 17 | 22u << 12 | 41u << 6 | 0x2A, v = saved;
    for (double m = 1430; m < 1450; m += 0.4) v = fc_clock_pack(v, m);   // 23:50 to 00:10, as a keyed playback
    TRUE((v >> 17) == 5);                                                // crossing midnight is not a new day
    v = fc_clock_pack(v, 1439), v = fc_clock_pack(v, 0);
    TRUE(v != saved);
    v = saved;   // the exit's write
    TRUE(v == saved && fc_clock_pack(v, fc_clock_minutes(v)) == saved);
}

// Keying the time of day: the unwrapped curve's value nearest the time it has there, so 01:00 after 23:00 runs on
static void test_time_near(void) {
    puts("test_time_near");
    NEAR(fc_time_near(60, 1380), 1500, 1e-9);     // 01:00 keyed where the curve says 23:00: the next day's
    NEAR(fc_time_near(1380, 1500), 1380, 1e-9);   // 23:00 where it says 25:00: back an hour, not on 22
    NEAR(fc_time_near(480, 360), 480, 1e-9);
    NEAR(fc_time_near(1380, 0), -60, 1e-9);
    NEAR(fc_time_near(600, 3000), 3480, 1e-9);
}

// The entry time: taken on the first readable update, written back at the end only when the freecam wrote the clock,
// the clock reads, and no save loaded in between (Important 1 of the review: another save's day count must never be
// written into the current one)
static void test_clock_entry(void) {
    puts("test_clock_entry");
    FcClockEntry e = {0};
    uint32_t a = 5u << 17 | 600u / 60 << 12 | 0x2A, b = 9u << 17 | 22u << 12 | 7;
    TRUE(fc_clock_entry_step(&e, 1, 0, 0, 1) == FC_ENTRY_NONE);   // on, no clock yet: nothing taken
    TRUE(fc_clock_entry_step(&e, 1, 1, a, 1) == FC_ENTRY_TAKEN && e.have);
    TRUE(fc_clock_entry_step(&e, 1, 1, a + 64, 1) == FC_ENTRY_NONE && e.saved == a);   // the clock runs on
    TRUE(fc_clock_entry_step(&e, 0, 1, a + 128, 1) == FC_ENTRY_DROPPED);   // off, never written: nothing to undo
    TRUE(!e.have);
    // written, then off: restored, once
    TRUE(fc_clock_entry_step(&e, 1, 1, a, 1) == FC_ENTRY_TAKEN);
    e.wrote = 1;
    TRUE(fc_clock_entry_step(&e, 0, 1, b, 1) == FC_ENTRY_RESTORE && e.saved == a);
    TRUE(fc_clock_entry_step(&e, 0, 1, a, 1) == FC_ENTRY_NONE);
    // a save loads while on: dropped, and nothing is taken or written again until the freecam turns on anew
    TRUE(fc_clock_entry_step(&e, 1, 1, a, 1) == FC_ENTRY_TAKEN);
    e.wrote = 1;
    TRUE(fc_clock_entry_step(&e, 1, 1, a, 2) == FC_ENTRY_STALE && !e.have && !e.wrote);
    TRUE(fc_clock_entry_step(&e, 1, 1, b, 2) == FC_ENTRY_NONE && !e.have);   // the new save's clock: left alone
    TRUE(fc_clock_entry_step(&e, 0, 1, b, 2) == FC_ENTRY_NONE);              // off: nothing written into it
    TRUE(fc_clock_entry_step(&e, 1, 1, b, 2) == FC_ENTRY_TAKEN && e.saved == b);   // on again: the new save's time
    TRUE(fc_clock_entry_step(&e, 0, 1, b, 2) == FC_ENTRY_DROPPED);
    // a load while on before any entry was taken: stale as well
    TRUE(fc_clock_entry_step(&e, 1, 0, 0, 2) == FC_ENTRY_NONE);
    TRUE(fc_clock_entry_step(&e, 1, 0, 0, 3) == FC_ENTRY_STALE);
    TRUE(fc_clock_entry_step(&e, 1, 1, a, 3) == FC_ENTRY_NONE && !e.have);
    TRUE(fc_clock_entry_step(&e, 0, 1, a, 3) == FC_ENTRY_NONE);
    // the clock unreadable while on: dropped, taken again after
    TRUE(fc_clock_entry_step(&e, 1, 1, a, 3) == FC_ENTRY_TAKEN);
    e.wrote = 1;
    TRUE(fc_clock_entry_step(&e, 1, 0, 0, 3) == FC_ENTRY_DROPPED && !e.have);
    TRUE(fc_clock_entry_step(&e, 1, 1, b, 3) == FC_ENTRY_TAKEN && e.saved == b && !e.wrote);
    // a save loaded between the last update on and the first off: not restored
    e.wrote = 1;
    TRUE(fc_clock_entry_step(&e, 0, 1, a, 4) == FC_ENTRY_DROPPED);
    // no clock on the first off frame: not restored, and not later either
    TRUE(fc_clock_entry_step(&e, 1, 1, a, 4) == FC_ENTRY_TAKEN);
    e.wrote = 1;
    TRUE(fc_clock_entry_step(&e, 0, 0, 0, 4) == FC_ENTRY_DROPPED);
    TRUE(fc_clock_entry_step(&e, 0, 1, b, 4) == FC_ENTRY_NONE);
}

// The fixed time the freecam writes: capture, then the keyed play time, the lock, a set; none in a cutscene but a
// capture's
static void test_clock_pick(void) {
    puts("test_clock_pick");
    double x = NAN;
    NEAR(fc_clock_pick(100, 1, 200, 300, 400), 100, 0);   // a capture's time, whatever else
    TRUE(isnan(fc_clock_pick(x, 1, 200, 300, 400)));      // a cutscene: the game's clock
    NEAR(fc_clock_pick(x, 0, 200, 300, 400), 200, 0);
    NEAR(fc_clock_pick(x, 0, x, 300, 400), 300, 0);
    NEAR(fc_clock_pick(x, 0, x, x, 400), 400, 0);
    TRUE(isnan(fc_clock_pick(x, 0, x, x, x)));            // nothing: the clock runs
    TRUE(!fc_clock_drives(x, 0, 1, 0));                   // speed 1, nothing fixed: the game's clock
    TRUE(fc_clock_drives(700, 0, 1, 0) && fc_clock_drives(x, 1, 1, 0) && fc_clock_drives(x, 0, 0.5, 0));
    TRUE(fc_clock_drives(x, 0, 2, 0) && fc_clock_drives(x, 0, 1, 1));
}

// The game's clock update as it runs after the freecam's write with the stamp held (xcx_clock.c): no minute added,
// the float moved on by adv minutes (the real time since its last run, a game minute per real second).
static void game_update(uint32_t *packed, double *flt, double adv) { (void)packed, *flt += adv; }

// The freecam driving the clock: a lock holds the packed minute exactly (18:59 never shows 19:00, as the game's own
// minute did once a second) and the float within its minute; freeze holds it; the game speed scales the clock's own
// advance; passing midnight adds a day; a time the game changed is followed
static void test_clock_drive(void) {
    puts("test_clock_drive");
    const double a = 1.0 / 60;   // the game's advance per update at 60 updates a real second, in game minutes
    FcClockDrive d = {0};
    uint32_t packed = fc_clock_pack(0x00020000u, 1139.4) | 5, p;   // day 1, 18:59, the game's low bits 5
    double flt = 1139.4, f, now;

    // locked at 18:59.95 for 30 real seconds (1800 updates): never 19:00, the float stays in 18:59
    for (int i = 0; i < 1800; i++) {
        fc_clock_drive(&d, packed, flt, 1139.95, 0, NAN, &p, &f);
        packed = p, flt = f;
        TRUE(fc_clock_minutes(packed) == 1139);
        game_update(&packed, &flt, a * (i % 7 == 0 ? 1.5 : 1));   // some frames longer than others
        TRUE(flt < 1140 && flt >= 1139);
        if (fc_clock_minutes(packed) != 1139 || flt >= 1140) break;
    }
    TRUE((packed & 63) == 5 && packed >> 17 == 1);   // the day count and low bits untouched
    NEAR(flt, 1139 + FC_CLOCK_FIXED_MAX, 2 * a);      // a lock late in its minute holds a little earlier in it
    // a long frame on the lock: 200 ms stays in the minute; 1 s shows past it for that frame only, never the packed
    // minute, and the next frame is back
    const double longs[] = {0.2, 1.0};
    for (int j = 0; j < 2; j++) {
        for (int i = 0; i < 3; i++) {
            fc_clock_drive(&d, packed, flt, 1139.95, 0, NAN, &p, &f);
            packed = p, flt = f;
            game_update(&packed, &flt, i == 1 ? longs[j] : a);
            TRUE(fc_clock_minutes(packed) == 1139);
            if (j == 0 || i != 1) TRUE(flt < 1140 && flt >= 1139);
        }
    }
    for (int i = 0; i < 3; i++) {   // the lock's float again once the frames are even
        fc_clock_drive(&d, packed, flt, 1139.95, 0, NAN, &p, &f);
        packed = p, flt = f;
        game_update(&packed, &flt, a);
    }
    NEAR(flt, 1139 + FC_CLOCK_FIXED_MAX, 1e-6);

    // frozen (rate 0) after unlocking: held where it is
    now = flt;
    for (int i = 0; i < 600; i++) {
        fc_clock_drive(&d, packed, flt, NAN, 0, NAN, &p, &f);
        packed = p, flt = f;
        game_update(&packed, &flt, a);
    }
    NEAR(flt, now, 2 * a);
    TRUE(fc_clock_minutes(packed) == 1139);

    // game speed 0.5 for 60 real seconds: 30 game minutes; speed 2 for 30 s: 60 more
    d = (FcClockDrive){0};
    packed = fc_clock_pack(0x00020000u, 600), flt = 600;   // 10:00
    for (int i = 0; i < 3600; i++) {
        fc_clock_drive(&d, packed, flt, NAN, 0.5, NAN, &p, &f);
        packed = p, flt = f;
        game_update(&packed, &flt, a);
    }
    NEAR(d.model, 630, 0.05);
    NEAR(flt, 630, 0.05);
    TRUE(fc_clock_minutes(packed) == 629 || fc_clock_minutes(packed) == 630);
    for (int i = 0; i < 1800; i++) {
        fc_clock_drive(&d, packed, flt, NAN, 2, NAN, &p, &f);
        packed = p, flt = f;
        game_update(&packed, &flt, a);
    }
    NEAR(d.model, 690, 0.1);
    TRUE(fabs(flt - d.model) < 2 * a);   // the light follows the time

    // a capture's fixed step: its game minutes whatever the real time between updates
    double before = d.model;
    for (int i = 0; i < 30; i++) {
        fc_clock_drive(&d, packed, flt, NAN, 1, 1.0 / 30, &p, &f);
        packed = p, flt = f;
        game_update(&packed, &flt, a * (i % 2 ? 3 : 1));
    }
    NEAR(d.model - before, 1, 1e-9);

    // midnight at speed 2: the day count goes on as the game's own minute would carry it
    d = (FcClockDrive){0};
    packed = fc_clock_pack(0x00020000u, 1439.5) | 5, flt = 1439.5;
    for (int i = 0; i < 60; i++) {
        fc_clock_drive(&d, packed, flt, NAN, 2, NAN, &p, &f);
        packed = p, flt = f;
        game_update(&packed, &flt, a);
    }
    TRUE(packed >> 17 == 2 && (packed & 63) == 5);
    NEAR(fc_clock_minutes(packed), 1, 0);   // 00:01.5
    // a fixed time across midnight keeps the day (the sequence's unwrapped minutes)
    fc_clock_drive(&d, packed, flt, 1440 + 10, 0, NAN, &p, &f);
    TRUE(p >> 17 == 2 && fc_clock_minutes(p) == 10);
    packed = p, flt = f;
    fc_clock_drive(&d, packed, flt, 1430, 0, NAN, &p, &f);
    TRUE(p >> 17 == 2 && fc_clock_minutes(p) == 1430);
    packed = p, flt = f;

    // the game changed the time (its own menu): followed from there, no jump back
    packed = fc_clock_pack(packed, 300), flt = 300.2;
    fc_clock_drive(&d, packed, flt, NAN, 1, NAN, &p, &f);
    NEAR(d.model, 300.2, 1e-9);
    TRUE(fc_clock_minutes(p) == 300);
    // a float that jumped (a stall of seconds): no burst
    packed = p, flt = f + 30;
    fc_clock_drive(&d, packed, flt, NAN, 2, NAN, &p, &f);
    NEAR(d.model, 300.2, 1e-9);
}

// Look-at (spec section 8): yaw and pitch toward a target; straight up or down, or at the camera's own position, keep
// the yaw and give no NaN, and the pitch stays within +-89 (Review Focus 4)
static void test_look_at(void) {
    puts("test_look_at");
    const double o[3] = {0, 0, 0};
    double yaw = 33, pitch = 12;
    fc_look_at(o, (double[]){0, 0, 10}, &yaw, &pitch);
    NEAR(yaw, 0, 1e-9); NEAR(pitch, 0, 1e-9);
    fc_look_at(o, (double[]){10, 0, 0}, &yaw, &pitch);
    NEAR(yaw, 90, 1e-9); NEAR(pitch, 0, 1e-9);
    fc_look_at(o, (double[]){-10, 10, 0}, &yaw, &pitch);
    NEAR(yaw, -90, 1e-9); NEAR(pitch, 45, 1e-9);
    yaw = 33, pitch = 12;
    fc_look_at(o, (double[]){0, 10, 0}, &yaw, &pitch);   // straight up: yaw kept
    NEAR(yaw, 33, 0); NEAR(pitch, 89, 0);
    fc_look_at(o, (double[]){0, -10, 0}, &yaw, &pitch);  // straight down
    NEAR(yaw, 33, 0); NEAR(pitch, -89, 0);
    fc_look_at(o, (double[]){1e-9, 10, 0}, &yaw, &pitch);   // all but straight up: pitch clamped
    TRUE(!isnan(yaw)); NEAR(pitch, 89, 0);
    yaw = 33, pitch = 12;
    fc_look_at(o, o, &yaw, &pitch);   // at itself: unchanged
    NEAR(yaw, 33, 0); NEAR(pitch, 12, 0);
    fc_look_at((double[]){5, 6, 7}, (double[]){5, 6, 7}, &yaw, &pitch);
    NEAR(yaw, 33, 0); NEAR(pitch, 12, 0);
    fc_look_at(o, (double[]){NAN, 0, 1}, &yaw, &pitch);   // no target to read: unchanged
    NEAR(yaw, 33, 0); NEAR(pitch, 12, 0);
}

// Orbit: the camera at radius and height around the target, looking at it; roll and FOV are the caller's
static void test_orbit(void) {
    puts("test_orbit");
    const double t[3] = {100, 20, -50};
    FcPose p = {{0, 0, 0}, 0, 0, 7, 55};
    fc_orbit(t, 5, 2, 90, &p);
    NEAR(p.pos[0], 105, 1e-9); NEAR(p.pos[1], 22, 1e-9); NEAR(p.pos[2], -50, 1e-9);
    NEAR(p.yaw, -90, 1e-9);   // looking back along -X at the target
    NEAR(p.pitch, -atan2(2, 5) / FC_DEG, 1e-9);
    NEAR(p.roll, 7, 0); NEAR(p.fov, 55, 0);
    double f[3];
    fc_forward(p.yaw, p.pitch, f);   // the view passes through the target
    double d[3] = {t[0] - p.pos[0], t[1] - p.pos[1], t[2] - p.pos[2]}, len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int i = 0; i < 3; i++) NEAR(f[i], d[i] / len, 1e-9);
    fc_orbit(t, 5, 0, 0, &p);
    NEAR(p.pos[2], -45, 1e-9); NEAR(fc_angle_diff(p.yaw, 180), 0, 1e-9); NEAR(p.pitch, 0, 1e-9);
    // from a camera's position to the orbit's radius, height and angle, and back: no jump when orbit starts
    double r, h, a;
    fc_orbit_from(t, (double[]){90, 25, -40}, &r, &h, &a);
    NEAR(r, sqrt(200), 1e-9); NEAR(h, 5, 1e-9); NEAR(a, -45, 1e-9);
    fc_orbit(t, r, h, a, &p);
    NEAR(p.pos[0], 90, 1e-9); NEAR(p.pos[1], 25, 1e-9); NEAR(p.pos[2], -40, 1e-9);
    // the wheel: a notch in brings the camera closer, within 1 to 200
    NEAR(fc_orbit_radius(10, 1), 8, 1e-9);
    NEAR(fc_orbit_radius(10, -1), 12.5, 1e-9);
    NEAR(fc_orbit_radius(1.1, 3), 1, 0);
    NEAR(fc_orbit_radius(190, -3), 200, 0);
    NEAR(fc_orbit_radius(NAN, 0), 10, 0);   // nothing to start from: the default
}

// The depth of field the freecam asks of the renderer (vk_bokeh.c): sharp up to the focus distance, the full blur by
// FC_DOF_FULL times it; strength scales the blur's radius
static void test_dof_look(void) {
    puts("test_dof_look");
    double start, end, size;
    fc_dof_look(10, 1, &start, &end, &size);
    NEAR(start, 10, 0); NEAR(end, 10 * FC_DOF_FULL, 1e-9); NEAR(size, FC_DOF_SIZE, 0);
    fc_dof_look(10, 0.5, &start, &end, &size);
    NEAR(size, FC_DOF_SIZE / 2, 1e-9);
    fc_dof_look(-3, 2, &start, &end, &size);   // clamped: a focus of at least FC_DOF_FOCUS_MIN, strength at most 1
    NEAR(start, FC_DOF_FOCUS_MIN, 0); TRUE(end > start); NEAR(size, FC_DOF_SIZE, 0);
    fc_dof_look(NAN, NAN, &start, &end, &size);
    TRUE(isfinite(start) && end > start); NEAR(size, 0, 0);
}

// ---- path preview and ghosts (spec section 8): the freecam's view-projection, near-plane clipping, ghost lines
static void add3(const double a[3], const double b[3], double k, double out[3]) {
    for (int i = 0; i < 3; i++) out[i] = a[i] + b[i] * k;
}
static double dot3(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void test_project(void) {
    puts("test_project");
    FcPose p = pose(12, 3, -40, 37, -15, 25, 50);
    double m[16], f[3], r[3], u[3], q[3], s[2];
    fc_view_proj(&p, 16.0 / 9, 0.1, m);
    fc_cam_basis(&p, r, u, f);
    add3(p.pos, f, 10, q);   // straight ahead at 10: the centre of the screen
    TRUE(fc_project(m, q, 1920, 1080, s));
    NEAR(s[0], 960, 1e-6); NEAR(s[1], 540, 1e-6);
    double t = tan(25 * FC_DEG);
    add3(q, u, 10 * t, q);   // up by half the FOV: the top edge's middle (screen y grows down)
    TRUE(fc_project(m, q, 1920, 1080, s));
    NEAR(s[0], 960, 1e-6); NEAR(s[1], 0, 1e-6);
    add3(q, r, 10 * t * 16 / 9, q);   // and right by half the width: the top-right corner
    TRUE(fc_project(m, q, 1920, 1080, s));
    NEAR(s[0], 1920, 1e-6); NEAR(s[1], 0, 1e-6);
    // unrolled and level, the camera's right is fc_fly_step's strafe direction and its up is world up
    FcPose lv = pose(0, 0, 0, 30, 0, 0, 40);
    double rf[3];
    fc_cam_basis(&lv, r, u, f);
    fc_forward(30 - 90, 0, rf);
    NEAR(dot3(r, rf), 1, 1e-12); NEAR(u[1], 1, 1e-12);
    add3(p.pos, f, -10, q);   // behind the camera: nothing on screen
    TRUE(!fc_project(m, q, 1920, 1080, s));
    TRUE(!fc_project(m, (double[]){NAN, 0, 0}, 1920, 1080, s));
}

// A segment through the camera's plane ends at the near plane, never wraps round to the other side of the screen
// (Review Focus 3); a segment wholly behind gives nothing.
static void test_clip_segment(void) {
    puts("test_clip_segment");
    FcPose p = pose(-3954.9, 21.1, 7067.9, -120, 20, -10, 60);
    double m[16], f[3], r[3], u[3], a[3], b[3], a0[3];
    fc_view_proj(&p, 16.0 / 9, 0.25, m);
    fc_cam_basis(&p, r, u, f);
    add3(p.pos, r, 2, a0);
    add3(a0, f, 5, a);   // 5 m ahead, 2 m to the right
    add3(a0, f, -5, b);  // 5 m behind
    memcpy(a0, a, sizeof a0);
    TRUE(fc_clip_segment(m, a, b));
    NEAR(a[0], a0[0], 1e-9); NEAR(a[1], a0[1], 1e-9); NEAR(a[2], a0[2], 1e-9);   // the front end stays
    double d[3] = {b[0] - p.pos[0], b[1] - p.pos[1], b[2] - p.pos[2]};
    NEAR(dot3(d, f), 0.25, 1e-9); NEAR(dot3(d, r), 2, 1e-9); NEAR(dot3(d, u), 0, 1e-9);   // at the near plane
    double s[2];
    TRUE(fc_project(m, b, 1920, 1080, s));
    TRUE(s[0] > 960 && isfinite(s[1]));   // on the right, where the segment was going
    add3(p.pos, f, -5, a), add3(p.pos, f, 5, b);   // the other way round: the first end moves
    TRUE(fc_clip_segment(m, a, b));
    d[0] = a[0] - p.pos[0], d[1] = a[1] - p.pos[1], d[2] = a[2] - p.pos[2];
    NEAR(dot3(d, f), 0.25, 1e-9);
    add3(p.pos, f, -1, a), add3(p.pos, f, -50, b);   // wholly behind
    TRUE(!fc_clip_segment(m, a, b));
    add3(p.pos, f, 0.1, a), add3(p.pos, r, 3, b);   // in front of the eye but nearer than the near plane
    TRUE(!fc_clip_segment(m, a, b));
    add3(p.pos, f, 1, a), add3(p.pos, f, 2, b);   // wholly in front: unchanged
    memcpy(a0, b, sizeof a0);
    TRUE(fc_clip_segment(m, a, b));
    NEAR(b[2], a0[2], 0);
    a[0] = NAN;
    TRUE(!fc_clip_segment(m, a, b));
}

// The ghost: its frustum's far corners open by the FOV vertically and by the aspect horizontally, centred on the view,
// and seen from the ghost's own pose they are the screen's corners (so roll turns ghost and view alike).
// The overlay projects with the camera the game rendered the shown picture with (fc_capture.c fc_capture_view): an
// OpenGL view and projection built from a pose give the same matrix as the pose itself (fc_view_proj)
static void gl_camera(const FcPose *p, double aspect, float cam[28]) {
    double r[3], u[3], f[3], t = tan(p->fov * FC_DEG / 2);
    fc_cam_basis(p, r, u, f);
    const double *axis[3] = {r, u, f};
    for (int row = 0; row < 3; row++) {   // view: x right, y up, z back (OpenGL looks down -z)
        double sgn = row == 2 ? -1 : 1, d = 0;
        for (int i = 0; i < 3; i++) cam[row * 4 + i] = (float)(sgn * axis[row][i]), d += sgn * axis[row][i] * p->pos[i];
        cam[row * 4 + 3] = (float)-d;
    }
    const float proj[16] = {(float)(1 / (t * aspect)), 0, 0, 0, 0, (float)(1 / t), 0, 0, 0, 0, -1, -1, 0, 0, -1, 0};
    memcpy(cam + 12, proj, sizeof proj);
}

static void test_view_proj_gl(void) {
    puts("test_view_proj_gl");
    FcPose ps[] = {pose(10, 2, -3, 30, -10, 0, 40), pose(-5, 1, 7, 200, 25, 15, 60), pose(0, 0, 0, -90, 0, -30, 25)};
    for (int i = 0; i < 3; i++) {
        float cam[28];
        double a[16], b[16];
        gl_camera(&ps[i], 16 / 9.0, cam);
        fc_view_proj(&ps[i], 16 / 9.0, 0.05, a);
        TRUE(fc_view_proj_gl(cam, 0.05, b));
        const double pts[][3] = {{12, 3, 4}, {-20, -1, 9}, {0, 5, -30}, {3, 2, 1}};
        for (int k = 0; k < 4; k++) {
            double sa[2], sb[2];
            int ia = fc_project(a, pts[k], 1920, 1080, sa), ib = fc_project(b, pts[k], 1920, 1080, sb);
            TRUE(ia == ib);
            if (ia && ib) NEAR(sa[0], sb[0], 1e-2), NEAR(sa[1], sb[1], 1e-2);
            for (int row = 2; row < 4; row++) NEAR(fc_mrow(a, row, pts[k]), fc_mrow(b, row, pts[k]), 1e-4);
        }
    }
    float cam[28] = {0};
    double m[16];
    TRUE(!fc_view_proj_gl(cam, 0.05, m));   // no perspective row: not a camera
}

static void test_ghost_lines(void) {
    puts("test_ghost_lines");
    FcPose p = pose(100, 20, -300, 30, 10, 20, 50);
    double l[64][2][3], aspect = 16.0 / 9, size = 2;
    int n = fc_ghost_lines(&p, size, aspect, l, 64);
    TRUE(n > 8 && n <= 64);
    double c[4][3];
    int nc = 0;
    for (int i = 0; i < n; i++) {   // the frustum's edges: from the eye out to its far corners
        int e = -1;
        for (int k = 0; k < 2; k++)
            if (l[i][k][0] == p.pos[0] && l[i][k][1] == p.pos[1] && l[i][k][2] == p.pos[2]) e = k;
        if (e >= 0 && nc < 4) memcpy(c[nc++], l[i][!e], sizeof c[0]);
    }
    TRUE(nc == 4);
    if (nc != 4) return;
    // the long edges of the far rectangle are its top and bottom: the angle at the eye between their middles is the FOV
    int top[2] = {-1, -1}, bot[2] = {-1, -1};
    double far[3], f[3], r[3], u[3];
    fc_cam_basis(&p, r, u, f);
    for (int i = 0; i < 4; i++) {
        double d[3] = {c[i][0] - p.pos[0], c[i][1] - p.pos[1], c[i][2] - p.pos[2]};
        NEAR(dot3(d, f), size, 1e-9);
        int *side = dot3(d, u) > 0 ? top : bot;
        side[side[0] >= 0] = i;
    }
    TRUE(top[1] >= 0 && bot[1] >= 0);
    if (top[1] < 0 || bot[1] < 0) return;
    double mt[3], mb[3];
    for (int k = 0; k < 3; k++) {
        mt[k] = (c[top[0]][k] + c[top[1]][k]) / 2 - p.pos[k];
        mb[k] = (c[bot[0]][k] + c[bot[1]][k]) / 2 - p.pos[k];
        far[k] = (c[0][k] + c[1][k] + c[2][k] + c[3][k]) / 4 - p.pos[k];
    }
    NEAR(acos(dot3(mt, mb) / sqrt(dot3(mt, mt) * dot3(mb, mb))) / FC_DEG, 50, 1e-9);
    NEAR(dot3(far, f) / sqrt(dot3(far, far)), 1, 1e-12);   // centred on the view
    double m[16], s[2];
    fc_view_proj(&p, aspect, 0.1, m);
    for (int i = 0; i < 4; i++) {
        TRUE(fc_project(m, c[i], 1920, 1080, s));
        NEAR(fmin(fabs(s[0]), fabs(s[0] - 1920)), 0, 1e-6); NEAR(fmin(fabs(s[1]), fabs(s[1] - 1080)), 0, 1e-6);
    }
    TRUE(fc_ghost_lines(&p, size, aspect, l, 3) == 3);   // never more than cap
    p.fov = NAN;
    TRUE(fc_ghost_lines(&p, size, aspect, l, 64) == 0);
}

static void test_keyboard_owned(void) {
    puts("test_keyboard_owned");
    TRUE(fc_keyboard_owned(1, 0));    // flying: the freecam has the keyboard
    TRUE(!fc_keyboard_owned(1, 1));   // a cutscene suspends it: the keyboard is the game's (dialogue, skipping)
    TRUE(!fc_keyboard_owned(0, 0));
}

// The depth under the mouse (cinematic/runtime/fc_depth.c): a point projected with a camera the game could have rendered with,
// stored as its depth buffer holds it (OpenGL clip depth, z_ndc * 0.5 + 0.5), comes back from fc_unproject_gl.
static void gl_clip(const float cam[28], const double p[3], double c[4]) {
    double v[4] = {0, 0, 0, 1};
    for (int row = 0; row < 3; row++)
        v[row] = (double)cam[row * 4] * p[0] + (double)cam[row * 4 + 1] * p[1] + (double)cam[row * 4 + 2] * p[2] +
                 cam[row * 4 + 3];
    for (int row = 0; row < 4; row++) {
        c[row] = 0;
        for (int k = 0; k < 4; k++) c[row] += (double)cam[12 + row * 4 + k] * v[k];
    }
}

static void test_unproject_roundtrip(void) {
    puts("test_unproject_roundtrip");
    FcPose ps[] = {pose(10, 2, -3, 30, -10, 0, 40), pose(-5, 1, 7, 200, 25, 15, 60), pose(0, 0, 0, -90, 0, -30, 25)};
    for (int i = 0; i < 3; i++) {
        float cam[28];
        gl_camera(&ps[i], 16 / 9.0, cam);
        cam[23] = -0.2f;   // the game's near plane is nearer than gl_camera's: depth row (0, 0, -1, -2 near)
        double r[3], u[3], f[3];
        fc_cam_basis(&ps[i], r, u, f);
        const double off[][3] = {{0, 0, 5}, {1.5, -0.7, 12}, {-20, 6, 80}, {3, 1, 0.5}, {100, -40, 900}};
        for (int k = 0; k < 5; k++) {
            double p[3], c[4], out[3] = {NAN, NAN, NAN};
            for (int j = 0; j < 3; j++) p[j] = ps[i].pos[j] + r[j] * off[k][0] + u[j] * off[k][1] + f[j] * off[k][2];
            gl_clip(cam, p, c);
            TRUE(c[3] > 0);
            TRUE(fc_unproject_gl(cam, c[0] / c[3], c[1] / c[3], c[2] / c[3] * 0.5 + 0.5, out));
            for (int j = 0; j < 3; j++) NEAR(out[j], p[j], 1e-3);
        }
    }
}

static void test_unproject_sky(void) {
    puts("test_unproject_sky");
    float cam[28];
    FcPose p = pose(10, 2, -3, 30, -10, 0, 40);
    gl_camera(&p, 16 / 9.0, cam);
    double out[3] = {7, 8, 9};
    TRUE(!fc_unproject_gl(cam, 0.1, -0.2, 1.0, out));   // where nothing wrote depth: the infinite far plane
    TRUE(!fc_unproject_gl(cam, 0.1, -0.2, 1.5, out));   // past it
    TRUE(!fc_unproject_gl(cam, 0.1, -0.2, NAN, out));
    TRUE(!fc_unproject_gl(cam, 0.1, -0.2, -0.25, out));   // below 0: behind the near plane
    TRUE(out[0] == 7 && out[1] == 8 && out[2] == 9);    // untouched
    float bad[28] = {0};
    TRUE(!fc_unproject_gl(bad, 0, 0, 0.5, out));        // not a perspective camera
    TRUE(out[0] == 7 && out[1] == 8 && out[2] == 9);
}

// Damping 0 is rigid: every step lands on the target, whatever the time step
static void test_follow_rigid(void) {
    puts("test_follow_rigid");
    FcFollow f = {{0, 0, 0}, {0, 0, 0}, 0};
    const double t[][3] = {{1, 2, 3}, {50, -4, 9}, {-7, 0.5, 1e3}};
    for (int i = 0; i < 3; i++) {
        fc_follow_step(&f, t[i], 0, i ? 1 / 30.0 : 0.5);
        TRUE(f.on);
        for (int k = 0; k < 3; k++) TRUE(f.pos[k] == t[i][k]);
    }
}

// The same targets and steps twice give bit-identical positions (a capture comes out the same every time); with
// damping the position trails the target and closes on it without passing it
static void test_follow_deterministic(void) {
    puts("test_follow_deterministic");
    double run[2][90][3];
    for (int r = 0; r < 2; r++) {
        FcFollow f;
        double t0[3] = {0, 0, 0};
        fc_follow_reset(&f, t0);
        for (int i = 0; i < 90; i++) {
            double t[3] = {i < 30 ? 10.0 : 10.0 + sin(i * 0.3), 1.6, i * 0.25};
            fc_follow_step(&f, t, 0.4, 1 / 30.0);
            memcpy(run[r][i], f.pos, sizeof f.pos);
        }
    }
    TRUE(!memcmp(run[0], run[1], sizeof run[0]));
    TRUE(run[0][0][0] > 0 && run[0][0][0] < 10);   // trails
    FcFollow f;
    double z[3] = {0, 0, 0}, ten[3] = {10, 0, 0};
    fc_follow_reset(&f, z);
    double prev = 0;
    for (int i = 0; i < 300; i++) {
        fc_follow_step(&f, ten, 1, 1 / 30.0);
        TRUE(f.pos[0] >= prev && f.pos[0] <= 10);   // no overshoot
        prev = f.pos[0];
    }
    NEAR(f.pos[0], 10, 1e-3);
}

// A reset puts it on the target at once (a cut, playback starting), as does the first step after it was off
static void test_follow_reset(void) {
    puts("test_follow_reset");
    FcFollow f = {{0, 0, 0}, {0, 0, 0}, 0};
    double a[3] = {5, 6, 7}, b[3] = {-1, 2, 40};
    fc_follow_step(&f, a, 0.8, 1 / 30.0);   // off: the first step lands on the target
    TRUE(f.on && f.pos[0] == 5 && f.pos[1] == 6 && f.pos[2] == 7);
    fc_follow_step(&f, b, 0.8, 1 / 30.0);
    TRUE(f.pos[0] != -1);
    fc_follow_reset(&f, b);
    TRUE(f.on && f.pos[0] == -1 && f.pos[1] == 2 && f.pos[2] == 40);
    double nan3[3] = {NAN, 0, 0};
    fc_follow_step(&f, nan3, 0.5, 1 / 30.0);   // not a number: kept
    TRUE(f.pos[0] == -1 && f.pos[1] == 2 && f.pos[2] == 40);
}

// Critically damped: a target that starts moving is followed with an aim velocity that grows from 0 (no jump in the
// aim's speed: each step's displacement grows at first), and a target that jumps is reached without passing it. The
// exact step does not depend on how the time is cut: two half steps land where one whole step does.
static void test_follow_critical(void) {
    puts("test_follow_critical");
    FcFollow f;
    double z[3] = {0, 0, 0};
    fc_follow_reset(&f, z);
    TRUE(f.vel[0] == 0 && f.vel[1] == 0 && f.vel[2] == 0);
    double prev = 0, d_prev = 0;
    for (int i = 1; i <= 6; i++) {   // the target moves at 10 m/s from frame 1 on
        double t[3] = {10.0 * i / 30, 0, 0};
        fc_follow_step(&f, t, 0.5, 1 / 30.0);
        double d = f.pos[0] - prev;
        TRUE(d > d_prev);   // eases in
        TRUE(f.pos[0] < t[0]);
        prev = f.pos[0], d_prev = d;
    }
    TRUE(d_prev < 10.0 / 30);   // still slower than the target after 6 frames
    double ten[3] = {10, 0, 0};
    fc_follow_reset(&f, z);
    double last = 0;
    for (int i = 0; i < 300; i++) {
        fc_follow_step(&f, ten, 0.3, 1 / 30.0);
        TRUE(f.pos[0] >= last - 1e-12 && f.pos[0] <= 10);   // closes on it, never past it
        last = f.pos[0];
    }
    NEAR(f.pos[0], 10, 1e-6);
    FcFollow a, b;
    fc_follow_reset(&a, z), fc_follow_reset(&b, z);
    fc_follow_step(&a, ten, 0.4, 1 / 30.0);
    fc_follow_step(&b, ten, 0.4, 1 / 60.0), fc_follow_step(&b, ten, 0.4, 1 / 60.0);
    NEAR(a.pos[0], b.pos[0], 1e-12); NEAR(a.vel[0], b.vel[0], 1e-12);
    fc_follow_step(&a, ten, 0, 1 / 30.0);   // damping 0: rigid, at rest
    TRUE(a.pos[0] == 10 && a.vel[0] == 0);
}

// A capture frame's aim on the game thread (freecam.c aim_capture): reset on its first frame, held while the table
// waits on a frame (the raised ones), one step per frame advanced; no target keeps it, or turns it off for none
static void test_aim_frame(void) {
    puts("test_aim_frame");
    FcFollow f = {{5, 5, 5}, {1, 1, 1}, 1};   // a previous capture's state
    double t0[3] = {0, 0, 10}, t1[3] = {3, 0, 10};
    fc_aim_frame(&f, FC_AIM_POINT, 1, t0, 1, 1, 0.4, 1 / 30.0);
    TRUE(f.on && f.pos[0] == 0 && f.pos[2] == 10 && f.vel[0] == 0);
    fc_aim_frame(&f, FC_AIM_POINT, 1, t1, 0, 0, 0.4, 1 / 30.0);   // the same frame again: no step
    TRUE(f.pos[0] == 0);
    FcFollow g = f;
    fc_aim_frame(&f, FC_AIM_POINT, 1, t1, 0, 1, 0.4, 1 / 30.0);
    fc_follow_step(&g, t1, 0.4, 1 / 30.0);
    TRUE(f.pos[0] == g.pos[0] && f.pos[0] > 0 && f.pos[0] < 3);   // trails
    fc_aim_frame(&f, FC_AIM_ACTOR, 0, t1, 0, 1, 0.4, 1 / 30.0);   // no position: kept
    TRUE(f.on && f.pos[0] == g.pos[0]);
    fc_aim_frame(&f, FC_AIM_NONE, 0, t1, 0, 1, 0.4, 1 / 30.0);
    TRUE(!f.on);
}

// Lost: not resolved, or a jump of more than FC_ACTOR_JUMP_MAX in one update (the slot holds another actor)
static void test_actor_lost_jump(void) {
    puts("test_actor_lost_jump");
    double last[3] = {100, 5, -20}, near_p[3] = {149, 5, -20}, far_p[3] = {150.1, 5, -20};
    TRUE(FC_ACTOR_JUMP_MAX == 50.0);
    TRUE(!fc_actor_lost(1, last, near_p));
    TRUE(fc_actor_lost(1, last, far_p));
    TRUE(fc_actor_lost(0, last, near_p));
    double none[3] = {NAN, NAN, NAN};
    TRUE(!fc_actor_lost(1, none, far_p));   // nothing known before: no jump to measure
    double bad[3] = {NAN, 0, 0};
    TRUE(fc_actor_lost(1, last, bad));
}

// The actor nearest the click's ray in angle wins, then the nearer one; actors behind the camera are never picked
static void test_pick_nearest(void) {
    puts("test_pick_nearest");
    double o[3] = {0, 0, 0}, d[3] = {0, 0, 1};
    FcActor a[3] = {{0x10, {-3, -0.8, 10}, 1.6}, {0x20, {1, -0.8, 20}, 1.6}, {0x30, {0, -0.8, -5}, 1.6}};
    TRUE(fc_pick_nearest(o, d, a, 3) == 1);   // 1 m off at 20 m is closer in angle than 3 m off at 10 m
    double back[3] = {0, 0, -1};
    TRUE(fc_pick_nearest(o, back, a, 2) == -1);   // both in front, the ray looks away: none
    TRUE(fc_pick_nearest(o, back, a, 3) == 2);
    FcActor same[2] = {{1, {0, -0.8, 30}, 1.6}, {2, {0, -0.8, 12}, 1.6}};   // on the ray both: the nearer
    TRUE(fc_pick_nearest(o, d, same, 2) == 1);
    TRUE(fc_pick_nearest(o, d, a, 0) == -1);
}

// Dragging a gizmo arrow (fc_axis_drag): a camera at the origin looking down -Z (the OpenGL view is the identity), FOV
// 60, 16:9. At 10 m, the X arrow dragged right by a tenth of the picture moves the point a tenth of the width the
// picture shows there, Y dragged up a tenth of its height; a drag across an arrow moves nothing; an arrow pointing at
// the camera gives 0, not inf; a point behind the camera gives 0.
static void test_axis_drag(void) {
    puts("test_axis_drag");
    const double aspect = 16 / 9.0, t = tan(30 * FC_DEG);
    float cam[28] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const float proj[16] = {(float)(1 / (t * aspect)), 0, 0, 0, 0, (float)(1 / t), 0, 0, 0, 0, -1, -0.2f, 0, 0, -1, 0};
    memcpy(cam + 12, proj, sizeof proj);
    const double o[3] = {0, 0, -10}, width = 2 * 10 * t * aspect, height = 2 * 10 * t;
    double d = fc_axis_drag(cam, o, 0, 0.1, 0, aspect);
    TRUE(d > 0);
    NEAR(d, width / 10, 1e-3);
    NEAR(fc_axis_drag(cam, o, 0, -0.05, 0, aspect), -width / 20, 1e-3);   // left: back along X
    NEAR(fc_axis_drag(cam, o, 1, 0, -0.1, aspect), height / 10, 1e-3);    // up the window (v grows down): +Y
    NEAR(fc_axis_drag(cam, o, 0, 0, 0.1, aspect), 0, 1e-9);               // across the X arrow
    double z = fc_axis_drag(cam, o, 2, 0.1, 0.1, aspect);                 // Z points at the camera
    TRUE(isfinite(z));
    NEAR(z, 0, 1e-12);
    const double behind[3] = {0, 0, 10};
    NEAR(fc_axis_drag(cam, behind, 0, 0.1, 0, aspect), 0, 1e-12);
    // off the centre of the picture, Z is seen at a slant: dragging along its picture direction moves it
    const double side[3] = {5, 0, -10};
    double dz = fc_axis_drag(cam, side, 2, -0.1, 0, aspect);   // +Z shows rightward here: left is -Z
    TRUE(isfinite(dz) && dz != 0);
    TRUE(dz < 0);
}

int main(void) {
    test_lookat_forward();
    test_lookat_roundtrip();
    test_pose_valid();
    test_pose_sanitize();
    test_fly_forward();
    test_fly_up_ignores_pitch();
    test_fly_speed_keys();
    test_fly_look_and_limits();
    test_fly_stops();
    test_want_expiry();
    test_kb_gate();
    test_step_scale();
    test_speed_steps();
    test_keyboard_owned();
    test_clock_pack();
    test_clock_restore();
    test_time_near();
    test_clock_entry();
    test_clock_pick();
    test_clock_drive();
    test_look_at();
    test_orbit();
    test_dof_look();
    test_project();
    test_clip_segment();
    test_ghost_lines();
    test_view_proj_gl();
    test_unproject_roundtrip();
    test_unproject_sky();
    test_follow_rigid();
    test_follow_deterministic();
    test_follow_reset();
    test_follow_critical();
    test_aim_frame();
    test_actor_lost_jump();
    test_pick_nearest();
    test_axis_drag();
    printf("%s (%d failures)\n", fails ? "FAILED" : "passed", fails);
    return fails != 0;
}
