// The freecam sequencer's player (fc_player.h).
#include <math.h>
#include <string.h>

#include "fc_doc.h"
#include "fc_math.h"
#include "fc_player.h"

#define POSE_EPS 1e-6

static FcPlayer pl = {0, 0, 1, 1, 0, 0, 0, 0, 0, 0};
static double applied = NAN;   // the playhead the view last followed (lock camera to view)
static FcPose last_pose;       // auto-key: the pose of the previous call
static int have_last, streak;  // streak: this movement already has its undo step

FcPlayer *fc_player(void) { return &pl; }

int fc_player_playing(void) { return pl.playing && !pl.view_from_freecam; }

FcShot *fc_player_target(double *shot_frame) {
    FcSeq *s = &fc_doc()->seq;
    int c = pl.edit_shot ? -1 : fc_seq_cut_at(s, pl.frame);   // Shot only: the selected shot on its own frames
    if (c >= 0 && s->cuts[c].shot >= 0 && s->cuts[c].shot < s->nshots) {
        *shot_frame = s->cuts[c].offset + (pl.frame - s->cuts[c].start);
        return &s->shots[s->cuts[c].shot];
    }
    if (pl.sel_shot < 0 || pl.sel_shot >= s->nshots) pl.sel_shot = 0;
    // in a gap: the selected shot on the frames its nearest clip gives it, so its keys stay where its clips show them
    // (on its own frames when it has no clip, and in Shot only)
    double shift = 0, best = INFINITY;
    for (int k = 0; k < s->ncuts && !pl.edit_shot; k++) {
        const FcCut *ct = &s->cuts[k];
        if (ct->shot != pl.sel_shot) continue;
        double d = pl.frame < ct->start ? ct->start - pl.frame : pl.frame - (ct->end - 1);
        if (d < best) best = d, shift = ct->start - ct->offset;
    }
    *shot_frame = pl.frame - shift;
    return &s->shots[pl.sel_shot];
}

// The shot of the clip under the playhead becomes the selected one: it stays the edited shot when the playhead leaves
// for a gap or its clip moves away.
static void follow(void) {
    const FcSeq *s = &fc_doc()->seq;
    int c = pl.edit_shot ? -1 : fc_seq_cut_at(s, pl.frame);
    if (c >= 0 && s->cuts[c].shot >= 0 && s->cuts[c].shot < s->nshots) pl.sel_shot = s->cuts[c].shot;
}

void fc_player_goto(double frame) {
    const FcSeq *s = &fc_doc()->seq;
    pl.frame = frame < s->start ? s->start : frame > s->end - 1 ? s->end - 1 : frame;
    follow();
}

// Channels the shot does not key stay as the freecam has them (p from the freecam, then the keyed groups); the look-at
// target the evaluation names, its position now in t (1), or none (0). An actor shot's liveness and last position are
// runtime state of the shot, updated here (freecam_aim_target).
static void keyed_over(const FcEval *e, FcPose *p) {   // the evaluation's keyed pose groups over the pose p
    if (e->groups & FC_G_LOC) memcpy(p->pos, e->pose.pos, sizeof p->pos);
    if (e->groups & FC_G_ROT) p->yaw = e->pose.yaw, p->pitch = e->pose.pitch;
    if (e->groups & FC_G_ROLL) p->roll = e->pose.roll;
    if (e->groups & FC_G_LENS) p->fov = e->pose.fov;
}

static int pose_base(const FcEval *e, FcPose *p, double t[3]) {
    freecam_get(p);
    keyed_over(e, p);
    int aim = e->groups & FC_G_LOOKAT ? e->lookat : FC_AIM_NONE;
    FcSeq *s = &fc_doc()->seq;
    if (aim == FC_AIM_NONE || e->shot >= s->nshots) return 0;
    if (aim != FC_AIM_ACTOR) return freecam_aim_target(aim, e->point, NULL, t);
    FcShot *sh = &s->shots[e->shot];
    FcActorRef r = {sh->actor, {sh->actor_last[0], sh->actor_last[1], sh->actor_last[2]}, sh->actor_live,
                    sh->actor_epoch};
    int ok = freecam_aim_target(FC_AIM_ACTOR, e->point, &r, t);
    sh->actor_live = r.live;
    memcpy(sh->actor_last, r.last, sizeof sh->actor_last);
    return ok;
}

