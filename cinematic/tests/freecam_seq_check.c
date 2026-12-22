// The freecam sequencer's model without the game (cinematic/runtime/fc_*.c): F-curves, sequences with shots and cuts, files and
// undo, the player and key edits. Each test prints its name; any failure exits 1. cinematic/tests/freecam_seq_test.py compiles
// it with cinematic/runtime/fc_*.c and cinematic/tests/freecam_stub.c (the freecam.h functions as plain globals) and runs it.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fc_curve.h"
#include "fc_doc.h"
#include "fc_edit.h"
#include "fc_json.h"
#include "fc_math.h"
#include "fc_player.h"
#include "fc_seq.h"
#include "platform/platform.h"

#define FC_LOOK_HEIGHT 1.6   // the stub player's look height (freecam_stub.c has the same)

static int fails;

#define NEAR(a, b, eps) near_(#a, (double)(a), (double)(b), eps, __LINE__)
static void near_(const char *what, double a, double b, double eps, int line) {
    if (!(fabs(a - b) <= eps)) {
        printf("  FAIL line %d: %s = %.9f, want %.9f\n", line, what, a, b);
        fails++;
    }
}
#define TRUE(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static FcCurve curve(int interp, int handles, int n, const double *fv) {
    FcCurve c = {0};
    for (int i = 0; i < n; i++) {
        int k = fc_curve_insert(&c, fv[2 * i], fv[2 * i + 1]);
        c.k[k].interp = (uint8_t)interp;
        c.k[k].htl = c.k[k].htr = (uint8_t)handles;
    }
    fc_curve_recalc(&c);
    return c;
}

static void test_curve_linear_const(void) {
    puts("test_curve_linear_const");
    FcCurve c = curve(FC_LINEAR, FC_H_AUTO_CLAMPED, 2, (double[]){0, 0, 10, 10});
    NEAR(fc_curve_eval(&c, 5), 5, 1e-12);
    NEAR(fc_curve_eval(&c, -3), 0, 1e-12);    // before the first key: its value
    NEAR(fc_curve_eval(&c, 14), 10, 1e-12);   // after the last
    fc_curve_free(&c);
    c = curve(FC_CONST, FC_H_AUTO_CLAMPED, 2, (double[]){0, 0, 10, 10});
    NEAR(fc_curve_eval(&c, 5), 0, 1e-12);
    NEAR(fc_curve_eval(&c, 9.999), 0, 1e-12);
    NEAR(fc_curve_eval(&c, 10), 10, 1e-12);
    fc_curve_free(&c);
}

static void test_curve_bezier_monotone(void) {
    puts("test_curve_bezier_monotone");
    FcCurve c = curve(FC_BEZIER, FC_H_AUTO_CLAMPED, 2, (double[]){0, 0, 10, 10});
    NEAR(fc_curve_eval(&c, 5), 5, 1e-9);
    double prev = -1;
    for (double f = 0; f <= 10; f += 0.1) {
        double v = fc_curve_eval(&c, f);
        TRUE(v >= prev - 1e-12);
        prev = v;
    }
    fc_curve_free(&c);
}

static void test_curve_auto_clamped_no_overshoot(void) {
    puts("test_curve_auto_clamped_no_overshoot");
    FcCurve c = curve(FC_BEZIER, FC_H_AUTO_CLAMPED, 3, (double[]){0, 0, 10, 10, 20, 0});
    double mx = -1e9;
    for (double f = 0; f <= 20; f += 0.05) mx = fmax(mx, fc_curve_eval(&c, f));
    TRUE(mx <= 10 + 1e-9);
    NEAR(fc_curve_eval(&c, 10), 10, 1e-9);
    fc_curve_free(&c);
    c = curve(FC_BEZIER, FC_H_AUTO, 3, (double[]){0, 0, 10, 10, 20, 0});   // plain auto may overshoot, keys still hit
    NEAR(fc_curve_eval(&c, 10), 10, 1e-9);
    fc_curve_free(&c);
}

static void test_curve_ease_in(void) {
    puts("test_curve_ease_in");
    FcCurve c = curve(FC_BEZIER, FC_H_AUTO_CLAMPED, 2, (double[]){0, 0, 10, 10});
    c.k[0].ease = FC_EASE_IN;   // slow start of the segment after key 0
    fc_curve_recalc(&c);
    TRUE(fc_curve_eval(&c, 0.5) < 0.05);
    NEAR(fc_curve_eval(&c, 10), 10, 1e-9);
    fc_curve_free(&c);
}

static void test_curve_ease_switch(void) {
    puts("test_curve_ease_switch");
    // three keys rising: the middle key's handles slope (auto clamped), so easing shows against them
    FcCurve c = curve(FC_BEZIER, FC_H_AUTO_CLAMPED, 3, (double[]){0, 0, 10, 10, 20, 30});
    FcKey plain0 = c.k[0], plain1 = c.k[1];
    c.k[0].ease = FC_EASE_IN;
    fc_curve_recalc(&c);
    double in = fc_curve_eval(&c, 2);
    c.k[0].ease = FC_EASE_OUT;   // a different preset replaces the first: the start is no longer eased
    fc_curve_recalc(&c);
    double out = fc_curve_eval(&c, 2);
    TRUE(out > in + 0.1);
    NEAR(c.k[0].hr.f, plain0.hr.f, 1e-12);   // the start's handle is the auto one again
    NEAR(c.k[0].hr.v, plain0.hr.v, 1e-12);
    c.k[0].ease = FC_EASE_IN_OUT;
    fc_curve_recalc(&c);
    double both = fc_curve_eval(&c, 8);
    c.k[0].ease = FC_EASE_NONE;   // no easing: both handles as they were before any preset
    fc_curve_recalc(&c);
    TRUE(c.k[0].htr == FC_H_AUTO_CLAMPED && c.k[1].htl == FC_H_AUTO_CLAMPED);
    NEAR(c.k[0].hr.v, plain0.hr.v, 1e-12);
    NEAR(c.k[1].hl.f, plain1.hl.f, 1e-12);
    NEAR(c.k[1].hl.v, plain1.hl.v, 1e-12);
    TRUE(fabs(fc_curve_eval(&c, 8) - both) > 0.1);
    // dragging an eased handle keeps the drag: that side's easing ends
    c.k[0].ease = FC_EASE_IN_OUT;
    fc_curve_recalc(&c);
    fc_curve_set_handle(&c, 1, 0, (FcVec2){8, 5});
    fc_curve_recalc(&c);
    NEAR(c.k[1].hl.v, 5, 1e-12);
    TRUE(c.k[0].ease == FC_EASE_IN);   // the start stays eased
    fc_curve_free(&c);
}

static void test_curve_insert_replaces(void) {
    puts("test_curve_insert_replaces");
    FcCurve c = {0};
    fc_curve_insert(&c, 10, 1);
    fc_curve_insert(&c, 10, 2);
    TRUE(c.n == 1);
    fc_curve_recalc(&c);
    NEAR(fc_curve_eval(&c, 10), 2, 1e-12);
    fc_curve_insert(&c, 0, 5);   // inserted before: stays sorted
    TRUE(c.n == 2 && c.k[0].f == 0 && c.k[1].f == 10);
    fc_curve_delete(&c, 0);
    TRUE(c.n == 1 && c.k[0].f == 10);
    fc_curve_free(&c);
}

static void test_curve_handle_drag(void) {
    puts("test_curve_handle_drag");
    FcCurve c = curve(FC_BEZIER, FC_H_AUTO_CLAMPED, 3, (double[]){0, 0, 10, 5, 20, 0});
    fc_curve_set_handle(&c, 1, 1, (FcVec2){13, 8});   // drag key 1's right handle
    TRUE(c.k[1].htl == FC_H_ALIGNED && c.k[1].htr == FC_H_ALIGNED);
    NEAR(c.k[1].hr.f, 13, 1e-12); NEAR(c.k[1].hr.v, 8, 1e-12);
    // the left handle stays on the line through the key and the right one, on the other side
    double ax = c.k[1].hl.f - 10, ay = c.k[1].hl.v - 5, bx = 3, by = 3;
    NEAR(ax * by - ay * bx, 0, 1e-9);
    TRUE(ax < 0);
    fc_curve_free(&c);
}


static void all_linear(FcShot *sh) {
    for (int c = 0; c < FC_SHOT_CH; c++)
        for (int i = 0; i < sh->ch[c].n; i++) sh->ch[c].k[i].interp = FC_LINEAR;
}

static void test_seq_yaw_shortest(void) {
    puts("test_seq_yaw_shortest");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 100);
    fc_shot_key(&s.shots[0], 0, &(FcPose){{0, 0, 0}, 170, 0, 0, 40}, FC_G_POSE);
    fc_shot_key(&s.shots[0], 10, &(FcPose){{0, 0, 0}, -170, 0, 0, 40}, FC_G_POSE);
    fc_seq_touch(&s);
    FcEval e;
    fc_seq_eval(&s, 5, &e);
    NEAR(fabs(e.pose.yaw), 180, 0.5);
    fc_seq_eval(&s, 0, &e);
    NEAR(e.pose.yaw, 170, 1e-6);
    fc_seq_free(&s);
}

static void test_seq_linear_midpoint(void) {
    puts("test_seq_linear_midpoint");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 100);
    fc_shot_key(&s.shots[0], 0, &(FcPose){{0, 10, 20}, 0, 0, 0, 30}, FC_G_POSE);
    fc_shot_key(&s.shots[0], 20, &(FcPose){{100, 30, 40}, 0, 0, 10, 50}, FC_G_POSE);
    all_linear(&s.shots[0]);
    fc_seq_touch(&s);
    FcEval e;
    fc_seq_eval(&s, 10, &e);
    NEAR(e.pose.pos[0], 50, 1e-9); NEAR(e.pose.pos[1], 20, 1e-9); NEAR(e.pose.pos[2], 30, 1e-9);
    NEAR(e.pose.roll, 5, 1e-9); NEAR(e.pose.fov, 40, 1e-9);
    TRUE(e.shot == 0);
    TRUE((e.groups & FC_G_POSE) == FC_G_POSE && !(e.groups & FC_G_DOF));
    fc_seq_free(&s);
}

