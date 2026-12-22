// cinematic/runtime/freecam.h as plain globals, for cinematic/tests/freecam_seq_check.c: the sequencer's player drives this pose instead of
// the game camera.
#include <math.h>

#include "freecam.h"

#define FC_LOOK_HEIGHT 1.6   // the stub player's look height (freecam_seq_check.c has the same)

FcPose stub_pose = {{0, 0, 0}, 0, 0, 0, 40};
int stub_on = 1;

int freecam_on(void) { return stub_on; }
void freecam_toggle(void) { stub_on = !stub_on; }
void freecam_get(FcPose *out) { *out = stub_pose; }
void freecam_set(const FcPose *p) { stub_pose = *p; }
void freecam_game_pose(FcPose *out) { *out = stub_pose; }
int freecam_suspended(void) { return 0; }
void freecam_set_freeze(int on) { (void)on; }
void freecam_set_speed(double scale) { (void)scale; }
double freecam_frame_step_scale(void) { return 1; }
void freecam_tick(double real_dt) { (void)real_dt; }
void freecam_set_fixed_step(double dt) { (void)dt; }
double stub_time = NAN, stub_time_play = NAN;   // the clock's time; the sequencer's keyed time
double freecam_time_now(void) { return stub_time; }
void freecam_time_set(double minutes) { stub_time = minutes; }
void freecam_time_play(double minutes) { stub_time_play = minutes; }
FcDof stub_dof = {0, 10, 0.5};
FcAim stub_aim = {FC_MODE_FREE, FC_AIM_PLAYER, {0, 0, 0}, FC_POINT_DIST, 10, 0, 0, 0, {0, {0, 0, 0}, 0, 0}};
double stub_player[3] = {NAN, NAN, NAN};   // the player's position, NAN none
int stub_lookat;
// The characters: stub_nactors of stub_actors are found (freecam_actor_pos 1), any other handle is lost (0), and the
// actors' epoch is stub_epoch.
FcActor stub_actors[4];
int stub_nactors;
uint32_t stub_epoch = 1;
void freecam_dof_get(FcDof *out) { *out = stub_dof; }
void freecam_dof_set(const FcDof *d) { stub_dof = *d; }
void freecam_aim_get(FcAim *out) { *out = stub_aim; }
void freecam_aim_set(const FcAim *a) { stub_aim = *a; }
int freecam_player_pos(double out[3]) {
    for (int i = 0; i < 3; i++) out[i] = stub_player[i];
    return !isnan(stub_player[0]);
}
uint32_t freecam_actors_epoch(void) { return stub_epoch; }
void freecam_actor_watch(uint32_t handle) { (void)handle; }
int freecam_actor_pos(uint32_t handle, double pos[3], double *height) {
    for (int i = 0; i < stub_nactors; i++)
        if (stub_actors[i].handle == handle) {
            for (int k = 0; k < 3; k++) pos[k] = stub_actors[i].pos[k];
            *height = stub_actors[i].height;
            return 1;
        }
    return 0;
}
int freecam_aim_target(int target, const double point[3], FcActorRef *actor, double out[3]) {   // as freecam.c's
    if (target == FC_AIM_ACTOR) {
        if (!actor || !actor->handle) return 0;
        if (actor->live) {
            double p[3], h;
            int r = actor->epoch != freecam_actors_epoch() ? 0 : freecam_actor_pos(actor->handle, p, &h);
            if (r > 0) actor->last[0] = p[0], actor->last[1] = p[1] + h, actor->last[2] = p[2];
            else if (r == 0) actor->live = 0;
        }
        for (int i = 0; i < 3; i++) out[i] = actor->last[i];
        return isfinite(out[0]) && isfinite(out[1]) && isfinite(out[2]);
    }
    if (target == FC_AIM_POINT) {
        for (int i = 0; i < 3; i++) out[i] = point[i];
        return 1;
    }
    if (target != FC_AIM_PLAYER || !freecam_player_pos(out)) return 0;
    out[1] += FC_LOOK_HEIGHT;
    return 1;
}
void freecam_lookat_play(int target) { stub_lookat = target; }
int freecam_lookat_playing(void) { return stub_lookat; }