// A look-at key's orientation is computed from the position, not interpolated (spec section 8).
int fc_player_pose(const FcEval *e, FcPose *p) {
    if (e->shot < 0 || !e->groups) return 0;
    double t[3];
    if (pose_base(e, p, t)) fc_look_at(p->pos, t, &p->yaw, &p->pitch);
    return 1;
}

static void eval_here(FcEval *e) {
    const FcSeq *s = &fc_doc()->seq;
    if (pl.edit_shot) {   // Shot only: the selected shot plays on its own frames, whatever the cuts do there
        double sf;
        const FcShot *sh = fc_player_target(&sf);
        memset(e, 0, sizeof *e);
        fc_shot_eval(sh, sf, e);
        e->shot = (int)(sh - s->shots);
    } else {
        fc_seq_eval(s, pl.frame, e);
    }
}

int fc_player_eval(FcEval *e, FcPose *out) {
    eval_here(e);
    return fc_player_pose(e, out);
}

// ---- Path markers (the ghosts' markers along time, ui/freecam_ghosts.cpp): the aim playback gives at a frame, from a
// simulation of the frame's run (a cut's frames, or a shot on its own frames) from its first frame with the same
// follow and steps as apply() (reset there, one fc_follow_step of 1/fps per frame, the keyed damping), so a marker is
// where playback and capture aim. It reads the document and the game's actors but writes neither: a local copy of the
// shot's actor reference takes freecam_aim_target's updates, so the shot's actor_live and actor_last stay as the
// playhead's own evaluation left them (a lost actor is aimed at its actor_last, as in playback). The simulation of a
// run is cached, extended as later frames are asked for, and started again when anything it depends on changed.
#include <stdint.h>
#include <stdlib.h>

// Where the shot's player and actor targets were when a simulation started: the whole run aims at those, as playback
// does at its own frames (a target does not move within one simulated frame sequence), and a run in progress is not
// restarted by a target that moves meanwhile (see path_run).
typedef struct { int have_player, have_actor; double player[3], actor[3]; } PathTargets;
// A marker's pose before its aim: the keyed groups over `base`, the live camera when the run's keys were last seen to
// change (as pose_base puts them over the live camera for playback; taken once so the cached poses stay valid while the
// camera flies). The poses are kept per frame (posed: 0 not evaluated, 1 pose, 2 no location keys there) until the
// keys change: a target that moved restarts the aim's simulation only, whose follow never reads the location.
typedef struct {
    int used, valid, checked, shot, start, end, shift;   // frames [start, end); shot frame = frame + shift
    uint64_t dockey, tgtkey, stamp;      // the shot's keys and the like; the targets' places; last use (LRU)
    PathTargets snap;
    int pending, pend_idx;               // the budget stopped it at this frame and no later call got past it
    FcFollow follow;
    int n, cap;                          // frames simulated; aim (x, y, z per frame, NAN: no target there)
    double *aim;
    FcPose base, *pose;                  // per frame: the keyed pose over base
    unsigned char *posed;
    FcArc arc;                           // the last constant-speed segment's arc-length table (fc_shot_eval_arc)
} PathRun;
// A constant-speed segment's arc-length table costs about this many simulation frames of the batch's budget (3 location
// curves at FC_ARC_SAMPLES samples, about 0.35 ms at -O2, against a simulation frame's few look-at curves, under a
// microsecond; cinematic/tests/freecam_seq_check.c test_path_cost): a picture after an edit of a long constant-speed shot spreads
// its tables over pictures as it does the simulation.
#define PATH_ARC_COST 500
static PathRun *path_runs;               // one per cut and shot of the sequence at least, least recently used replaced
static int path_nruns, path_batching, path_budget = -1;
static uint64_t path_clock;
static unsigned long path_evals, path_pose_evals;

unsigned long fc_player_path_evals(void) { return path_evals; }
unsigned long fc_player_path_pose_evals(void) { return path_pose_evals; }