static void test_seq_cuts(void) {
    puts("test_seq_cuts");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 100);
    fc_seq_add_shot(&s, "B");
    TRUE(fc_seq_cut_set(&s, 0, 0, 50));                       // the first shot's cut ends at 50
    TRUE(fc_seq_add_cut(&s, (FcCut){50, 100, 1, 10, ""}) == 1);  // then shot B, from its frame 10
    TRUE(fc_seq_add_cut(&s, (FcCut){40, 60, 0, 0, ""}) == -1);   // overlapping: refused
    fc_shot_key(&s.shots[1], 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_shot_key(&s.shots[1], 40, &(FcPose){{40, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    all_linear(&s.shots[1]);
    fc_seq_touch(&s);
    FcEval e;
    fc_seq_eval(&s, 60, &e);
    TRUE(e.shot == 1);
    NEAR(e.shot_frame, 20, 1e-12);
    NEAR(e.pose.pos[0], 20, 1e-9);
    TRUE(fc_seq_cut_at(&s, 49.5) == 0 && fc_seq_cut_at(&s, 50) == 1 && fc_seq_cut_at(&s, 100) == -1);
    fc_seq_cut_set(&s, 0, 0, 0);
    TRUE(s.cuts[0].end == 1);       // at least a frame long
    fc_seq_cut_set(&s, 0, 0, 80);
    TRUE(s.cuts[0].end == 50);      // stops at the next cut
    fc_seq_free(&s);
}

static void test_seq_time_of_day(void) {
    puts("test_seq_time_of_day");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 100);
    int a = fc_curve_insert(&s.time, 0, 1400), b = fc_curve_insert(&s.time, 10, 1480);
    s.time.k[a].interp = s.time.k[b].interp = FC_LINEAR;
    fc_seq_touch(&s);
    FcEval e;
    fc_seq_eval(&s, 5, &e);
    TRUE(e.has_time);
    NEAR(e.time_min, 1440, 1e-9);
    NEAR(fc_time_wrap(1440), 0, 1e-12);
    NEAR(fc_time_wrap(1480), 40, 1e-12);
    NEAR(fc_time_wrap(-20), 1420, 1e-12);
    fc_seq_free(&s);
}

static void test_seq_lookat_stepped(void) {
    puts("test_seq_lookat_stepped");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 100);
    FcCurve *l = &s.shots[0].ch[FC_LOOKAT];
    fc_curve_insert(l, 0, 0);
    fc_curve_insert(l, 10, 1);
    fc_seq_touch(&s);   // the look-at channel is constant whatever its keys say
    FcEval e;
    fc_seq_eval(&s, 9, &e);
    TRUE(e.lookat == 0);
    fc_seq_eval(&s, 10, &e);
    TRUE(e.lookat == 1);
    fc_seq_free(&s);
}

static void test_seq_const_speed(void) {
    puts("test_seq_const_speed");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 100);
    FcShot *sh = &s.shots[0];
    fc_shot_key(sh, 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_shot_key(sh, 10, &(FcPose){{10, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    sh->ch[FC_LOC_X].k[0].ease = FC_EASE_IN;   // a slow start ...
    sh->ch[FC_LOC_X].k[0].const_speed = 1;     // ... that constant speed takes out again
    fc_seq_touch(&s);
    double prev = 0, mn = 1e9, mx = 0;
    FcEval e;
    for (int i = 1; i <= 100; i++) {
        fc_seq_eval(&s, i * 0.1, &e);
        double d = e.pose.pos[0] - prev;
        prev = e.pose.pos[0];
        mn = fmin(mn, d), mx = fmax(mx, d);
    }
    TRUE(mx / mn < 1.01);
    fc_seq_free(&s);
}

// A sequence with something in every part: two shots with keys, three cuts, time of day, a marker.
static void busy_seq(FcSeq *s) {
    fc_seq_new(s, 24, 0, 120);
    fc_seq_add_shot(s, "Wide \"quoted\" name");
    fc_shot_key(&s->shots[0], 0, &(FcPose){{1.5, 2.25, -3}, 10, 5, 0, 35}, FC_G_POSE);
    fc_shot_key(&s->shots[0], 30, &(FcPose){{100, 20, 7}, -150, -20, 12, 60}, FC_G_POSE);
    s->shots[0].ch[FC_LOC_X].k[0].ease = FC_EASE_IN_OUT;
    s->shots[0].ch[FC_LOC_X].k[0].const_speed = 1;
    fc_curve_insert(&s->shots[1].ch[FC_FOCUS], 0, 12.5);
    fc_curve_insert(&s->shots[1].ch[FC_DOF], 10, 0.75);
    fc_curve_insert(&s->shots[1].ch[FC_LOOKAT], 5, 1);
    s->shots[1].look_point[0] = 4, s->shots[1].look_point[2] = -9;
    fc_seq_cut_set(s, 0, 0, 40);
    fc_seq_add_cut(s, (FcCut){40, 80, 1, 0, ""});
    fc_seq_add_cut(s, (FcCut){80, 120, 0, 10, ""});
    fc_curve_insert(&s->time, 0, 1100);
    fc_curve_insert(&s->time, 100, 1500);
    s->markers = calloc(1, sizeof *s->markers);
    s->nmarkers = 1;
    s->markers[0] = (FcMarker){40, "reveal"};
    fc_seq_touch(s);
}

static int same_eval(const FcSeq *a, const FcSeq *b) {
    for (double f = 0; f <= 120; f += 0.5) {
        FcEval x, y;
        fc_seq_eval(a, f, &x);
        fc_seq_eval(b, f, &y);
        if (x.shot != y.shot || x.groups != y.groups || x.lookat != y.lookat || x.has_time != y.has_time) return 0;
        double dx[] = {x.pose.pos[0], x.pose.pos[1], x.pose.pos[2], x.pose.yaw, x.pose.pitch, x.pose.roll, x.pose.fov,
                       x.focus, x.dof, x.time_min};
        double dy[] = {y.pose.pos[0], y.pose.pos[1], y.pose.pos[2], y.pose.yaw, y.pose.pitch, y.pose.roll, y.pose.fov,
                       y.focus, y.dof, y.time_min};
        for (int i = 0; i < 10; i++)
            if (fabs(dx[i] - dy[i]) > 1e-9) return 0;
    }
    return 1;
}

static void test_json_roundtrip(void) {
    puts("test_json_roundtrip");
    FcSeq a, b;
    busy_seq(&a);
    char *text;
    size_t len;
    char err[200];
    snprintf(a.cuts[1].name, sizeof a.cuts[1].name, "close \"up\"");   // a named cut; the others take their shot's
    TRUE(fc_json_save(&a, &text, &len) == 0);
    TRUE(fc_json_load(text, len, &b, err, sizeof err) == 0);
    TRUE(same_eval(&a, &b));
    TRUE(!strcmp(b.cuts[1].name, "close \"up\"") && !b.cuts[0].name[0]);
    TRUE(b.fps == 24 && b.nshots == 2 && b.ncuts == 3 && b.nmarkers == 1);
    TRUE(!strcmp(b.shots[1].name, "Wide \"quoted\" name") && !strcmp(b.markers[0].name, "reveal"));
    TRUE(b.shots[0].ch[FC_LOC_X].k[0].ease == FC_EASE_IN_OUT && b.shots[0].ch[FC_LOC_X].k[0].const_speed == 1);
    NEAR(b.shots[1].look_point[2], -9, 0);
    free(text);
    fc_seq_free(&a), fc_seq_free(&b);
}

static void test_point_channels_eval(void) {
    puts("test_point_channels_eval");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 100);
    FcShot *sh = &s.shots[0];
    sh->look_point[0] = 7, sh->look_point[1] = 8, sh->look_point[2] = 9;
    FcEval e;
    fc_shot_eval(sh, 5, &e);   // no keys: the shot's look_point, damping 0
    NEAR(e.point[0], 7, 0); NEAR(e.point[1], 8, 0); NEAR(e.point[2], 9, 0);
    NEAR(e.damping, 0, 0);
    TRUE(!(e.groups & (FC_G_POINT | FC_G_DAMP)));
    for (int i = 0; i < 3; i++) {
        fc_curve_insert(&sh->ch[FC_PT_X + i], 0, 0);
        fc_curve_insert(&sh->ch[FC_PT_X + i], 10, 10 * (i + 1));
    }
    fc_curve_insert(&sh->ch[FC_DAMP], 0, 0);
    fc_curve_insert(&sh->ch[FC_DAMP], 10, 1);
    for (int c = FC_DAMP; c <= FC_PT_Z; c++) sh->ch[c].k[0].interp = sh->ch[c].k[1].interp = FC_LINEAR;
    fc_seq_touch(&s);
    fc_shot_eval(sh, 5, &e);
    NEAR(e.point[0], 5, 1e-9); NEAR(e.point[1], 10, 1e-9); NEAR(e.point[2], 15, 1e-9);
    NEAR(e.damping, 0.5, 1e-9);
    TRUE((e.groups & FC_G_POINT) && (e.groups & FC_G_DAMP));
    TRUE(fc_group_channels(FC_G_DAMP) == 1u << FC_DAMP);
    TRUE(fc_group_channels(FC_G_POINT) == 7u << FC_PT_X);
    TRUE(fc_shot_delete_keys(sh, FC_G_POINT, NAN) == 6);
    s.shots[0].actor = 5, s.shots[0].actor_last[1] = 2.5;
    int d = fc_seq_dup_shot(&s, 0);   // a copy keeps the target data
    TRUE(s.shots[d].actor == 5);
    NEAR(s.shots[d].actor_last[1], 2.5, 0);
    TRUE(s.shots[d].ch[FC_DAMP].n == 2);
    fc_seq_free(&s);
}

static void test_json_actor_roundtrip(void) {
    puts("test_json_actor_roundtrip");
    FcSeq a, b;
    busy_seq(&a);
    a.shots[1].actor = 0x1234, a.shots[1].actor_last[0] = 1.25, a.shots[1].actor_last[1] = -2, a.shots[1].actor_last[2] = 3e5;
    a.shots[1].actor_live = 1, a.shots[1].actor_epoch = 9;
    fc_curve_insert(&a.shots[1].ch[FC_DAMP], 0, 0.75);
    fc_curve_insert(&a.shots[1].ch[FC_PT_Y], 3, 42);
    fc_seq_touch(&a);
    char *text;
    size_t len;
    char err[200];
    TRUE(fc_json_save(&a, &text, &len) == 0);
    TRUE(fc_json_load(text, len, &b, err, sizeof err) == 0);
    TRUE(b.shots[1].actor == 0x1234);
    NEAR(b.shots[1].actor_last[0], 1.25, 0); NEAR(b.shots[1].actor_last[1], -2, 0); NEAR(b.shots[1].actor_last[2], 3e5, 0);
    TRUE(b.shots[1].actor_live == 0 && b.shots[1].actor_epoch == 0);   // runtime only: a reference is lost after a load
    TRUE(b.shots[0].actor == 0);
    NEAR(b.shots[1].ch[FC_DAMP].k[0].v, 0.75, 0);
    NEAR(b.shots[1].ch[FC_PT_Y].k[0].v, 42, 0);
    TRUE(same_eval(&a, &b));
    free(text);
    fc_seq_free(&a), fc_seq_free(&b);
    const char *bad = "{\"format\": 1, \"fps\": 30, \"start\": 0, \"end\": 10, \"shots\": [{\"name\": \"a\", "
                      "\"actor\": {\"handle\": 3, \"last\": [1, 2]}, \"channels\": {}}], \"cuts\": [[0, 10, 0, 0]]}";
    TRUE(fc_json_load(bad, strlen(bad), &b, err, sizeof err) != 0);   // a malformed actor is refused
}

static void test_json_old_lookat(void) {
    puts("test_json_old_lookat");
    const char *old = "{\"format\": 1, \"fps\": 30, \"start\": 0, \"end\": 100, \"shots\": [{\"name\": \"a\", "
                      "\"look_point\": [3, 4, 5], \"channels\": {\"lookat\": [[0, 1, 0, 1, 0, 1, 2, 0, 0, 0, 0], "
                      "[20, 2, 20, 2, 20, 2, 2, 0, 0, 0, 0]]}}], \"cuts\": [[0, 100, 0, 0]], \"time\": [], \"markers\": []}";
    FcSeq a, b;
    char err[200];
    TRUE(fc_json_load(old, strlen(old), &a, err, sizeof err) == 0);
    FcEval e;
    fc_seq_eval(&a, 10, &e);
    TRUE(e.lookat == 1 && (e.groups & FC_G_LOOKAT));
    fc_seq_eval(&a, 25, &e);
    TRUE(e.lookat == 2);
    NEAR(e.damping, 0, 0);
    NEAR(e.point[0], 3, 0); NEAR(e.point[1], 4, 0); NEAR(e.point[2], 5, 0);
    TRUE(a.shots[0].actor == 0 && a.shots[0].actor_live == 0);
    char *text;
    size_t len;
    TRUE(fc_json_save(&a, &text, &len) == 0);
    TRUE(fc_json_load(text, len, &b, err, sizeof err) == 0);
    TRUE(b.shots[0].ch[FC_LOOKAT].n == 2 && b.shots[0].ch[FC_LOOKAT].k[0].f == 0 && b.shots[0].ch[FC_LOOKAT].k[1].f == 20);
    for (double f = 0; f < 100; f += 3) {
        FcEval x, y;
        fc_seq_eval(&a, f, &x), fc_seq_eval(&b, f, &y);
        TRUE(x.lookat == y.lookat && x.damping == y.damping);
    }
    free(text);
    fc_seq_free(&a), fc_seq_free(&b);
}

static void test_json_rejects(void) {
    puts("test_json_rejects");
    FcSeq a, out;
    busy_seq(&a);
    char *text;
    size_t len;
    fc_json_save(&a, &text, &len);
    const char *bad[] = {
        "",                                                     // empty
        "{\"format\": 1, \"fps\": 30",                            // truncated
        "{\"format\": 2, \"fps\": 30, \"start\": 0, \"end\": 10, \"shots\": [], \"cuts\": []}",   // a newer format
        "{\"format\": 1, \"fps\": \"thirty\", \"start\": 0, \"end\": 10, \"shots\": [], \"cuts\": []}",
        "[1, 2, 3]",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char err[200] = "";
        memset(&out, 0x5a, sizeof out);   // untouched on error: still the pattern afterwards
        TRUE(fc_json_load(bad[i], strlen(bad[i]), &out, err, sizeof err) != 0);
        TRUE(err[0] != 0);
        TRUE(((unsigned char *)&out)[0] == 0x5a && ((unsigned char *)&out)[sizeof out - 1] == 0x5a);
    }
    TRUE(fc_json_load(text, len / 2, &out, (char[64]){0}, 64) != 0);   // the real file cut in half
    free(text);
    fc_seq_free(&a);
}

static void test_seq_dup_delete_shot(void) {
    puts("test_seq_dup_delete_shot");
    FcSeq s;
    busy_seq(&s);   // shots 0 and 1; cuts 0 -> shot 0, 1 -> shot 1, 2 -> shot 0
    int d = fc_seq_dup_shot(&s, 0);
    TRUE(d == 2 && s.nshots == 3 && !strcmp(s.shots[2].name, "Shot 1 copy"));
    TRUE(s.shots[2].ch[FC_LOC_X].n == s.shots[0].ch[FC_LOC_X].n);
    s.shots[2].ch[FC_LOC_X].k[0].v = 999;   // a deep copy: the original is not changed
    TRUE(s.shots[0].ch[FC_LOC_X].k[0].v != 999);
    fc_seq_add_cut(&s, (FcCut){0, 0, 2, 0, ""});   // refused (empty); shot 2 has no cut
    fc_seq_delete_shot(&s, 0);                 // its two cuts go, later shots move down
    TRUE(s.nshots == 2 && s.ncuts == 1 && s.cuts[0].shot == 0 && s.cuts[0].start == 40);
    TRUE(!strcmp(s.shots[1].name, "Shot 1 copy"));
    fc_seq_delete_shot(&s, 1);
    fc_seq_delete_shot(&s, 0);   // the last shot stays: a sequence always has one
    TRUE(s.nshots == 1);
    fc_seq_free(&s);
}

static void test_doc_undo_redo(void) {
    puts("test_doc_undo_redo");
    fc_doc_new(30, 0, 600);
    FcDoc *d = fc_doc();
    TRUE(!fc_doc_dirty());
    fc_doc_edit_begin();
    fc_shot_key(&d->seq.shots[0], 10, &(FcPose){{1, 2, 3}, 0, 0, 0, 40}, FC_G_LOC);
    TRUE(fc_doc_dirty());
    TRUE(d->seq.shots[0].ch[FC_LOC_X].n == 1);
    TRUE(fc_doc_undo());
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 0);
    TRUE(fc_doc_redo());
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 1);
    TRUE(!fc_doc_redo());   // nothing more to redo
}

static void test_doc_undo_cap(void) {
    puts("test_doc_undo_cap");
    fc_doc_new(30, 0, 600);
    for (int i = 0; i < 250; i++) {
        fc_doc_edit_begin();
        fc_shot_key(&fc_doc()->seq.shots[0], i, &(FcPose){{i, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    }
    int n = 0;
    while (fc_doc_undo()) n++;
    TRUE(n == 200);
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 50);   // the 50 oldest edits are beyond undo
}

static void test_doc_save_load(void) {
    puts("test_doc_save_load");
    const char *dir = getenv("FC_TEST_DIR");
    if (!dir) {   // never write into the working directory
        puts("  FAIL: FC_TEST_DIR is not set (cinematic/tests/freecam_seq_test.py sets it)");
        fails++;
        return;
    }
    char path[1024], err[200];
    snprintf(path, sizeof path, "%s/seq.json", dir);
    fc_doc_new(30, 0, 600);
    fc_doc_edit_begin();
    fc_shot_key(&fc_doc()->seq.shots[0], 5, &(FcPose){{7, 8, 9}, 0, 0, 0, 40}, FC_G_LOC);
    TRUE(fc_doc_dirty());
    TRUE(fc_doc_save(path) == 0);
    TRUE(!fc_doc_dirty());
    fc_doc_new(30, 0, 600);
    TRUE(fc_doc_load(path, err, sizeof err) == 0);
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 1 && !fc_doc_dirty());
    TRUE(!strcmp(fc_doc()->path, path));
    TRUE(fc_doc_load("/nonexistent/x.json", err, sizeof err) != 0 && err[0]);
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 1);   // a failed load leaves the open sequence alone
}

// Saving goes through the port's platform layer (runtime/platform), so it behaves the same on Windows, where a plain
// rename cannot replace a file: a second save over the first, folder names with letters beyond ASCII, a folder that is
// missing, and a file the player made read-only, which is left as it is.
static void test_doc_save_twice(void) {
    puts("test_doc_save_twice");
    const char *dir = getenv("FC_TEST_DIR");
    if (!dir) return;
    char sub[1024], path[1024], err[200], tmp[1100];
    snprintf(sub, sizeof sub, "%s/s\xc3\xa9quence \xe6\x97\xa5\xe6\x9c\xac", dir);   // "séquence 日本"
    plat_file_mkdir_p(sub);
    snprintf(path, sizeof path, "%s/a.json", sub);
    plat_file_set_readonly(path, 0);
    plat_file_delete(path);
    fc_doc_new(30, 0, 600);
    fc_shot_key(&fc_doc()->seq.shots[0], 5, &(FcPose){{1, 2, 3}, 0, 0, 0, 40}, FC_G_LOC);
    TRUE(fc_doc_save(path) == 0);
    fc_shot_key(&fc_doc()->seq.shots[0], 9, &(FcPose){{4, 5, 6}, 0, 0, 0, 40}, FC_G_LOC);
    TRUE(fc_doc_save(path) == 0);   // over the first
    fc_doc_new(30, 0, 600);
    TRUE(fc_doc_load(path, err, sizeof err) == 0);
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 2);   // the second save's content
    snprintf(path, sizeof path, "%s/missing/b.json", sub);
    TRUE(fc_doc_save(path) != 0);
    snprintf(tmp, sizeof tmp, "%s/missing", sub);
    TRUE(!plat_dir_exists(tmp));   // nothing made there
    snprintf(path, sizeof path, "%s/a.json", sub);
    TRUE(plat_file_set_readonly(path, 1));
    int64_t before = plat_file_size(path);
    fc_doc_new(30, 0, 600);
    TRUE(fc_doc_save(path) != 0);   // read-only: refused
    TRUE(plat_file_size(path) == before);
    plat_file_set_readonly(path, 0);
}