static void mix64(uint64_t *h, const void *p, size_t n) {   // FNV-1a
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) *h = (*h ^ b[i]) * 0x100000001b3ull;
}

static int has_aim_key(const FcShot *sh, int aim) {
    for (int k = 0; k < sh->ch[FC_LOOKAT].n; k++)
        if (lround(sh->ch[FC_LOOKAT].k[k].v) == aim) return 1;
    return 0;
}

// What the simulation depends on besides the targets: the shot's curves and point, the fps and the run.
static uint64_t path_doc_key(const FcSeq *s, const FcShot *sh, int shot, int start, int end, int shift) {
    uint64_t h = 0xcbf29ce484222325ull;
    int head[6] = {s->fps, shot, start, end, shift, sh->actor != 0};
    mix64(&h, head, sizeof head);
    mix64(&h, sh->look_point, sizeof sh->look_point);
    for (int c = 0; c < FC_SHOT_CH; c++) {
        mix64(&h, &sh->ch[c].n, sizeof sh->ch[c].n);
        for (int k = 0; k < sh->ch[c].n; k++) {
            const FcKey *key = &sh->ch[c].k[k];
            double d[6] = {key->f, key->v, key->hl.f, key->hl.v, key->hr.f, key->hr.v};
            unsigned char b[3] = {key->interp, key->ease, key->const_speed};
            mix64(&h, d, sizeof d), mix64(&h, b, sizeof b);
        }
    }
    return h;
}

// Where the shot's player and actor targets are now, only when the shot aims at them (a point or no target never
// depends on them), as pose_base finds them but writing nothing.
static uint64_t path_targets(const FcShot *sh, PathTargets *t) {
    memset(t, 0, sizeof *t);
    if (has_aim_key(sh, FC_AIM_PLAYER)) t->have_player = freecam_aim_target(FC_AIM_PLAYER, NULL, NULL, t->player);
    if (sh->actor && fc_shot_has_actor(sh)) {
        FcActorRef r = {sh->actor, {sh->actor_last[0], sh->actor_last[1], sh->actor_last[2]}, sh->actor_live,
                        sh->actor_epoch};
        t->have_actor = freecam_aim_target(FC_AIM_ACTOR, NULL, &r, t->actor);
    }
    uint64_t h = 0xcbf29ce484222325ull;
    mix64(&h, t, sizeof *t);
    return h;
}

// The look-at target of an evaluation in t (1), or none (0): the targets as the simulation started with them.
static int path_target(const PathTargets *snap, const FcEval *e, double t[3]) {
    int aim = e->groups & FC_G_LOOKAT ? e->lookat : FC_AIM_NONE;
    if (aim == FC_AIM_NONE) return 0;
    if (aim == FC_AIM_PLAYER) return snap->have_player ? (memcpy(t, snap->player, 3 * sizeof *t), 1) : 0;
    if (aim == FC_AIM_ACTOR) return snap->have_actor ? (memcpy(t, snap->actor, 3 * sizeof *t), 1) : 0;
    return freecam_aim_target(aim, e->point, NULL, t);
}

static PathRun *path_run(const FcSeq *s, int shot, int start, int end, int shift) {
    if (shot < 0 || shot >= s->nshots || end <= start) return NULL;
    const FcShot *sh = &s->shots[shot];
    int want = s->ncuts + s->nshots + 2;   // every cut's run and Shot only's, none evicting another's
    if (want > path_nruns) {
        PathRun *g = realloc(path_runs, (size_t)want * sizeof *g);
        if (!g) return NULL;
        memset(g + path_nruns, 0, (size_t)(want - path_nruns) * sizeof *g);
        path_runs = g, path_nruns = want;
    }
    PathRun *r = NULL, *old = NULL;
    for (int i = 0; i < path_nruns && !r; i++) {
        PathRun *c = &path_runs[i];
        if (c->used && c->shot == shot && c->start == start && c->end == end && c->shift == shift) r = c;
        else if (!old || !c->used || (old->used && c->stamp < old->stamp)) old = c;
    }
    if (!r) {
        r = old;
        r->used = 1, r->checked = 0, r->shot = shot, r->start = start, r->end = end, r->shift = shift;
        r->n = 0, r->follow.on = 0, r->pending = 0, r->valid = 0;   // set up below
    }
    r->stamp = ++path_clock;
    if (!(path_batching && r->checked)) {   // hashing the shot's keys costs more than a marker's pose
        PathTargets snap;
        uint64_t dk = path_doc_key(s, sh, shot, start, end, shift), tk = path_targets(sh, &snap);
        // Changed keys restart it. A target that moved restarts it only when the last simulation got through: a
        // moving player would otherwise restart a run longer than the budget at every picture and starve it.
        if (!r->valid || r->dockey != dk) {   // new keys: the poses too, over the camera as it is now
            if (r->posed) memset(r->posed, 0, (size_t)r->cap);
            freecam_get(&r->base);
            r->arc.seg = -1;
        }
        if (!r->valid || r->dockey != dk || (r->tgtkey != tk && !r->pending))
            r->valid = 1, r->dockey = dk, r->tgtkey = tk, r->snap = snap, r->n = 0, r->pending = 0, r->follow.on = 0;
        r->checked = 1;
    }
    return r;
}

// 1 with the pose, 0 none here, -1 when the batch's budget ran out before the simulation reached the frame
static int path_pose(const FcSeq *s, PathRun *r, double frame, FcPose *out) {
    if (!(frame >= r->start && frame < r->end)) return 0;
    const FcShot *sh = &s->shots[r->shot];
    int idx = (int)floor(frame - r->start), fps = s->fps > 0 ? s->fps : 30;
    if (idx >= r->cap) {   // the run's whole length at once; a new run in this slot keeps what is there (posed reset)
        int cap = r->end - r->start;
        double *a = realloc(r->aim, (size_t)cap * 3 * sizeof *a);
        if (a) r->aim = a;
        FcPose *ps = a ? realloc(r->pose, (size_t)cap * sizeof *ps) : NULL;
        if (ps) r->pose = ps;
        unsigned char *pd = ps ? realloc(r->posed, (size_t)cap) : NULL;
        if (!pd) return 0;
        memset(pd + r->cap, 0, (size_t)(cap - r->cap));
        r->posed = pd, r->cap = cap;
    }
    for (; r->n <= idx; r->n++) {   // the playback's apply() for frame r->start + n
        if (path_budget == 0) return r->pending = 1, r->pend_idx = idx, -1;
        if (path_budget > 0) path_budget--;
        path_evals++;
        FcEval e;
        double t[3], *at = &r->aim[(size_t)r->n * 3];
        memset(&e, 0, sizeof e);
        fc_shot_eval_aim(sh, r->start + r->n + r->shift, &e);   // the follow needs the target and damping only
        at[0] = at[1] = at[2] = NAN;
        if (!e.groups || !path_target(&r->snap, &e, t)) {
            r->follow.on = 0;
            continue;
        }
        double damp = isfinite(e.damping) ? e.damping : 0;
        if (r->n == 0 || !r->follow.on) fc_follow_reset(&r->follow, t);
        else fc_follow_step(&r->follow, t, damp, 1.0 / fps);
        memcpy(at, r->follow.pos, sizeof r->follow.pos);
    }
    if (r->pending && idx >= r->pend_idx) r->pending = 0;
    int whole = frame == r->start + idx;   // the markers' and key ghosts' frames; another frame is not kept
    if (!whole || !r->posed[idx]) {
        if (path_budget == 0) return -1;   // the budget went on tables (below): the next batch goes on
        FcEval e;
        FcPose p = r->base;
        unsigned built = r->arc.builds;
        memset(&e, 0, sizeof e);
        fc_shot_eval_arc(sh, frame + r->shift, &e, &r->arc);
        path_pose_evals++;
        int left = path_budget - (int)(r->arc.builds - built) * PATH_ARC_COST;
        if (path_budget > 0) path_budget = left > 0 ? left : 0;
        keyed_over(&e, &p);
        if (!whole) {
            if (!(e.groups & FC_G_LOC)) return 0;
            *out = p;
        } else {
            r->posed[idx] = e.groups & FC_G_LOC ? 1 : 2;
            r->pose[idx] = p;
        }
    }
    if (whole) {
        if (r->posed[idx] != 1) return 0;
        *out = r->pose[idx];
    }
    const double *at = &r->aim[(size_t)idx * 3];
    if (isfinite(at[0])) fc_look_at(out->pos, at, &out->yaw, &out->pitch);
    return 1;
}