extern FcPose stub_pose;   // cinematic/tests/freecam_stub.c: what the player sent to the freecam

// A fresh document with location keys at the given frames of shot 0 (x = frame), the player at frame 0.
static FcShot *fresh(int n, const int *frames) {
    fc_doc_new(30, 0, 600);
    FcShot *sh = &fc_doc()->seq.shots[0];
    for (int i = 0; i < n; i++) fc_shot_key(sh, frames[i], &(FcPose){{frames[i], 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_seq_touch(&fc_doc()->seq);
    FcPlayer *pl = fc_player();
    *pl = (FcPlayer){0};
    pl->dir = 1, pl->loop = 1;
    return sh;
}

static void test_player_play_loop(void) {
    puts("test_player_play_loop");
    fresh(0, NULL);
    FcPlayer *pl = fc_player();
    pl->playing = 1;
    for (int i = 0; i < 60; i++) fc_player_tick(1 / 60.0);   // 1 s at 30 fps: 30 frames
    NEAR(pl->frame, 30, 1e-6);
    fc_player_goto(599);
    fc_player_tick(2 / 30.0);
    NEAR(pl->frame, 1, 1e-6);   // wrapped into [0, 600)
    pl->loop = 0;
    fc_player_goto(599);
    fc_player_tick(2 / 30.0);
    TRUE(!pl->playing);          // without loop it stops at the end
    NEAR(pl->frame, 599, 1e-6);
}

// Capture mode (fc_capture.c): each tick is one presented frame and advances exactly one frame, whatever the real time
// between presents; playback stops on the range's last frame, without looping.
static void test_player_capture_tick(void) {
    puts("test_player_capture_tick");
    fresh(0, NULL);
    FcPlayer *pl = fc_player();
    pl->playing = 1, pl->capture = 1;
    fc_player_tick(0.5);   // half a second at 30 fps: still one frame
    NEAR(pl->frame, 1, 1e-9);
    fc_player_tick(1 / 600.0);
    NEAR(pl->frame, 2, 1e-9);
    fc_player_goto(598);
    fc_player_tick(0.5);
    NEAR(pl->frame, 599, 1e-9);
    TRUE(pl->playing);
    fc_player_tick(0.5);   // past the last frame: stays on it and stops, loop or not
    NEAR(pl->frame, 599, 1e-9);
    TRUE(!pl->playing);
}

static void test_player_jump_key(void) {
    puts("test_player_jump_key");
    fresh(3, (int[]){0, 10, 20});
    fc_player_goto(3);
    fc_player_jump_key(+1);
    NEAR(fc_player()->frame, 10, 0);
    fc_player_jump_key(+1);
    NEAR(fc_player()->frame, 20, 0);
    fc_player_jump_key(+1);
    NEAR(fc_player()->frame, 20, 0);   // no later key: stays
    fc_player_jump_key(-1);
    NEAR(fc_player()->frame, 10, 0);
}

static void test_player_lock_view(void) {
    puts("test_player_lock_view");
    FcShot *sh = fresh(2, (int[]){0, 10});
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < sh->ch[c].n; i++) sh->ch[c].k[i].interp = FC_LINEAR;
    fc_player()->lock_view = 1;
    stub_pose = (FcPose){{0, 99, 0}, 33, 0, 0, 55};
    fc_player_goto(5);
    fc_player_tick(1 / 60.0);
    NEAR(stub_pose.pos[0], 5, 1e-9);   // location follows the sequence ...
    NEAR(stub_pose.yaw, 33, 1e-12);    // ... channels without keys stay as the freecam has them
    NEAR(stub_pose.fov, 55, 1e-12);
    stub_pose.pos[0] = 42;             // flying while the playhead is still is not undone
    fc_player_tick(1 / 60.0);
    NEAR(stub_pose.pos[0], 42, 1e-12);
}

static void test_player_insert_autokey(void) {
    puts("test_player_insert_autokey");
    FcShot *sh = fresh(0, NULL);
    fc_player_goto(12);
    stub_pose = (FcPose){{1, 2, 3}, 10, 5, 0, 40};
    fc_player_insert(FC_G_POSE);
    TRUE(sh->ch[FC_LOC_X].n == 1 && sh->ch[FC_FOV].n == 1 && sh->ch[FC_LOC_X].k[0].f == 12);
    fc_player_delete_at_playhead();
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 0 && fc_doc()->seq.shots[0].ch[FC_FOV].n == 0);
    fc_player()->autokey = 1;
    fc_player_goto(20);
    FcPose p = {{1, 2, 3}, 10, 5, 0, 40};
    fc_player_pose_changed(&p);        // the first pose seen: nothing to compare with
    p.fov = 50;
    fc_player_pose_changed(&p);        // only the lens changed
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_FOV].n == 1 && sh->ch[FC_LOC_X].n == 0 && sh->ch[FC_ROT_W].n == 0);
    NEAR(fc_curve_eval(&sh->ch[FC_FOV], 20), 50, 1e-9);
    p.fov = 51;
    fc_player_pose_changed(&p);        // the same movement: no new undo step
    p.fov = 52;
    fc_player_pose_changed(&p);
    TRUE(fc_doc_undo());
    TRUE(fc_doc()->seq.shots[0].ch[FC_FOV].n == 0);   // one undo takes the whole movement back
}


extern FcDof stub_dof;          // cinematic/tests/freecam_stub.c: the freecam's depth of field
extern FcAim stub_aim;          // its look-at mode
extern double stub_player[3];   // the player's position, NAN none
extern int stub_lookat;         // the look-at key the player last sent

// I over the depth of field keys its focus and strength; playback applies them and turns the freecam's on
static void test_player_dof_keys(void) {
    puts("test_player_dof_keys");
    FcShot *sh = fresh(0, NULL);
    stub_dof = (FcDof){0, 4, 0.25};
    fc_player_insert(FC_G_DOF);
    fc_player_goto(30);
    stub_dof = (FcDof){0, 40, 0.75};
    fc_player_insert(FC_G_DOF);
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_FOCUS].n == 2 && sh->ch[FC_DOF].n == 2 && sh->ch[FC_LOC_X].n == 0);
    stub_dof = (FcDof){0, 1, 0};
    fc_player_goto(0);
    fc_player()->playing = 1;
    fc_player_tick(0);
    TRUE(stub_dof.on);
    NEAR(stub_dof.focus, 4, 1e-9); NEAR(stub_dof.strength, 0.25, 1e-9);
    fc_player_goto(30);
    fc_player_tick(0);
    NEAR(stub_dof.focus, 40, 1e-9); NEAR(stub_dof.strength, 0.75, 1e-9);
    fc_player()->playing = 0;
}

// A look-at key (stepped): while it says the player, the orientation is computed toward them rather than interpolated,
// the roll kept, and the game thread is told (freecam_lookat_play); a point key looks at the shot's point
static void test_player_lookat_keys(void) {
    puts("test_player_lookat_keys");
    FcShot *sh = fresh(0, NULL);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 5, 40};
    fc_player_insert(FC_G_POSE);   // a rotation key looking along +Z
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    fc_player_insert(FC_G_LOOKAT);   // free flight keys none: the curve holds its first value before its first key
    stub_aim = (FcAim){FC_MODE_LOOKAT, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    fc_player_goto(10);
    fc_player_insert(FC_G_LOOKAT);
    stub_aim = (FcAim){FC_MODE_LOOKAT, FC_AIM_POINT, {0, 0, -10}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    fc_player_goto(20);
    fc_player_insert(FC_G_LOOKAT);
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_LOOKAT].n == 3 && sh->ch[FC_LOOKAT].k[1].interp == FC_CONST);
    NEAR(sh->look_point[2], -10, 0);
    stub_player[0] = 10, stub_player[1] = -FC_LOOK_HEIGHT, stub_player[2] = 0;   // its head at (10, 0, 0)
    FcPlayer *pl = fc_player();
    fc_player_goto(5);
    pl->playing = 1;
    fc_player_tick(0);
    TRUE(stub_lookat == FC_AIM_NONE);
    NEAR(stub_pose.yaw, 0, 1e-9);
    fc_player_goto(12);
    fc_player_tick(0);
    TRUE(stub_lookat == FC_AIM_PLAYER);
    NEAR(stub_pose.yaw, 90, 1e-9); NEAR(stub_pose.pitch, 0, 1e-9); NEAR(stub_pose.roll, 5, 1e-9);
    fc_player_goto(25);
    fc_player_tick(0);
    TRUE(stub_lookat == FC_AIM_POINT);
    NEAR(fabs(stub_pose.yaw), 180, 1e-9);
    pl->playing = 0;
    fc_player_tick(0);
    TRUE(stub_lookat == FC_AIM_NONE);   // stopped: the live mode aims again
    stub_player[0] = stub_player[1] = stub_player[2] = NAN;
}

extern FcActor stub_actors[4];   // cinematic/tests/freecam_stub.c: the characters freecam_actor_pos finds
extern int stub_nactors;
extern uint32_t stub_epoch;