void fc_player_path_batch(int budget) {
    path_batching = budget > 0, path_budget = budget > 0 ? budget : -1;
    for (int i = 0; i < path_nruns; i++) path_runs[i].checked = 0;
}

int fc_player_path_aim(const FcSeq *s, double frame, FcPose *out) {
    int c = fc_seq_cut_at(s, frame);
    if (c < 0) return 0;
    const FcCut *ct = &s->cuts[c];
    PathRun *r = path_run(s, ct->shot, ct->start, ct->end, ct->offset - ct->start);
    return r ? path_pose(s, r, frame, out) : 0;
}

int fc_player_path_aim_shot(const FcSeq *s, int shot, double frame, FcPose *out) {
    PathRun *r = path_run(s, shot, s->start, s->end, 0);
    return r ? path_pose(s, r, frame, out) : 0;
}

// A shot is damped when any of its damping keys is above 0 (an FC_DAMP curve of 0 keys only never trails).
static int shot_damped(const FcShot *sh) {
    for (int k = 0; k < sh->ch[FC_DAMP].n; k++)
        if (sh->ch[FC_DAMP].k[k].v > 0) return 1;
    return 0;
}

int fc_player_path_aim_key(const FcSeq *s, int shot, int edit_shot, double shot_frame, FcPose *out) {
    if (shot < 0 || shot >= s->nshots || !shot_damped(&s->shots[shot])) return 0;
    for (int c = 0; c < s->ncuts && !edit_shot; c++) {   // cuts are in start order: the first in time shows it
        const FcCut *ct = &s->cuts[c];
        if (ct->shot == shot && shot_frame >= ct->offset && shot_frame < ct->offset + (ct->end - ct->start))
            return fc_player_path_aim(s, ct->start + (shot_frame - ct->offset), out);
    }
    return fc_player_path_aim_shot(s, shot, shot_frame, out);
}

// The shot at the playhead as apply() evaluates it (eval_here): in Shot only the selected one, else the cut's; -1 a gap.
static int playhead_shot(void) {
    const FcSeq *s = &fc_doc()->seq;
    if (pl.edit_shot) return pl.sel_shot >= 0 && pl.sel_shot < s->nshots ? pl.sel_shot : 0;
    int c = fc_seq_cut_at(s, pl.frame);
    return c >= 0 && s->cuts[c].shot >= 0 && s->cuts[c].shot < s->nshots ? s->cuts[c].shot : -1;
}

int fc_player_live_aim(void) {
    if (fc_player_playing()) return 0;
    if (!pl.lock_view) return 1;
    int i = playhead_shot();
    if (i < 0) return 1;
    const FcShot *sh = &fc_doc()->seq.shots[i];
    for (int c = FC_LOC_X; c <= FC_FOV; c++)   // the FC_G_POSE channels
        if (sh->ch[c].n) return 0;
    return 1;
}

// Damping (FcPlayAim): one follow for the playing sequence, started again on its target at playback start, at another
// cut or shot, and when the playhead jumps back (a loop).
static FcFollow aim_follow;
static int follow_cut = -2, follow_shot = -2, restart = 1;
static double follow_frame;
static FcPlayAim last_aim;

void fc_player_aim(FcPlayAim *out) { *out = last_aim; }