// Undo goes through the sequence's JSON, which leaves out whether an actor is live: an unrelated edit undone keeps a
// picked actor live (and its epoch); one found lost since stays lost.
static void test_doc_undo_keeps_actor_live(void) {
    puts("test_doc_undo_keeps_actor_live");
    FcShot *sh = fresh(0, NULL);
    sh->actor = 0x80123456u, sh->actor_live = 1, sh->actor_epoch = 7;
    sh->actor_last[0] = 1, sh->actor_last[1] = 2, sh->actor_last[2] = 3;
    fc_doc_edit_begin();   // an unrelated edit
    fc_shot_key(&fc_doc()->seq.shots[0], 10, &(FcPose){{5, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_doc()->seq.shots[0].actor_last[0] = 4;   // tracked on meanwhile
    TRUE(fc_doc_undo());
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_LOC_X].n == 0);
    TRUE(sh->actor == 0x80123456u && sh->actor_live == 1 && sh->actor_epoch == 7);
    NEAR(sh->actor_last[0], 4, 0);   // the newer last position comes along
    TRUE(fc_doc_redo());
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_LOC_X].n == 1 && sh->actor_live == 1 && sh->actor_epoch == 7);
    // undo of a shot duplicate (shots move): still live
    fc_doc_edit_begin();
    fc_seq_dup_shot(&fc_doc()->seq, 0);
    TRUE(fc_doc()->seq.nshots == 2 && fc_doc()->seq.shots[1].actor_live == 1);
    TRUE(fc_doc_undo());
    TRUE(fc_doc()->seq.nshots == 1 && fc_doc()->seq.shots[0].actor_live == 1);
    // lost since the snapshot: undo does not bring it back
    fc_doc_edit_begin();
    fc_shot_key(&fc_doc()->seq.shots[0], 20, &(FcPose){{6, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_doc()->seq.shots[0].actor_live = 0;
    TRUE(fc_doc_undo());
    TRUE(fc_doc()->seq.shots[0].actor_live == 0);
}

// Each camera yaw of a capture-mode play of the whole range (fc_capture.c builds its table this way)
static void play_yaws(double *yaw, int n) {
    FcPlayer *pl = fc_player();
    pl->capture = 1, pl->playing = 1, pl->dir = 1, pl->loop = 0, pl->view_from_freecam = 0;
    pl->frame = fc_doc()->seq.start - 1;
    for (int i = 0; i < n; i++) fc_player_tick(0), yaw[i] = stub_pose.yaw;
    pl->capture = 0, pl->playing = 0;
}

// I over Damping keys it (the panel's value); playback and capture trail the target by it, deterministically (the
// same yaws twice), starting on the target at playback start and at a cut; lock camera to view is undamped.
static void test_player_damping(void) {
    puts("test_player_damping");
    FcShot *sh = fresh(0, NULL);
    fc_doc_new(30, 0, 30);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    stub_aim = (FcAim){FC_MODE_LOOKAT, FC_AIM_POINT, {0, 0, 10}, 10, 10, 0, 0, 0.5, {0, {0, 0, 0}, 0, 0}};
    fc_player_insert(FC_G_LOOKAT | FC_G_DAMP);
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_DAMP].n == 1);
    NEAR(sh->ch[FC_DAMP].k[0].v, 0.5, 0);
    // the point moves from straight ahead (+Z) to the right (+X) over the shot
    fc_curve_insert(&sh->ch[FC_PT_X], 0, 0), fc_curve_insert(&sh->ch[FC_PT_X], 29, 10);
    sh->ch[FC_PT_X].k[0].interp = FC_LINEAR;
    fc_seq_touch(&fc_doc()->seq);
    double a[30], b[30], rigid[30];
    play_yaws(a, 30);
    play_yaws(b, 30);
    TRUE(!memcmp(a, b, sizeof a));   // bit-identical
    NEAR(a[0], 0, 1e-9);             // on the target at the start
    fc_curve_delete(&fc_doc()->seq.shots[0].ch[FC_DAMP], 0);
    play_yaws(rigid, 30);
    NEAR(rigid[15], atan2(10.0 * 15 / 29, 10) / (M_PI / 180), 1e-6);
    TRUE(a[15] > 1 && a[15] < rigid[15] - 1);   // trailing
    fc_curve_insert(&fc_doc()->seq.shots[0].ch[FC_DAMP], 0, 0.5);
    fc_seq_touch(&fc_doc()->seq);
    fc_seq_blade(&fc_doc()->seq, 15, 0);   // a cut at 15 showing the same shot on: the aim starts there again
    play_yaws(b, 30);
    NEAR(b[15], rigid[15], 1e-9);
    TRUE(b[14] == a[14] && b[16] < rigid[16]);
    FcPlayAim pa;
    fc_player_aim(&pa);
    TRUE(pa.target == FC_AIM_POINT);
    // lock camera to view: the playhead's aim, undamped
    FcPlayer *pl = fc_player();
    pl->lock_view = 1;
    fc_player_goto(20);
    fc_player_tick(0);
    NEAR(stub_pose.yaw, rigid[20], 1e-9);
    fc_player_aim(&pa);
    TRUE(pa.damping == 0);
    NEAR(stub_aim.damping, 0.5, 0);   // the keyed damping shows in the panel
    pl->lock_view = 0;
    stub_aim.mode = FC_MODE_FREE, stub_aim.damping = 0;
}

// Path markers (fc_player_path_aim): the pose of the damped playback at a frame, simulated from the frame's cut start
// without touching playback or the document; equal to what stepping playback frame by frame puts on the freecam.
static void play_poses(FcPose *out, int n) {
    FcPlayer *pl = fc_player();
    pl->capture = 1, pl->playing = 1, pl->dir = 1, pl->loop = 0, pl->view_from_freecam = 0;
    pl->frame = fc_doc()->seq.start - 1;
    for (int i = 0; i < n; i++) fc_player_tick(0), out[i] = stub_pose;
    pl->capture = 0, pl->playing = 0;
}

static void test_path_aim_matches_playback(void) {
    puts("test_path_aim_matches_playback");
    fresh(0, NULL);
    fc_doc_new(30, 0, 30);
    FcShot *sh = &fc_doc()->seq.shots[0];
    fc_shot_key(sh, 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_shot_key(sh, 29, &(FcPose){{-4, 1, 3}, 0, 0, 0, 40}, FC_G_LOC);
    fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_POINT);
    fc_curve_insert(&sh->ch[FC_DAMP], 0, 0.5);
    fc_curve_insert(&sh->ch[FC_PT_X], 0, 0), fc_curve_insert(&sh->ch[FC_PT_X], 29, 10);
    sh->ch[FC_PT_X].k[0].interp = FC_LINEAR;
    fc_curve_insert(&sh->ch[FC_PT_Z], 0, 10);
    fc_seq_touch(&fc_doc()->seq);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    FcPose want[30], got;
    play_poses(want, 30);
    FcAim before = stub_aim;   // playback keys the panel's damping: the marker sampling must not change anything more
    FcSeq *s = &fc_doc()->seq;
    int bad = 0;
    for (int i = 0; i < 30; i++) {   // out of order too: the cache extends and reads back
        int f = (i * 7) % 30;
        TRUE(fc_player_path_aim(s, f, &got) == 1);
        bad += fabs(got.yaw - want[f].yaw) > 1e-9 || fabs(got.pitch - want[f].pitch) > 1e-9 ||
               fabs(got.pos[0] - want[f].pos[0]) > 1e-9 || fabs(got.pos[2] - want[f].pos[2]) > 1e-9;
    }
    TRUE(bad == 0);
    TRUE(want[15].yaw > 1);          // it trails: the test is not about rigid aim
    TRUE(!memcmp(&before, &stub_aim, sizeof before));   // no live state touched
    // edited keys: the cache is rebuilt
    fc_curve_insert(&s->shots[0].ch[FC_PT_X], 29, 20);
    fc_seq_touch(s);
    play_poses(want, 30);
    fc_player_path_aim(s, 25, &got);
    NEAR(got.yaw, want[25].yaw, 1e-9);
    // a second cut showing the shot on starts the aim again there
    fc_seq_blade(s, 15, 0);
    play_poses(want, 30);
    fc_player_path_aim(s, 20, &got);
    NEAR(got.yaw, want[20].yaw, 1e-9);
    fc_player_path_aim(s, 15, &got);
    NEAR(got.yaw, want[15].yaw, 1e-9);
    // a gap: none
    TRUE(fc_player_path_aim(s, 99, &got) == 0);
    // a lost actor is aimed at its last position
    fc_doc_new(30, 0, 30);
    s = &fc_doc()->seq;
    sh = &s->shots[0];
    fc_shot_key(sh, 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_ACTOR);
    sh->actor = 0x00280005u, sh->actor_live = 0, sh->actor_epoch = 3;
    sh->actor_last[0] = 10, sh->actor_last[1] = 0, sh->actor_last[2] = 0;
    fc_seq_touch(s);
    stub_nactors = 0, stub_epoch = 3;
    TRUE(fc_player_path_aim(s, 5, &got) == 1);
    NEAR(got.yaw, 90, 1e-9);
    TRUE(sh->actor_live == 0 && sh->actor_last[0] == 10);
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
}

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