static void apply(void) {
    const FcSeq *s = &fc_doc()->seq;
    FcEval e;
    FcPose p;
    double t[3];
    eval_here(&e);
    int have = e.shot >= 0 && e.groups, aimed = have && pose_base(&e, &p, t);
    int target = e.shot >= 0 && (e.groups & FC_G_LOOKAT) ? e.lookat : FC_AIM_NONE;
    // at the player, the game thread turns the camera again at each update toward where the player is then
    // (freecam.c rt_freecam_lookat), while undamped
    freecam_lookat_play(target);
    int playing = fc_player_playing();
    int cut = pl.edit_shot ? -1 : fc_seq_cut_at(s, pl.frame);
    double step = (pl.frame - follow_frame) * (pl.dir < 0 ? -1 : 1);
    int reset = restart || !playing || cut != follow_cut || e.shot != follow_shot || step < 0 || !aim_follow.on;
    double damp = playing && isfinite(e.damping) ? e.damping : 0;   // lock camera to view: undamped
    last_aim = (FcPlayAim){FC_AIM_NONE, {0, 0, 0}, 0, 0, damp, reset};
    if (aimed) {
        if (reset) fc_follow_reset(&aim_follow, t);
        else fc_follow_step(&aim_follow, t, damp, step / (s->fps > 0 ? s->fps : 30));
        fc_look_at(p.pos, aim_follow.pos, &p.yaw, &p.pitch);
        last_aim.target = target;
        memcpy(last_aim.point, t, sizeof t);
        if (target == FC_AIM_ACTOR && s->shots[e.shot].actor_live)   // the game thread follows it during a capture
            last_aim.handle = s->shots[e.shot].actor, last_aim.epoch = s->shots[e.shot].actor_epoch;
    } else {
        aim_follow.on = 0;
    }
    follow_cut = cut, follow_shot = e.shot, follow_frame = pl.frame, restart = 0;
    if (!have) return;
    if (e.groups & FC_G_DOF) freecam_dof_set(&(FcDof){1, e.focus, e.dof});
    if (e.groups & FC_G_DAMP) {   // the panel shows the keyed damping, as the depth of field
        FcAim a;
        freecam_aim_get(&a);
        if (a.damping != e.damping) a.damping = e.damping, freecam_aim_set(&a);
    }
    // With lock camera to view the live aim takes the playhead shot's look-at, as Blender's fields show the current
    // frame's values: look-at mode and its target (an actor shot's actor as the shot has it), and a point target's
    // point, so the panel and the point gizmo show and edit it. A look-at key of none (a free or orbit shot) only
    // leaves look-at mode; a shot without look-at keys leaves the live aim alone.
    if (pl.lock_view && (e.groups & FC_G_LOOKAT) && e.shot < s->nshots) {
        FcAim a;
        freecam_aim_get(&a);
        FcAim n = a;
        if (e.lookat == FC_AIM_NONE) {
            if (n.mode == FC_MODE_LOOKAT) n.mode = FC_MODE_FREE;
        } else {
            n.mode = FC_MODE_LOOKAT, n.target = e.lookat;
            if (e.lookat == FC_AIM_ACTOR) {
                const FcShot *sh = &s->shots[e.shot];
                n.actor = (FcActorRef){sh->actor, {sh->actor_last[0], sh->actor_last[1], sh->actor_last[2]},
                                       sh->actor_live, sh->actor_epoch};
            }
        }
        // a new point target picks a point from the view (freecam.c freecam_aim_set): the shot's point goes in after
        if (memcmp(&n, &a, sizeof n)) freecam_aim_set(&n);
    }
    int lock_point = pl.lock_view && (e.groups & FC_G_LOOKAT) && e.lookat == FC_AIM_POINT;
    if ((e.groups & FC_G_POINT) || lock_point) {   // the keyed point, which the gizmo and Point X/Y/Z then edit from
        FcAim a;
        freecam_aim_get(&a);
        if (memcmp(a.point, e.point, sizeof a.point)) memcpy(a.point, e.point, sizeof a.point), freecam_aim_set(&a);
    }
    freecam_set(&p);
    last_pose = p;   // the sequence moving the camera is not a change to auto-key
}

int fc_player_lost_shot(void) {
    FcSeq *s = &fc_doc()->seq;
    for (int c = pl.edit_shot ? -1 : 0; c < (pl.edit_shot ? 0 : s->ncuts); c++) {
        int i = c < 0 ? pl.sel_shot : s->cuts[c].shot;
        if (i < 0 || i >= s->nshots || !fc_shot_has_actor(&s->shots[i])) continue;
        FcShot *sh = &s->shots[i];
        FcActorRef r = {sh->actor, {sh->actor_last[0], sh->actor_last[1], sh->actor_last[2]}, sh->actor_live,
                        sh->actor_epoch};
        double t[3];
        freecam_aim_target(FC_AIM_ACTOR, sh->look_point, &r, t);   // looked up now: a lost one turns lost
        sh->actor_live = r.live;
        memcpy(sh->actor_last, r.last, sizeof sh->actor_last);
        if (!sh->actor || !sh->actor_live) return i + 1;
    }
    return 0;
}

void fc_player_tick(double real_dt) {
    const FcSeq *s = &fc_doc()->seq;
    double len = s->end - s->start;
    static int was_playing;
    if (pl.playing && !was_playing) restart = 1;   // playback starts: the damped aim starts on its target
    was_playing = pl.playing;
    if (pl.playing) {
        pl.frame += (pl.capture ? 1 : real_dt * s->fps) * (pl.dir < 0 ? -1 : 1);
        if (pl.frame >= s->end || pl.frame < s->start) {
            if (pl.loop && !pl.capture) pl.frame = s->start + fmod(fmod(pl.frame - s->start, len) + len, len);
            else pl.frame = pl.frame >= s->end ? s->end - 1 : s->start, pl.playing = 0;
        }
    }
    if (pl.frame >= s->end) pl.frame = s->end - 1;   // the range shrank under a stopped playhead
    if (pl.frame < s->start) pl.frame = s->start;
    follow();
    for (int i = 0; i < s->nshots; i++)   // the game thread keeps an eye on every live actor target (lost jumps)
        if (s->shots[i].actor && s->shots[i].actor_live) freecam_actor_watch(s->shots[i].actor);
    int moved = pl.lock_view && pl.frame != applied;
    if (fc_player_playing() || moved) apply();
    if (!fc_player_playing()) freecam_lookat_play(FC_AIM_NONE);   // stopped: the live mode aims (freecam.c)
    // The sequence's time of day at the playhead (freecam.c writes it to the game's clock): every frame while playing,
    // and once when lock camera to view follows a moved playhead, as the view does.
    double t = s->time.n ? fc_time_wrap(fc_curve_eval(&s->time, pl.frame)) : NAN;
    freecam_time_play(fc_player_playing() ? t : NAN);
    if (!fc_player_playing() && moved && isfinite(t)) freecam_time_set(t);
    applied = pl.frame;
}

// Frames of the target shot's keys, on the sequence's timeline.
void fc_player_jump_key(int dir) {
    double sf;
    const FcShot *sh = fc_player_target(&sf);
    double shift = pl.frame - sf, best = dir > 0 ? INFINITY : -INFINITY;
    for (int c = 0; c < FC_SHOT_CH; c++)
        for (int i = 0; i < sh->ch[c].n; i++) {
            double f = sh->ch[c].k[i].f + shift;
            if (dir > 0 && f > pl.frame + 1e-9 && f < best) best = f;
            if (dir < 0 && f < pl.frame - 1e-9 && f > best) best = f;
        }
    if (isfinite(best)) fc_player_goto(best);
}