// a shot with location keys over [a, b] on its own frames, point target moving in X, damping 0.5
static void point_shot(FcShot *sh, int a, int b) {
    fc_shot_key(sh, a, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_shot_key(sh, b, &(FcPose){{-4, 1, 3}, 0, 0, 0, 40}, FC_G_LOC);
    fc_curve_insert(&sh->ch[FC_LOOKAT], a, FC_AIM_POINT);
    fc_curve_insert(&sh->ch[FC_DAMP], a, 0.5);
    fc_curve_insert(&sh->ch[FC_PT_X], a, 0), fc_curve_insert(&sh->ch[FC_PT_X], b, 10);
    fc_curve_insert(&sh->ch[FC_PT_Z], a, 10);
}

static int same_yaw(const FcPose *a, const FcPose *b) {
    return fabs(a->yaw - b->yaw) < 1e-9 && fabs(a->pitch - b->pitch) < 1e-9 && fabs(a->pos[0] - b->pos[0]) < 1e-9;
}

// Shot only (fc_player_path_aim_shot) and a cut whose shot frames differ from its own (shift != 0) both equal playback.
static void test_path_aim_shot_and_shift(void) {
    puts("test_path_aim_shot_and_shift");
    fresh(0, NULL);
    fc_doc_new(30, 0, 30);
    FcSeq *s = &fc_doc()->seq;
    point_shot(&s->shots[0], 0, 29);
    fc_seq_touch(s);
    FcPlayer *pl = fc_player();
    pl->edit_shot = 1, pl->sel_shot = 0;
    FcPose want[30], got;
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    play_poses(want, 30);
    int bad = 0;
    for (int f = 0; f < 30; f++) bad += !(fc_player_path_aim_shot(s, 0, f, &got) == 1 && same_yaw(&got, &want[f]));
    TRUE(bad == 0);
    TRUE(want[15].yaw > 1);
    pl->edit_shot = 0;
    // the cut [10, 40) shows the shot from its frame 100
    fc_doc_new(30, 0, 60);
    s = &fc_doc()->seq;
    fc_seq_cut_set(s, 0, 10, 40);
    s->cuts[0].offset = 100;
    point_shot(&s->shots[0], 100, 129);
    fc_seq_touch(s);
    FcPose w2[60];
    play_poses(w2, 60);
    bad = 0;
    for (int f = 10; f < 40; f++) bad += !(fc_player_path_aim(s, f, &got) == 1 && same_yaw(&got, &w2[f]));
    TRUE(bad == 0);
    TRUE(w2[25].yaw > 1);
    TRUE(fc_player_path_aim(s, 5, &got) == 0 && fc_player_path_aim(s, 45, &got) == 0);   // the gaps
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
}

// The cache restarts a player-target shot when the player moves, never a point-target shot; a batch checks a run once
// but the next batch sees an edit; a live actor's fields are not written by sampling; the budget stops and resumes.
static void test_path_cache(void) {
    puts("test_path_cache");
    fresh(0, NULL);
    fc_doc_new(30, 0, 60);
    FcSeq *s = &fc_doc()->seq;
    fc_seq_add_shot(s, "Shot 2");
    fc_seq_cut_set(s, 0, 0, 30);
    fc_seq_add_cut(s, (FcCut){30, 60, 1, 0, ""});
    point_shot(&s->shots[0], 0, 29);
    point_shot(&s->shots[1], 0, 29);
    fc_curve_insert(&s->shots[0].ch[FC_LOOKAT], 0, FC_AIM_PLAYER);   // shot 1 aims at the player, shot 2 at a point
    fc_seq_touch(s);
    stub_player[0] = 0, stub_player[1] = 0, stub_player[2] = 10;
    FcPose a, b, a2, b2;
    TRUE(fc_player_path_aim(s, 20, &a) == 1 && fc_player_path_aim(s, 50, &b) == 1);
    unsigned long e0 = fc_player_path_evals();
    TRUE(fc_player_path_aim(s, 20, &a2) == 1 && fc_player_path_aim(s, 50, &b2) == 1);
    TRUE(fc_player_path_evals() == e0);   // all cached
    stub_player[0] = 8;                    // the player walks
    TRUE(fc_player_path_aim(s, 50, &b2) == 1);
    TRUE(fc_player_path_evals() == e0);   // the point shot stays cached
    TRUE(fc_player_path_aim(s, 20, &a2) == 1);
    TRUE(fc_player_path_evals() > e0 && fabs(a2.yaw - a.yaw) > 1);   // the player shot simulated again, aiming elsewhere
    stub_player[0] = stub_player[1] = stub_player[2] = NAN;
    // a batch checks once: edits between batches are seen, in none outside
    fc_player_path_batch(1000);
    TRUE(fc_player_path_aim(s, 50, &b) == 1);
    fc_player_path_batch(0);
    fc_curve_insert(&s->shots[1].ch[FC_PT_X], 29, 30);
    fc_seq_touch(s);
    TRUE(fc_player_path_aim(s, 50, &b2) == 1 && fabs(b2.yaw - b.yaw) > 0.1);   // outside a batch: at once
    fc_player_path_batch(1000);
    TRUE(fc_player_path_aim(s, 50, &b) == 1);
    fc_player_path_batch(0);
    fc_curve_insert(&s->shots[1].ch[FC_PT_X], 29, 60);
    fc_seq_touch(s);
    fc_player_path_batch(1000);   // the next batch revalidates
    TRUE(fc_player_path_aim(s, 50, &b2) == 1 && fabs(b2.yaw - b.yaw) > 0.1);
    fc_player_path_batch(0);
    // the budget: -1 until the later batches have simulated up to the frame, the same pose then
    fc_curve_insert(&s->shots[1].ch[FC_PT_X], 29, 5);
    fc_seq_touch(s);
    fc_player_path_batch(10);
    TRUE(fc_player_path_aim(s, 50, &b2) == -1);
    fc_player_path_batch(0);
    TRUE(fc_player_path_aim(s, 50, &b) == 1);
    fc_curve_insert(&s->shots[1].ch[FC_PT_X], 29, 7);
    fc_seq_touch(s);
    int rc = -1, tries = 0;
    for (; rc < 0 && tries < 10; tries++) {
        fc_player_path_batch(10);
        rc = fc_player_path_aim(s, 50, &b2);
        fc_player_path_batch(0);
    }
    TRUE(rc == 1 && tries == 3);   // 21 frames in batches of 10
    // a live actor: sampling writes neither actor_live nor actor_last
    fc_doc_new(30, 0, 30);
    s = &fc_doc()->seq;
    FcShot *sh = &s->shots[0];
    fc_shot_key(sh, 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_ACTOR);
    stub_actors[0] = (FcActor){0x00280005u, {0, -1.6, 10}, 1.6}, stub_nactors = 1, stub_epoch = 3;
    sh->actor = 0x00280005u, sh->actor_live = 1, sh->actor_epoch = 3;
    sh->actor_last[0] = 1, sh->actor_last[1] = 2, sh->actor_last[2] = 3;
    fc_seq_touch(s);
    FcShot before = *sh;
    FcPose p;
    TRUE(fc_player_path_aim(s, 5, &p) == 1);
    NEAR(p.yaw, 0, 1e-9);   // aimed at the actor's look point now (straight ahead +Z), not at actor_last
    TRUE(sh->actor_live == before.actor_live && !memcmp(sh->actor_last, before.actor_last, sizeof sh->actor_last));
    stub_nactors = 0;
}

// Cost of the simulation on a 10-minute sequence at 30 fps (18000 frames): all at once, and the budget a picture gets.
static void test_path_cost(void) {
    puts("test_path_cost");
    fresh(0, NULL);
    fc_doc_new(30, 0, 18000);
    FcSeq *s = &fc_doc()->seq;
    for (int k = 0; k < 120; k++) {   // a key every 5 s
        fc_shot_key(&s->shots[0], k * 150, &(FcPose){{k * 3.0, sin(k), cos(k)}, 0, 0, 0, 40}, FC_G_LOC);
        fc_curve_insert(&s->shots[0].ch[FC_PT_X], k * 150, k % 7);
    }
    fc_curve_insert(&s->shots[0].ch[FC_LOOKAT], 0, FC_AIM_POINT);
    fc_curve_insert(&s->shots[0].ch[FC_DAMP], 0, 0.5);
    fc_seq_touch(s);
    FcPose p;
    double t0 = now_ms();
    TRUE(fc_player_path_aim(s, 17999, &p) == 1);
    double full = now_ms() - t0;
    unsigned long e0 = fc_player_path_evals();
    int batches = 0;
    double worst = 0;
    fc_curve_insert(&s->shots[0].ch[FC_PT_X], 150, 99);   // an edit: simulated again in budgeted batches
    fc_seq_touch(s);
    for (int rc = -1; rc < 0; batches++) {
        double t1 = now_ms();
        fc_player_path_batch(2000);
        for (int f = 0; f < 18000 && (rc = fc_player_path_aim(s, f, &p)) >= 0; f += 15) {}
        if (rc >= 0) rc = fc_player_path_aim(s, 17999, &p);
        fc_player_path_batch(0);
        double d = now_ms() - t1;
        worst = d > worst ? d : worst;
    }
    printf("  full simulation of 18000 frames: %.2f ms (%lu evals); budget 2000: %d batches, worst %.2f ms\n", full, e0, batches, worst);
    // Constant speed along every location segment (fc_seq.c loc_frame builds an arc-length table per evaluation): the
    // simulation evaluates the look-at channels only, and a picture whose runs did not change evaluates no pose again.
    for (int c = FC_LOC_X; c <= FC_LOC_Z; c++)
        for (int k = 0; k < s->shots[0].ch[c].n; k++) s->shots[0].ch[c].k[k].const_speed = 1;
    fc_seq_touch(s);
    t0 = now_ms();
    TRUE(fc_player_path_aim(s, 17999, &p) == 1);
    full = now_ms() - t0;
    // pictures of markers every 15 frames (0.5 s) until one gets through (the arc-length tables of the markers' poses
    // come out of the budget too), then a steady one
    int pics = 0, rc = -1;
    worst = 0;
    for (; rc < 0 && pics < 100; pics++) {
        double t1 = now_ms();
        fc_player_path_batch(2000);
        for (int f = 0; f < 18000 && (rc = fc_player_path_aim(s, f, &p)) >= 0; f += 15) {}
        fc_player_path_batch(0);
        double d = now_ms() - t1;
        worst = d > worst ? d : worst;
    }
    TRUE(rc == 1);
    unsigned long p0 = fc_player_path_pose_evals();
    double t3 = now_ms();
    fc_player_path_batch(2000);
    for (int f = 0; f < 18000; f += 15) TRUE(fc_player_path_aim(s, f, &p) == 1);
    fc_player_path_batch(0);
    double steady = now_ms() - t3;
    TRUE(fc_player_path_pose_evals() == p0);   // the steady picture's poses all come from the cache
    // a one-minute sequence at the default interval: the steady picture the design targets (well under 2 ms)
    fc_doc_new(30, 0, 1800);
    s = &fc_doc()->seq;
    for (int k = 0; k < 12; k++) {
        fc_shot_key(&s->shots[0], k * 150, &(FcPose){{k * 3.0, sin(k), cos(k)}, 0, 0, 0, 40}, FC_G_LOC);
        fc_curve_insert(&s->shots[0].ch[FC_PT_X], k * 150, k % 7);
    }
    for (int k = 0; k < s->shots[0].ch[FC_LOC_X].n; k++) s->shots[0].ch[FC_LOC_X].k[k].const_speed = 1;
    fc_curve_insert(&s->shots[0].ch[FC_LOOKAT], 0, FC_AIM_POINT);
    fc_curve_insert(&s->shots[0].ch[FC_DAMP], 0, 0.5);
    fc_seq_touch(s);
    double t2 = now_ms();
    TRUE(fc_player_path_aim(s, 1799, &p) == 1);
    double full1 = now_ms() - t2, steady1 = 0, first1 = 0;
    int pics1 = 0;
    for (rc = -1; rc < 0 && pics1 < 100; pics1++) {   // the markers' poses (the simulation is done)
        double t1 = now_ms();
        fc_player_path_batch(2000);
        for (int f = 0; f < 1800 && (rc = fc_player_path_aim(s, f, &p)) >= 0; f += 15) {}
        fc_player_path_batch(0);
        first1 += now_ms() - t1;
    }
    TRUE(rc == 1);
    double t1 = now_ms();
    fc_player_path_batch(2000);
    for (int f = 0; f < 1800; f += 15) TRUE(fc_player_path_aim(s, f, &p) == 1);
    fc_player_path_batch(0);
    steady1 = now_ms() - t1;
    printf("  constant speed, 10 min: full simulation %.2f ms; markers' poses in %d pictures, worst %.2f ms; steady picture "
           "%.3f ms. 1 min: full simulation %.2f ms, poses in %d pictures (%.2f ms), steady picture %.3f ms\n",
           full, pics, worst, steady, full1, pics1, first1, steady1);
}

// Constant speed: the markers still equal playback, which evaluates the location at the constant-speed frame.
static void test_path_const_speed(void) {
    puts("test_path_const_speed");
    fresh(0, NULL);
    fc_doc_new(30, 0, 30);
    FcSeq *s = &fc_doc()->seq;
    point_shot(&s->shots[0], 0, 29);
    s->shots[0].ch[FC_LOC_X].k[0].ease = FC_EASE_IN;
    s->shots[0].ch[FC_LOC_X].k[0].const_speed = 1;
    fc_seq_touch(s);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    FcPose want[30], got;
    play_poses(want, 30);
    int bad = 0;
    for (int f = 0; f < 30; f++)
        bad += !(fc_player_path_aim(s, f, &got) == 1 && same_yaw(&got, &want[f]) &&
                 fabs(got.pos[2] - want[f].pos[2]) < 1e-9);
    TRUE(bad == 0);
    // the player walking restarts a player-aimed run's simulation but evaluates no marker pose again
    fc_curve_insert(&s->shots[0].ch[FC_LOOKAT], 0, FC_AIM_PLAYER);
    fc_seq_touch(s);
    stub_player[0] = 0, stub_player[1] = 0, stub_player[2] = 10;
    for (int f = 0; f < 30; f++) fc_player_path_aim(s, f, &got);
    unsigned long p0 = fc_player_path_pose_evals(), e0 = fc_player_path_evals();
    stub_player[0] = 5;
    for (int f = 0; f < 30; f++) fc_player_path_aim(s, f, &got);
    TRUE(fc_player_path_evals() > e0 && fc_player_path_pose_evals() == p0);
    stub_player[0] = stub_player[1] = stub_player[2] = NAN;
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
}

// A marker's channels the shot does not key are the live camera's (as fc_player.c pose_base gives playback and the key
// ghosts), taken when the run's simulation started: a shot with location keys only points where the camera did.
static void test_path_live_base(void) {
    puts("test_path_live_base");
    fresh(0, NULL);
    fc_doc_new(30, 0, 30);
    FcSeq *s = &fc_doc()->seq;
    fc_shot_key(&s->shots[0], 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_shot_key(&s->shots[0], 29, &(FcPose){{5, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_seq_touch(s);
    stub_pose = (FcPose){{9, 9, 9}, 33, -12, 4, 55};
    FcPose got;
    TRUE(fc_player_path_aim(s, 10, &got) == 1);
    NEAR(got.yaw, 33, 1e-12), NEAR(got.pitch, -12, 1e-12), NEAR(got.roll, 4, 1e-12), NEAR(got.fov, 55, 1e-12);
    NEAR(got.pos[1], 0, 1e-12);   // the keyed location
    stub_pose.yaw = 80;            // the camera turns: the run keeps the pose it started with (its cache stays valid)
    TRUE(fc_player_path_aim(s, 10, &got) == 1);
    NEAR(got.yaw, 33, 1e-12);
    fc_shot_key(&s->shots[0], 15, &(FcPose){{2, 1, 0}, 0, 0, 0, 40}, FC_G_LOC);   // an edit: the live pose again
    fc_seq_touch(s);
    TRUE(fc_player_path_aim(s, 10, &got) == 1);
    NEAR(got.yaw, 80, 1e-12);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
}

// A key ghost of a damped shot (fc_player_path_aim_key) is oriented as the damped playback is there: in Shot only on the
// shot's own frames; else by the first cut in time order that shows its frame; else (no cut shows it) on its own frames.
// An undamped shot has none (its ghost aims straight at the target).
static void test_path_aim_key(void) {
    puts("test_path_aim_key");
    fresh(0, NULL);
    fc_doc_new(30, 0, 100);
    FcSeq *s = &fc_doc()->seq;
    fc_seq_cut_set(s, 0, 0, 30);
    s->cuts[0].offset = 100;                       // shows shot frames 100..129 at 0..29
    fc_seq_add_cut(s, (FcCut){40, 70, 0, 90, ""});   // shows shot frames 90..119 at 40..69
    point_shot(&s->shots[0], 30, 129);
    fc_seq_touch(s);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    FcPose got, want;
    TRUE(fc_player_path_aim_key(s, 0, 0, 110, &got) == 1 && fc_player_path_aim(s, 10, &want) == 1);
    TRUE(same_yaw(&got, &want));                   // both cuts show frame 110: the first one's aim
    TRUE(fc_player_path_aim(s, 60, &want) == 1 && fabs(want.yaw - got.yaw) > 1e-3);   // the second differs there
    TRUE(fc_player_path_aim_key(s, 0, 0, 95, &got) == 1 && fc_player_path_aim(s, 45, &want) == 1);
    TRUE(same_yaw(&got, &want));                   // only the second cut shows frame 95
    TRUE(fc_player_path_aim_key(s, 0, 0, 50, &got) == 1 && fc_player_path_aim_shot(s, 0, 50, &want) == 1);
    TRUE(same_yaw(&got, &want));                   // no cut shows frame 50: the shot on its own frames
    TRUE(fc_player_path_aim_key(s, 0, 1, 110, &got) == 0);   // Shot only: frame 110 is past the range's end
    TRUE(fc_player_path_aim_key(s, 0, 1, 60, &got) == 1 && fc_player_path_aim_shot(s, 0, 60, &want) == 1);
    TRUE(same_yaw(&got, &want));                   // Shot only: on its own frames
    TRUE(fabs(got.yaw) > 1e-3);
    fc_curve_delete(&s->shots[0].ch[FC_DAMP], 0);   // undamped: no damped ghost
    fc_seq_touch(s);
    TRUE(fc_player_path_aim_key(s, 0, 0, 110, &got) == 0);
    fc_curve_insert(&s->shots[0].ch[FC_DAMP], 30, 0);   // a damping key of 0 is no damping either
    fc_seq_touch(s);
    TRUE(fc_player_path_aim_key(s, 0, 0, 110, &got) == 0);
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
}

// A player-aimed run equals playback for a still player; a player that moves every picture cannot starve a run longer
// than the budget (it finishes with the places it started with, then the next picture simulates again); the document's
// generation (what the ghosts' held markers are tied to) changes with new, undo and redo.
static void test_path_player_moving(void) {
    puts("test_path_player_moving");
    fresh(0, NULL);
    fc_doc_new(30, 0, 30);
    FcSeq *s = &fc_doc()->seq;
    FcShot *sh = &s->shots[0];
    fc_shot_key(sh, 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_shot_key(sh, 29, &(FcPose){{-4, 1, 3}, 0, 0, 0, 40}, FC_G_LOC);
    fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_PLAYER);
    fc_curve_insert(&sh->ch[FC_DAMP], 0, 0.5);
    fc_seq_touch(s);
    stub_player[0] = 6, stub_player[1] = 0, stub_player[2] = 10;
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    FcPose want[30], got;
    play_poses(want, 30);
    int bad = 0;
    for (int f = 0; f < 30; f++) bad += !(fc_player_path_aim(s, f, &got) == 1 && same_yaw(&got, &want[f]));
    TRUE(bad == 0);
    // 6000 frames against a budget of 2000, the player walking between every picture
    fc_doc_new(30, 0, 6000);
    s = &fc_doc()->seq;
    sh = &s->shots[0];
    fc_shot_key(sh, 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_shot_key(sh, 5999, &(FcPose){{-40, 1, 30}, 0, 0, 0, 40}, FC_G_LOC);
    fc_curve_insert(&sh->ch[FC_LOOKAT], 0, FC_AIM_PLAYER);
    fc_curve_insert(&sh->ch[FC_DAMP], 0, 0.5);
    fc_seq_touch(s);
    int done = 0, pics = 0, completions = 0;
    for (; pics < 12; pics++) {
        stub_player[0] += 0.5;
        fc_player_path_batch(2000);
        int rc = 1;
        for (int f = 0; f < 6000 && rc >= 0; f += 15) rc = fc_player_path_aim(s, f, &got);
        fc_player_path_batch(0);
        if (rc >= 0) completions++, done = done ? done : pics + 1;
    }
    TRUE(done == 3);                 // the third picture gets through, whatever the player did
    TRUE(completions >= 3);          // and it goes on to simulate afresh each time it finished
    stub_player[0] = stub_player[1] = stub_player[2] = NAN;
    unsigned long g0 = fc_doc_generation();
    fc_doc_new(30, 0, 30);
    TRUE(fc_doc_generation() != g0);
    g0 = fc_doc_generation();
    fc_doc_edit_begin();
    fc_shot_key(&fc_doc()->seq.shots[0], 3, &(FcPose){{1, 1, 1}, 0, 0, 0, 40}, FC_G_LOC);
    TRUE(fc_doc_generation() == g0);   // an edit is not a new document
    fc_doc_undo();
    TRUE(fc_doc_generation() != g0);
    g0 = fc_doc_generation();
    fc_doc_redo();
    TRUE(fc_doc_generation() != g0);
}

// An actor shot looks at the actor's look point where it is now; when its handle stops resolving or the actors'
// epoch changes it is lost for good: the camera stays on the last position and a capture names the shot.
static void test_player_actor_track(void) {
    puts("test_player_actor_track");
    fresh(0, NULL);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    stub_actors[0] = (FcActor){0x00280005u, {0, -1.6, 10}, 1.6}, stub_nactors = 1, stub_epoch = 3;
    stub_aim = (FcAim){FC_MODE_LOOKAT, FC_AIM_ACTOR, {0, 0, 0}, 10, 10, 0, 0, 0, {0x00280005u, {0, 0, 10}, 1, 3}};
    TRUE(fc_player_lost_shot() == 0);   // no actor keys
    fc_player_insert(FC_G_LOOKAT);
    FcShot *sh = &fc_doc()->seq.shots[0];
    TRUE(sh->actor == 0x00280005u && sh->actor_live == 1 && sh->actor_epoch == 3);
    TRUE(fc_player_lost_shot() == 0);
    FcPlayer *pl = fc_player();
    pl->playing = 1;
    fc_player_tick(0);
    NEAR(stub_pose.yaw, 0, 1e-9); NEAR(stub_pose.pitch, 0, 1e-9);
    TRUE(stub_lookat == FC_AIM_ACTOR);
    stub_actors[0].pos[0] = 10, stub_actors[0].pos[2] = 0;   // walked to the right
    fc_player_tick(0);
    NEAR(stub_pose.yaw, 90, 1e-9);
    FcPlayAim pa;
    fc_player_aim(&pa);
    TRUE(pa.target == FC_AIM_ACTOR && pa.handle == 0x00280005u);
    NEAR(pa.point[0], 10, 1e-12); NEAR(pa.point[1], 0, 1e-12);
    stub_epoch = 4;   // a load: lost
    stub_actors[0].pos[0] = -10;
    fc_player_tick(0);
    NEAR(stub_pose.yaw, 90, 1e-9);   // still on the last position
    TRUE(fc_doc()->seq.shots[0].actor_live == 0);
    fc_player_aim(&pa);
    TRUE(pa.handle == 0);
    TRUE(fc_player_lost_shot() == 1);
    stub_epoch = 3;   // lost stays lost
    TRUE(fc_player_lost_shot() == 1);
    pl->playing = 0;
    fc_player_tick(0);
    // a handle that no longer resolves, in a second shot played by a second cut
    fresh(0, NULL);
    FcSeq *s = &fc_doc()->seq;
    fc_seq_add_shot(s, "Shot 2");
    fc_seq_cut_set(s, 0, 0, 300);
    fc_seq_add_cut(s, (FcCut){300, 600, 1, 0, ""});
    fc_curve_insert(&s->shots[1].ch[FC_LOOKAT], 0, FC_AIM_ACTOR);
    s->shots[1].actor = 0x00300001u, s->shots[1].actor_live = 1, s->shots[1].actor_epoch = 3;
    fc_seq_touch(s);
    TRUE(fc_player_lost_shot() == 2);
    pl->edit_shot = 1, pl->sel_shot = 0;   // Shot only plays the selected shot alone
    TRUE(fc_player_lost_shot() == 0);
    pl->edit_shot = 0;
    stub_nactors = 0;
    stub_aim.mode = FC_MODE_FREE;
}

extern double stub_time, stub_time_play;   // cinematic/tests/freecam_stub.c: the clock's time; the keyed time sent while playing

// The time of day is keyed on the sequence's own curve at the playhead (I over the time field), unwrapped so a later
// key past midnight runs on; Alt+I deletes it there, Shift+Alt+I clears the curve; each one undo step. Playback sends
// the keyed time each frame and stops sending it when it stops.
static void test_player_time_of_day(void) {
    puts("test_player_time_of_day");
    fresh(0, NULL);
    FcCurve *c = &fc_doc()->seq.time;
    stub_time = NAN;
    fc_player_key_time();               // no clock: nothing keyed
    TRUE(c->n == 0);
    stub_time = 1380;                   // 23:00 at frame 0
    fc_player_key_time();
    fc_player_goto(100);
    stub_time = 60;                     // 01:00 at frame 100: the next day's
    fc_player_key_time();
    c = &fc_doc()->seq.time;
    TRUE(c->n == 2);
    NEAR(c->k[1].v, 1500, 1e-9);
    FcPlayer *pl = fc_player();
    fc_player_goto(50);
    pl->playing = 1;
    fc_player_tick(0);
    NEAR(stub_time_play, fc_time_wrap(fc_curve_eval(c, 50)), 1e-9);
    pl->playing = 0;
    fc_player_tick(0);
    TRUE(isnan(stub_time_play));        // stopped: the clock is no longer held
    fc_player_goto(100);
    fc_player_delete_time(0);
    TRUE(fc_doc()->seq.time.n == 1);
    fc_player_delete_time(0);           // no key there: no undo step either
    TRUE(fc_doc_undo());
    TRUE(fc_doc()->seq.time.n == 2);
    fc_player_delete_time(1);
    TRUE(fc_doc()->seq.time.n == 0);
}

static void select_frame(FcShot *sh, int c, double f) {
    for (int i = 0; i < sh->ch[c].n; i++) sh->ch[c].k[i].sel = sh->ch[c].k[i].f == f;
}

static void test_edit_move_collision(void) {
    puts("test_edit_move_collision");
    FcShot *sh = fresh(3, (int[]){0, 10, 20});
    for (int c = 0; c < 3; c++) select_frame(sh, c, 10);
    fc_edit_move(15.4);   // snapped to whole frames: 10 + 15.4 -> 25
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_LOC_X].n == 3);
    NEAR(sh->ch[FC_LOC_X].k[2].f, 25, 0);
    for (int c = 0; c < 3; c++) select_frame(sh, c, 25);
    fc_edit_move(-5);     // onto the key at 20: the moved key replaces it
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_LOC_X].n == 2);
    NEAR(sh->ch[FC_LOC_X].k[1].f, 20, 0);
    NEAR(sh->ch[FC_LOC_X].k[1].v, 10, 0);   // the value of the key that moved
    TRUE(sh->ch[FC_LOC_X].k[0].f < sh->ch[FC_LOC_X].k[1].f);
    TRUE(fc_doc_undo());
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 3);
}

// Two shots A (0) and B (1), cuts A [0, 100) B [100, 200) A [200, 300) on a 0..300 timeline.
static FcSeq *aba(void) {
    fresh(0, NULL);
    FcSeq *s = &fc_doc()->seq;
    fc_seq_set_range(s, 0, 300);
    fc_seq_add_shot(s, "B");
    fc_seq_cut_set(s, 0, 0, 100);
    TRUE(fc_seq_add_cut(s, (FcCut){100, 200, 1, 0, ""}) == 1);
    TRUE(fc_seq_add_cut(s, (FcCut){200, 300, 0, 100, ""}) == 2);
    return s;
}

static void test_seq_cut_move_trim(void) {
    puts("test_seq_cut_move_trim");
    FcSeq *s = aba();
    fc_seq_cut_trim(s, 1, 0, 150);   // B's start later: it still shows its shot frames 50.. there
    TRUE(s->cuts[1].start == 150 && s->cuts[1].end == 200 && s->cuts[1].offset == 50);
    TRUE(fc_seq_cut_move(s, 1, -80) == -50);   // stops at A's end, keeping its length
    TRUE(s->cuts[1].start == 100 && s->cuts[1].end == 150 && s->cuts[1].offset == 50);
    TRUE(fc_seq_cut_move(s, 1, 30) == 30);
    TRUE(s->cuts[1].start == 130 && s->cuts[1].end == 180);
    fc_seq_cut_trim(s, 1, 1, 260);   // into the second A: stops at it
    TRUE(s->cuts[1].end == 200);
    fc_seq_cut_trim(s, 1, 0, 40);    // into the first A: stops at its end
    TRUE(s->cuts[1].start == 100 && s->cuts[1].offset == 20);
    fc_seq_cut_trim(s, 1, 0, 400);   // never empty
    TRUE(s->cuts[1].start == 199 && s->cuts[1].end == 200);
    fc_seq_cut_trim(s, 2, 1, 900);   // the range ends it
    TRUE(s->cuts[2].end == 300);
    FcEval e;
    fc_seq_eval(s, 199, &e);
    TRUE(e.shot == 1 && e.shot_frame == 119);
    fc_seq_eval(s, 200, &e);         // a hard cut on the frame boundary
    TRUE(e.shot == 0 && e.shot_frame == 100);
}

static void test_seq_blade(void) {
    puts("test_seq_blade");
    FcSeq *s = aba();
    TRUE(fc_seq_blade(s, 50.7, 0) == 1);   // inside A, the same shot: a split that plays on seamlessly
    TRUE(s->ncuts == 4 && s->cuts[0].end == 50 && s->cuts[1].start == 50 && s->cuts[1].end == 100);
    TRUE(s->cuts[1].shot == 0 && s->cuts[1].offset == 50);
    TRUE(fc_seq_blade(s, 120, 0) == 3);    // inside B, shot A: the rest of the clip shows A from frame 120
    TRUE(s->cuts[2].end == 120 && s->cuts[3].start == 120 && s->cuts[3].end == 200 && s->cuts[3].shot == 0 &&
         s->cuts[3].offset == 120);
    TRUE(fc_seq_blade(s, 120, 1) == 3);    // on a clip's first frame: the clip shows that shot instead
    TRUE(s->ncuts == 5 && s->cuts[3].shot == 1);
    fc_seq_delete_cut(s, 3);               // a gap [120, 200)
    TRUE(fc_seq_blade(s, 150, 1) == 3);    // in the gap: a clip up to the next cut
    TRUE(s->cuts[3].start == 150 && s->cuts[3].end == 200 && s->cuts[3].shot == 1 && s->cuts[3].offset == 150);
    TRUE(fc_seq_blade(s, 150, 7) == -1);   // no such shot
}

static void test_edit_scale_time_pivot(void) {
    puts("test_edit_scale_time_pivot");
    FcSeq *s = aba();
    fc_curve_insert(&s->time, 250, 600);
    s->time.k[0].sel = 1;
    fc_player_goto(210);                   // the second A clip: shot frame 110
    double sf;
    fc_player_target(&sf);
    TRUE(sf == 110);
    fc_edit_scale(2, sf);                  // S around the playhead: the time of day's key on the sequence's frames
    NEAR(fc_doc()->seq.time.k[0].f, 290, 0);
}

static void test_player_gap_target(void) {
    puts("test_player_gap_target");
    FcSeq *s = aba();
    fc_seq_delete_cut(s, 0);               // a gap [0, 100); A plays only in [200, 300) from its frame 100
    FcPlayer *pl = fc_player();
    pl->edit_shot = 0;
    fc_player_goto(250);                   // in A's clip: A is the edited shot from now
    TRUE(pl->sel_shot == 0);
    fc_player_goto(150);                   // in B's clip
    TRUE(pl->sel_shot == 1);
    pl->sel_shot = 0;
    fc_player_goto(50);                    // in the gap: A still, on the frames its clip gives it (-50 here), so its
    double sf;                             // keys stay where its clip shows them
    TRUE(fc_player_target(&sf) == &s->shots[0]);
    NEAR(sf, -50, 0);
    pl->sel_shot = 1;                      // B: through its clip [100, 200) from frame 0
    TRUE(fc_player_target(&sf) == &s->shots[1]);
    NEAR(sf, -50, 0);
}

static void test_player_edit_shot(void) {
    puts("test_player_edit_shot");
    FcSeq *s = aba();
    FcPlayer *pl = fc_player();
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    fc_shot_key(&s->shots[1], 10, &(FcPose){{1, 2, 3}, 0, 0, 0, 70}, FC_G_LENS);
    fc_seq_touch(s);
    fc_player_goto(10);                    // in A's clip
    double sf;
    TRUE(fc_player_target(&sf) == &s->shots[0]);
    pl->sel_shot = 1, pl->edit_shot = 1;   // Shot only: B on its own frames
    TRUE(fc_player_target(&sf) == &s->shots[1] && sf == 10);
    pl->lock_view = 1;
    fc_player_goto(11);
    fc_player_tick(0);
    fc_player_goto(10);
    fc_player_tick(0);                     // the view shows B at its frame 10, whatever the cuts play there
    NEAR(stub_pose.fov, 70, 1e-9);
    pl->edit_shot = 0;
}

static void test_edit_move_value(void) {
    puts("test_edit_move_value");
    FcShot *sh = fresh(0, NULL);
    fc_shot_key(sh, 10, &(FcPose){{1, 2, 3}, 30, 5, 0, 40}, FC_G_POSE);
    fc_seq_touch(&fc_doc()->seq);
    double w = sh->ch[FC_ROT_W].k[0].v, hl = sh->ch[FC_FOV].k[0].hl.v;
    for (int c = 0; c < FC_SHOT_CH; c++)
        for (int i = 0; i < sh->ch[c].n; i++) sh->ch[c].k[i].sel = 1;
    fc_edit_move2(5, 2.5);   // Graph Editor G: five frames later and 2.5 up
    sh = &fc_doc()->seq.shots[0];
    NEAR(sh->ch[FC_FOV].k[0].f, 15, 0);
    NEAR(sh->ch[FC_FOV].k[0].v, 42.5, 1e-12);       // the lens moves in value, its handles with it
    NEAR(sh->ch[FC_FOV].k[0].hl.v, hl + 2.5, 1e-12);
    NEAR(sh->ch[FC_LOC_X].k[0].v, 3.5, 1e-12);
    NEAR(sh->ch[FC_ROT_W].k[0].f, 15, 0);           // a quaternion part moves in time only
    NEAR(sh->ch[FC_ROT_W].k[0].v, w, 0);
    TRUE(fc_doc_undo());                            // one undo step
    NEAR(fc_doc()->seq.shots[0].ch[FC_FOV].k[0].v, 40, 1e-12);
}

static void test_edit_handles(void) {
    puts("test_edit_handles");
    FcShot *sh = fresh(3, (int[]){0, 10, 20});   // location X: 0, 10, 20 at frames 0, 10, 20
    FcCurve *c = &sh->ch[FC_LOC_X];
    FcKey k1 = c->k[1];
    c->k[1].sel = 1;
    fc_edit_scale_handles(2);   // S: the selected key's handles twice as long, about the key
    c = &fc_doc()->seq.shots[0].ch[FC_LOC_X];
    NEAR(c->k[1].hl.f - c->k[1].f, 2 * (k1.hl.f - k1.f), 1e-9);
    NEAR(c->k[1].hr.v - c->k[1].v, 2 * (k1.hr.v - k1.v), 1e-9);
    TRUE(c->k[1].htl == FC_H_ALIGNED && c->k[1].htr == FC_H_ALIGNED);   // auto handles keep a scale only as aligned
    NEAR(c->k[1].f, 10, 0);
    NEAR(c->k[1].v, 10, 0);
    fc_edit_scale_handles(0);   // refused: no handle folds onto its key
    NEAR(fc_doc()->seq.shots[0].ch[FC_LOC_X].k[1].hl.f - 10, 2 * (k1.hl.f - k1.f), 1e-9);
    TRUE(fc_doc_undo());        // one step each
    c = &fc_doc()->seq.shots[0].ch[FC_LOC_X];
    NEAR(c->k[1].hl.f, k1.hl.f, 1e-12);
    // only the right handle selected: it moves, the aligned left one stays opposite at its own length
    c->k[1].sel = 0, c->k[1].sel_hr = 1;
    c->k[1].htl = c->k[1].htr = FC_H_ALIGNED;
    double ll = hypot(c->k[1].hl.f - 10, c->k[1].hl.v - 10);
    FcVec2 hr = c->k[1].hr;
    fc_edit_move_handles(1, 3);
    c = &fc_doc()->seq.shots[0].ch[FC_LOC_X];
    NEAR(c->k[1].hr.f, hr.f + 1, 1e-9);
    NEAR(c->k[1].hr.v, hr.v + 3, 1e-9);
    NEAR(hypot(c->k[1].hl.f - 10, c->k[1].hl.v - 10), ll, 1e-9);
    NEAR((c->k[1].hl.v - 10) / (c->k[1].hl.f - 10), (c->k[1].hr.v - 10) / (c->k[1].hr.f - 10), 1e-9);
    NEAR(c->k[1].f, 10, 0);   // the key stays
    fc_edit_select_all(0);    // none: handles too
    TRUE(!c->k[1].sel_hr);
}

static void test_edit_preview(void) {
    puts("test_edit_preview");
    FcShot *sh = fresh(3, (int[]){0, 10, 20});
    sh->ch[FC_LOC_X].k[1].sel = 1;
    fc_edit_snapshot();
    fc_edit_preview(1);       // what a drag shows before it is applied: no undo step
    fc_edit_move2(10, 5);     // onto the key at 20, which it replaces
    fc_edit_preview(0);
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 2);
    fc_edit_restore();        // as before the preview
    const FcCurve *c = &fc_doc()->seq.shots[0].ch[FC_LOC_X];
    TRUE(c->n == 3);
    NEAR(c->k[1].f, 10, 0);
    NEAR(c->k[1].v, 10, 0);
    NEAR(c->k[2].v, 20, 0);
    TRUE(!fc_doc_undo());     // nothing was recorded
}

static void test_edit_scale_copy_paste(void) {
    puts("test_edit_scale_copy_paste");
    FcShot *sh = fresh(3, (int[]){0, 10, 20});
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < sh->ch[c].n; i++) sh->ch[c].k[i].sel = 1;
    fc_edit_scale(2, 0);
    sh = &fc_doc()->seq.shots[0];
    NEAR(sh->ch[FC_LOC_X].k[1].f, 20, 0); NEAR(sh->ch[FC_LOC_X].k[2].f, 40, 0);
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < sh->ch[c].n; i++) sh->ch[c].k[i].sel = sh->ch[c].k[i].f >= 20;
    fc_edit_copy();
    fc_edit_paste(100);   // keys at 20 and 40 land at 100 and 120
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_LOC_X].n == 5);
    NEAR(fc_curve_eval(&sh->ch[FC_LOC_X], 100), 10, 1e-9);
    NEAR(fc_curve_eval(&sh->ch[FC_LOC_X], 120), 20, 1e-9);
    fc_edit_delete();     // the pasted keys are the selection now
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].n == 3);
    sh = &fc_doc()->seq.shots[0];
    fc_edit_set_interp(FC_CONST);
    TRUE(sh->ch[FC_LOC_X].k[0].interp == FC_BEZIER);   // nothing selected after the delete: no change
    sh->ch[FC_LOC_X].k[0].sel = 1;
    fc_edit_set_interp(FC_CONST);
    TRUE(fc_doc()->seq.shots[0].ch[FC_LOC_X].k[0].interp == FC_CONST);
    fc_doc()->seq.shots[0].ch[FC_LOC_X].k[0].sel = 1;
    fc_edit_duplicate();  // the copy lands a frame later and is the new selection
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_LOC_X].n == 4 && sh->ch[FC_LOC_X].k[1].f == 1 && sh->ch[FC_LOC_X].k[1].sel && !sh->ch[FC_LOC_X].k[0].sel);
}