void fc_player_insert(unsigned groups) {
    fc_doc_edit_begin();
    double sf;
    FcShot *sh = fc_player_target(&sf);
    FcPose p;
    freecam_get(&p);
    int f = (int)lround(sf);
    fc_shot_key(sh, f, &p, groups);
    if (groups & FC_G_DOF) {   // the freecam's focus and strength; a shot keyed with them plays with them on
        FcDof d;
        freecam_dof_get(&d);
        fc_curve_insert(&sh->ch[FC_FOCUS], f, d.focus), fc_curve_insert(&sh->ch[FC_DOF], f, d.strength);
    }
    FcAim a;
    freecam_aim_get(&a);
    if (groups & FC_G_LOOKAT) {   // look-at mode keys its target (the shot's one point or actor with it), any other none
        int v = a.mode == FC_MODE_LOOKAT ? a.target : FC_AIM_NONE;
        fc_curve_insert(&sh->ch[FC_LOOKAT], f, v);
        if (v == FC_AIM_POINT) memcpy(sh->look_point, a.point, sizeof sh->look_point);
        if (v == FC_AIM_ACTOR) {   // the live freecam's picked actor, lost or not, as it is
            sh->actor = a.actor.handle, sh->actor_live = a.actor.live, sh->actor_epoch = a.actor.epoch;
            memcpy(sh->actor_last, a.actor.last, sizeof sh->actor_last);
        }
    }
    if (groups & FC_G_DAMP) fc_curve_insert(&sh->ch[FC_DAMP], f, a.damping);   // the panel's Damping
    if (groups & FC_G_POINT)   // the live point (the gizmo, the panel's Point X/Y/Z), all three axes together
        for (int i = 0; i < 3; i++) fc_curve_insert(&sh->ch[FC_PT_X + i], f, a.point[i]);
    fc_seq_touch(&fc_doc()->seq);
}

void fc_player_point_changed(void) {
    if (pl.autokey && !fc_player_playing()) fc_player_insert(FC_G_POINT);
}

void fc_player_delete_groups(unsigned groups, int every_frame) {
    double sf;
    FcShot *sh = fc_player_target(&sf);
    double f = every_frame ? NAN : (double)lround(sf);
    unsigned m = fc_group_channels(groups);
    int any = 0;
    for (int c = 0; c < FC_SHOT_CH && !any; c++)
        for (int i = (m >> c & 1) ? 0 : sh->ch[c].n; i < sh->ch[c].n; i++) any |= every_frame || sh->ch[c].k[i].f == f;
    if (!any) return;   // nothing there: no empty undo step
    fc_doc_edit_begin();
    fc_shot_delete_keys(fc_player_target(&sf), groups, f);
    fc_seq_touch(&fc_doc()->seq);
}

void fc_player_delete_at_playhead(void) { fc_player_delete_groups(~0u, 0); }

void fc_player_pose_changed(const FcPose *p) {
    if (!pl.autokey || fc_player_playing()) {
        have_last = streak = 0;
        return;
    }
    if (!have_last) {
        last_pose = *p, have_last = 1;
        return;
    }
    unsigned g = 0;
    for (int i = 0; i < 3; i++)
        if (fabs(p->pos[i] - last_pose.pos[i]) > POSE_EPS) g |= FC_G_LOC;
    if (fabs(p->yaw - last_pose.yaw) > POSE_EPS || fabs(p->pitch - last_pose.pitch) > POSE_EPS) g |= FC_G_ROT;
    if (fabs(p->roll - last_pose.roll) > POSE_EPS) g |= FC_G_ROLL;
    if (fabs(p->fov - last_pose.fov) > POSE_EPS) g |= FC_G_LENS;
    last_pose = *p;
    if (!g) {
        streak = 0;
        return;
    }
    if (!streak) fc_doc_edit_begin(), streak = 1;
    double sf;
    fc_shot_key(fc_player_target(&sf), (int)lround(sf), p, g);
    fc_seq_touch(&fc_doc()->seq);
}

void fc_player_key_time(void) {
    double now = freecam_time_now();
    if (!isfinite(now)) return;   // no clock (a load): nothing to key
    FcCurve *c = &fc_doc()->seq.time;
    double f = (double)lround(pl.frame);
    fc_doc_edit_begin();
    fc_curve_insert(c, f, c->n ? fc_time_near(now, fc_curve_eval(c, f)) : now);
    fc_seq_touch(&fc_doc()->seq);
}

void fc_player_delete_time(int every_frame) {
    FcCurve *c = &fc_doc()->seq.time;
    double f = (double)lround(pl.frame);
    int any = 0;
    for (int i = 0; i < c->n; i++) any |= every_frame || c->k[i].f == f;
    if (!any) return;   // nothing there: no empty undo step
    fc_doc_edit_begin();
    for (int i = c->n - 1; i >= 0; i--)
        if (every_frame || c->k[i].f == f) fc_curve_delete(c, i);
    fc_seq_touch(&fc_doc()->seq);
}