static int n_selected(const FcCurve *c) {
    int n = 0;
    for (int i = 0; i < c->n; i++) n += c->k[i].sel;
    return n;
}

static void test_edit_select(void) {
    puts("test_edit_select");
    FcShot *sh = fresh(3, (int[]){0, 10, 20});
    fc_shot_key(sh, 10, &(FcPose){{0, 0, 0}, 0, 0, 0, 50}, FC_G_LENS);
    fc_curve_insert(&fc_doc()->seq.time, 5, 600);
    fc_edit_select_all(1);
    TRUE(n_selected(&sh->ch[FC_LOC_X]) == 3 && n_selected(&sh->ch[FC_FOV]) == 1 && n_selected(&fc_doc()->seq.time) == 1);
    fc_edit_select_all(0);
    TRUE(n_selected(&sh->ch[FC_LOC_X]) == 0 && n_selected(&fc_doc()->seq.time) == 0);
    // location channels, frames 5..15: only the keys at 10, of location; FOV at 10 stays unselected
    fc_edit_select_frames(FC_CH_MASK(FC_LOC_X) | FC_CH_MASK(FC_LOC_Y) | FC_CH_MASK(FC_LOC_Z), 5, 15, 0);
    TRUE(n_selected(&sh->ch[FC_LOC_X]) == 1 && sh->ch[FC_LOC_X].k[1].sel && n_selected(&sh->ch[FC_FOV]) == 0);
    fc_edit_select_frames(FC_CH_MASK(FC_FOV), 0, 30, 1);   // added to the selection
    TRUE(n_selected(&sh->ch[FC_LOC_X]) == 1 && n_selected(&sh->ch[FC_FOV]) == 1);
    fc_edit_select_frames(FC_CH_TIME, 0, 30, 0);           // the time curve alone; the rest deselected
    TRUE(n_selected(&sh->ch[FC_LOC_X]) == 0 && n_selected(&fc_doc()->seq.time) == 1);
}

static void test_seq_markers(void) {
    puts("test_seq_markers");
    fc_doc_new(30, 0, 600);
    FcSeq *s = &fc_doc()->seq;
    fc_seq_add_marker(s, 50, "b");
    fc_seq_add_marker(s, 10, "a");
    fc_seq_add_marker(s, 50, "c");   // the same frame: renamed, not doubled
    TRUE(s->nmarkers == 2 && s->markers[0].frame == 10 && !strcmp(s->markers[1].name, "c"));
    fc_seq_delete_marker(s, 0);
    TRUE(s->nmarkers == 1 && s->markers[0].frame == 50);
}

static void test_seq_range_cuts(void) {
    puts("test_seq_range_cuts");
    FcSeq s;
    fc_seq_new(&s, 30, 0, 600);
    fc_seq_set_range(&s, 0, 298);   // the full-range cut follows the range
    TRUE(s.ncuts == 1 && s.cuts[0].start == 0 && s.cuts[0].end == 298);
    fc_seq_set_range(&s, 0, 900);
    TRUE(s.cuts[0].end == 900);
    fc_seq_cut_set(&s, 0, 0, 400);
    fc_seq_add_cut(&s, (FcCut){400, 900, 0, 0, ""});
    fc_seq_set_range(&s, 100, 450);   // cuts are trimmed to the range; a cut left empty goes
    TRUE(s.ncuts == 2 && s.cuts[0].start == 100 && s.cuts[0].end == 400 && s.cuts[1].start == 400 && s.cuts[1].end == 450);
    fc_seq_set_range(&s, 100, 300);
    TRUE(s.ncuts == 1 && s.cuts[0].end == 300);
    fc_seq_free(&s);
}

static void test_json_clamps_cuts(void) {
    puts("test_json_clamps_cuts");
    // a file saved by the earlier build: its range was shortened, its cut was not
    const char *text = "{\"format\": 1, \"fps\": 30, \"start\": 0, \"end\": 298, \"shots\": [{\"name\": \"Shot 1\"}], "
                       "\"cuts\": [[0, 600, 0, 0]], \"time\": [], \"markers\": []}";
    FcSeq s;
    char err[160] = "";
    TRUE(fc_json_load(text, strlen(text), &s, err, sizeof err) == 0);
    if (!err[0]) {
        TRUE(s.ncuts == 1 && s.cuts[0].end == 298);
        fc_seq_free(&s);
    }
}

// The four rotation curves are one quaternion. A shot whose X curve lost keys (the dope sheet once let a single part be
// deleted): a new key reads each part's own previous key (ASan: no read past a curve), and a file like it is refused.
static void test_rotation_out_of_step(void) {
    puts("test_rotation_out_of_step");
    FcSeq a, b;
    memset(&a, 0, sizeof a);
    a.fps = 30, a.start = 0, a.end = 600;
    fc_seq_add_shot(&a, "Shot 1");
    FcShot *sh = &a.shots[0];
    for (int f = 0; f <= 100; f += 10) {
        FcPose p = {{0, 0, 0}, f * 3.0, 0, 0, 40};
        fc_shot_key(sh, f, &p, FC_G_ROT);
    }
    free(sh->ch[FC_ROT_X].k);   // every X key gone, as a reload leaves it: no key array at all
    memset(&sh->ch[FC_ROT_X], 0, sizeof sh->ch[FC_ROT_X]);
    FcPose p = {{0, 0, 0}, 200, 0, 0, 40};
    fc_shot_key(sh, 150, &p, FC_G_ROT);
    TRUE(sh->ch[FC_ROT_W].n == 12 && sh->ch[FC_ROT_X].n == 1);
    char *text, err[200] = "";
    size_t len;
    TRUE(fc_json_save(&a, &text, &len) == 0);
    TRUE(fc_json_load(text, len, &b, err, sizeof err) != 0 && strstr(err, "rotation") != NULL);
    free(text);
    fc_seq_free(&a);
}

// I over a panel field keys or clears its own group: Alt+I there takes that group's keys on the frame, the rest stay;
// Shift+Alt+I takes them on every frame. The rotation's four parts go together.
static void test_shot_delete_keys(void) {
    puts("test_shot_delete_keys");
    FcSeq a;
    memset(&a, 0, sizeof a);
    fc_seq_add_shot(&a, "Shot 1");
    FcShot *sh = &a.shots[0];
    for (int f = 0; f <= 20; f += 10) {
        FcPose p = {{f, 1, 2}, f, 5, 1, 40 + f};
        fc_shot_key(sh, f, &p, FC_G_POSE);
    }
    TRUE(fc_group_channels(FC_G_ROT) == (15u << FC_ROT_W));
    TRUE(fc_shot_delete_keys(sh, FC_G_LENS, 10) == 1);
    TRUE(sh->ch[FC_FOV].n == 2 && sh->ch[FC_LOC_X].n == 3 && sh->ch[FC_ROLL].n == 3);
    TRUE(fc_shot_delete_keys(sh, FC_G_ROT, NAN) == 12);
    TRUE(sh->ch[FC_ROT_W].n == 0 && sh->ch[FC_ROT_Z].n == 0 && sh->ch[FC_LOC_Y].n == 3);
    TRUE(fc_shot_delete_keys(sh, FC_G_LOC, 5) == 0);   // no key on that frame
    fc_seq_free(&a);
}

static void test_json_markers_sorted(void) {
    puts("test_json_markers_sorted");
    const char *text = "{\"format\": 1, \"fps\": 30, \"start\": 0, \"end\": 298, \"shots\": [{\"name\": \"Shot 1\"}], "
                       "\"cuts\": [], \"time\": [], \"markers\": [[50, \"b\"], [10, \"a\"], [50, \"c\"]]}";
    FcSeq s;
    char err[160] = "";
    TRUE(fc_json_load(text, strlen(text), &s, err, sizeof err) == 0);
    if (!err[0]) {
        TRUE(s.nmarkers == 2 && s.markers[0].frame == 10 && s.markers[1].frame == 50 && !strcmp(s.markers[1].name, "c"));
        fc_seq_free(&s);
    }
}

static void test_edit_scale_pivot(void) {
    puts("test_edit_scale_pivot");
    FcShot *sh = fresh(2, (int[]){0, 180});
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < sh->ch[c].n; i++) sh->ch[c].k[i].sel = 1;
    fc_edit_scale(2, 137);   // around the playhead at 137
    sh = &fc_doc()->seq.shots[0];
    NEAR(sh->ch[FC_LOC_X].k[0].f, -137, 0); NEAR(sh->ch[FC_LOC_X].k[1].f, 223, 0);
    fc_edit_scale(-1, 137);  // no mirror image: refused
    NEAR(fc_doc()->seq.shots[0].ch[FC_LOC_X].k[1].f, 223, 0);
}

// The look-at point's keys (FC_G_POINT): I keys the live point's three axes at the playhead; a gizmo drag or field edit
// (fc_player_point_changed) keys it only with auto-key on, one undo step; lock camera to view brings a keyed point
// back into the live one.
static void test_player_point_keys(void) {
    puts("test_player_point_keys");
    fresh(0, NULL);
    fc_doc_new(30, 0, 30);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    stub_aim = (FcAim){FC_MODE_LOOKAT, FC_AIM_POINT, {1, 2, 3}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    FcPlayer *pl = fc_player();
    pl->autokey = 0, pl->lock_view = 0;
    fc_player_goto(0);
    fc_player_point_changed();   // auto-key off: nothing
    FcShot *sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_PT_X].n == 0 && sh->ch[FC_PT_Y].n == 0 && sh->ch[FC_PT_Z].n == 0);
    fc_player_insert(FC_G_POINT);   // I over Point X/Y/Z
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_PT_X].n == 1 && sh->ch[FC_PT_Y].n == 1 && sh->ch[FC_PT_Z].n == 1);
    NEAR(sh->ch[FC_PT_X].k[0].v, 1, 0), NEAR(sh->ch[FC_PT_Y].k[0].v, 2, 0), NEAR(sh->ch[FC_PT_Z].k[0].v, 3, 0);
    TRUE(sh->ch[FC_LOC_X].n == 0);   // nothing else keyed
    pl->autokey = 1;
    fc_player_goto(20);
    stub_aim.point[0] = 9, stub_aim.point[1] = 8, stub_aim.point[2] = 7;
    fc_player_point_changed();   // a drag let go at frame 20
    sh = &fc_doc()->seq.shots[0];
    TRUE(sh->ch[FC_PT_X].n == 2);
    NEAR(sh->ch[FC_PT_X].k[1].f, 20, 0), NEAR(sh->ch[FC_PT_X].k[1].v, 9, 0), NEAR(sh->ch[FC_PT_Z].k[1].v, 7, 0);
    TRUE(fc_doc_undo());   // the drag's key is one undo step
    TRUE(fc_doc()->seq.shots[0].ch[FC_PT_X].n == 1 && fc_doc()->seq.shots[0].ch[FC_PT_Y].n == 1);
    pl->autokey = 0;
    pl->lock_view = 1;   // the playhead moved with lock camera to view: the keyed point shows in the panel
    fc_player_goto(10);
    fc_player_tick(0);
    NEAR(stub_aim.point[0], 1, 0), NEAR(stub_aim.point[1], 2, 0), NEAR(stub_aim.point[2], 3, 0);
    pl->lock_view = 0;
}

// Lock camera to view: the live aim takes the look-at of the shot at the playhead (mode, target and its point), so the
// panel's Point fields and the gizmo show it; a shot without look-at keys leaves the live aim as it is.
static void test_player_lock_adopts_lookat(void) {
    puts("test_player_lock_adopts_lookat");
    const int frames[] = {0, 20};
    fresh(2, frames);
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    stub_aim = (FcAim){FC_MODE_LOOKAT, FC_AIM_POINT, {4, 5, 6}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    fc_player_goto(0);
    fc_player_insert(FC_G_LOOKAT);   // the shot looks at the point (4, 5, 6): look_point, no FC_PT_* keys
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    FcPlayer *pl = fc_player();
    pl->lock_view = 1;
    fc_player_goto(12);   // a frame the playhead was not applied at (fc_player.c applied)
    fc_player_tick(0);
    TRUE(stub_aim.mode == FC_MODE_LOOKAT && stub_aim.target == FC_AIM_POINT);
    NEAR(stub_aim.point[0], 4, 0), NEAR(stub_aim.point[1], 5, 0), NEAR(stub_aim.point[2], 6, 0);
    // no look-at keys: the live aim stays
    fresh(2, frames);
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {7, 8, 9}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    pl->lock_view = 1;
    fc_player_goto(14);
    fc_player_tick(0);
    TRUE(stub_aim.mode == FC_MODE_FREE && stub_aim.target == FC_AIM_PLAYER);
    NEAR(stub_aim.point[0], 7, 0), NEAR(stub_aim.point[2], 9, 0);
    pl->lock_view = 0;
}

// One live update as freecam.c freecam_tick runs it without input: the player, then fly_aimed's aim (turning the camera
// toward the live target only while fc_player_live_aim allows it), then auto-key.
static void live_update(void) {
    fc_player_tick(0);
    FcPose p = stub_pose;
    FcAim a = stub_aim;
    double t[3];
    if (a.mode != FC_MODE_FREE && fc_player_live_aim() && freecam_aim_target(a.target, a.point, &a.actor, t))
        fc_look_at(p.pos, t, &p.yaw, &p.pitch);
    stub_pose = p;
    fc_player_pose_changed(&p);
}

// Lock camera to view on a shot with pose keys: the sequence drives the view, so the live aim adopted from a look-at
// shot neither turns the camera of a shot without look-at keys nor keys rotation into it; and a look-at shot whose
// target moves keys nothing on its own. Without lock, stopped, the live aim turns the camera as before.
static void test_player_lock_no_live_aim(void) {
    puts("test_player_lock_no_live_aim");
    fresh(0, NULL);
    FcSeq *s = &fc_doc()->seq;
    fc_seq_add_shot(s, "B");
    fc_seq_cut_set(s, 0, 0, 30);
    fc_seq_add_cut(s, (FcCut){30, 60, 1, 0, ""});
    fc_shot_key(&s->shots[0], 0, &(FcPose){{0, 0, 0}, 0, 0, 0, 40}, FC_G_LOC);
    fc_curve_insert(&s->shots[0].ch[FC_LOOKAT], 0, FC_AIM_PLAYER);              // A: looks at the player
    fc_shot_key(&s->shots[1], 0, &(FcPose){{0, 0, 0}, 45, 10, 0, 40}, FC_G_LOC | FC_G_ROT);   // B: pose keys only
    fc_seq_touch(s);
    stub_player[0] = 10, stub_player[1] = -FC_LOOK_HEIGHT, stub_player[2] = 0;
    stub_pose = (FcPose){{0, 0, 0}, 0, 0, 0, 40};
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
    FcPlayer *pl = fc_player();
    pl->lock_view = 1, pl->autokey = 1;
    fc_player_goto(10);
    live_update();
    TRUE(stub_aim.mode == FC_MODE_LOOKAT);   // A's look-at adopted
    NEAR(stub_pose.yaw, 90, 1e-9);
    TRUE(!fc_player_live_aim());
    stub_player[2] = 5;                      // the player walks: A keys nothing on its own
    live_update();
    live_update();
    TRUE(s->shots[0].ch[FC_ROT_W].n == 0);
    fc_player_goto(40);                      // into B
    live_update();
    live_update();
    NEAR(stub_pose.yaw, 45, 1e-9), NEAR(stub_pose.pitch, 10, 1e-9);   // B's rotation kept
    TRUE(s->shots[1].ch[FC_ROT_W].n == 1 && s->shots[1].ch[FC_LOC_X].n == 1);   // and nothing keyed
    TRUE(!fc_player_live_aim());
    // the live aim turns the camera where the sequence does not drive the view: lock off, a gap, a shot without pose keys
    pl->lock_view = 0;
    TRUE(fc_player_live_aim());
    pl->lock_view = 1;
    fc_seq_cut_set(s, 1, 30, 50);
    fc_player_goto(55);
    TRUE(fc_player_live_aim());
    fc_seq_cut_set(s, 1, 30, 60);
    fc_player_goto(40);
    fc_shot_delete_keys(&s->shots[1], FC_G_POSE, NAN);
    fc_curve_insert(&s->shots[1].ch[FC_LOOKAT], 0, FC_AIM_PLAYER);
    fc_seq_touch(s);
    TRUE(fc_player_live_aim());
    pl->lock_view = 0, pl->autokey = 0;
    fc_player_pose_changed(&stub_pose);   // auto-key off: the next test's first pose is a first one again
    stub_player[0] = stub_player[1] = stub_player[2] = NAN;
    stub_aim = (FcAim){FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, 10, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
}

int main(void) {
    test_player_dof_keys();
    test_player_lookat_keys();
    test_player_damping();
    test_path_aim_matches_playback();
    test_path_aim_shot_and_shift();
    test_path_cache();
    test_path_player_moving();
    test_path_cost();
    test_path_const_speed();
    test_path_live_base();
    test_path_aim_key();
    test_player_point_keys();
    test_player_lock_adopts_lookat();
    test_player_lock_no_live_aim();
    test_player_actor_track();
    test_rotation_out_of_step();
    test_json_markers_sorted();
    test_shot_delete_keys();
    test_curve_linear_const();
    test_curve_bezier_monotone();
    test_curve_auto_clamped_no_overshoot();
    test_curve_ease_in();
    test_curve_ease_switch();
    test_curve_insert_replaces();
    test_curve_handle_drag();
    test_seq_yaw_shortest();
    test_seq_linear_midpoint();
    test_seq_cuts();
    test_seq_time_of_day();
    test_seq_lookat_stepped();
    test_seq_const_speed();
    test_json_roundtrip();
    test_point_channels_eval();
    test_json_actor_roundtrip();
    test_json_old_lookat();
    test_json_rejects();
    test_seq_dup_delete_shot();
    test_doc_undo_redo();
    test_doc_undo_cap();
    test_doc_undo_keeps_actor_live();
    test_doc_save_load();
    test_doc_save_twice();
    test_player_play_loop();
    test_player_capture_tick();
    test_player_jump_key();
    test_player_lock_view();
    test_player_insert_autokey();
    test_player_time_of_day();
    test_edit_move_collision();
    test_edit_move_value();
    test_edit_handles();
    test_edit_preview();
    test_seq_cut_move_trim();
    test_seq_blade();
    test_player_edit_shot();
    test_player_gap_target();
    test_edit_scale_time_pivot();
    test_edit_scale_copy_paste();
    test_edit_select();
    test_seq_markers();
    test_seq_range_cuts();
    test_json_clamps_cuts();
    test_edit_scale_pivot();
    printf("%s (%d failures)\n", fails ? "FAILED" : "passed", fails);
    return fails != 0;
}
