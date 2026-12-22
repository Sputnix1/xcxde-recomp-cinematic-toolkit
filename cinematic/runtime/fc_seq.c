// Freecam sequences (fc_seq.h).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fc_seq.h"

#define DEG (3.14159265358979323846 / 180)
#define ARC_SAMPLES FC_ARC_SAMPLES
#define DEFAULT_FOV 40.0

void fc_seq_new(FcSeq *s, int fps, int start, int end) {
    memset(s, 0, sizeof *s);
    s->fps = fps, s->start = start, s->end = end > start ? end : start + 1;
    fc_seq_add_shot(s, "Shot 1");
    s->cuts = calloc(1, sizeof *s->cuts);
    s->ncuts = 1;
    s->cuts[0] = (FcCut){s->start, s->end, 0, s->start, ""};
}

void fc_seq_free(FcSeq *s) {
    for (int i = 0; i < s->nshots; i++)
        for (int c = 0; c < FC_SHOT_CH; c++) fc_curve_free(&s->shots[i].ch[c]);
    fc_curve_free(&s->time);
    free(s->shots), free(s->cuts), free(s->markers);
    memset(s, 0, sizeof *s);
}

int fc_seq_add_shot(FcSeq *s, const char *name) {
    s->shots = realloc(s->shots, (size_t)(s->nshots + 1) * sizeof *s->shots);
    FcShot *sh = &s->shots[s->nshots];
    memset(sh, 0, sizeof *sh);
    snprintf(sh->name, sizeof sh->name, "%s", name);
    return s->nshots++;
}

static void curve_copy(FcCurve *dst, const FcCurve *src) {
    *dst = (FcCurve){0};
    if (!src->n) return;
    dst->k = malloc((size_t)src->n * sizeof *dst->k);
    memcpy(dst->k, src->k, (size_t)src->n * sizeof *dst->k);
    dst->n = dst->cap = src->n;
}

int fc_seq_dup_shot(FcSeq *s, int i) {
    if (i < 0 || i >= s->nshots) return -1;
    char name[FC_NAME_MAX + 8];
    snprintf(name, sizeof name, "%s copy", s->shots[i].name);
    int d = fc_seq_add_shot(s, name);   // reallocates: index the source again afterwards
    for (int c = 0; c < FC_SHOT_CH; c++) curve_copy(&s->shots[d].ch[c], &s->shots[i].ch[c]);
    FcShot *dst = &s->shots[d], *src = &s->shots[i];
    memcpy(dst->look_point, src->look_point, sizeof dst->look_point);
    dst->actor = src->actor, dst->actor_live = src->actor_live, dst->actor_epoch = src->actor_epoch;
    memcpy(dst->actor_last, src->actor_last, sizeof dst->actor_last);
    return d;
}

int fc_shot_has_actor(const FcShot *sh) {
    for (int i = 0; i < sh->ch[FC_LOOKAT].n; i++)
        if (lround(sh->ch[FC_LOOKAT].k[i].v) == FC_AIM_ACTOR) return 1;
    return 0;
}

void fc_seq_delete_shot(FcSeq *s, int i) {
    if (i < 0 || i >= s->nshots || s->nshots == 1) return;
    for (int c = 0; c < FC_SHOT_CH; c++) fc_curve_free(&s->shots[i].ch[c]);
    memmove(&s->shots[i], &s->shots[i + 1], (size_t)(s->nshots - i - 1) * sizeof *s->shots);
    s->nshots--;
    int out = 0;
    for (int k = 0; k < s->ncuts; k++) {
        if (s->cuts[k].shot == i) continue;
        if (s->cuts[k].shot > i) s->cuts[k].shot--;
        s->cuts[out++] = s->cuts[k];
    }
    s->ncuts = out;
}

void fc_seq_touch(FcSeq *s) {
    for (int i = 0; i < s->nshots; i++)
        for (int c = 0; c < FC_SHOT_CH; c++) {
            FcCurve *cu = &s->shots[i].ch[c];
            if (c == FC_LOOKAT)
                for (int k = 0; k < cu->n; k++) cu->k[k].interp = FC_CONST;
            fc_curve_recalc(cu);
        }
    fc_curve_recalc(&s->time);
}

// ---- rotation: yaw about +Y, then pitch about the camera's own X; forward (0, 0, 1) at yaw 0, pitch 0 (freecam.h)
static void qmul(const double a[4], const double b[4], double o[4]) {
    o[0] = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];
    o[1] = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];
    o[2] = a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1];
    o[3] = a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0];
}

void fc_quat_from_yp(double yaw, double pitch, double q[4]) {
    double qy[4] = {cos(yaw * DEG / 2), 0, sin(yaw * DEG / 2), 0};
    double qp[4] = {cos(-pitch * DEG / 2), sin(-pitch * DEG / 2), 0, 0};   // about +X a positive angle looks down
    qmul(qy, qp, q);
}

void fc_quat_to_yp(const double q[4], double *yaw, double *pitch) {
    double w = q[0], x = q[1], y = q[2], z = q[3];
    // the rotated forward (0, 0, 1): the third column of the rotation matrix
    double fx = 2 * (x * z + w * y), fy = 2 * (y * z - w * x), fz = 1 - 2 * (x * x + y * y);
    *yaw = atan2(fx, fz) / DEG;
    *pitch = asin(fy > 1 ? 1 : fy < -1 ? -1 : fy) / DEG;
}

void fc_shot_key(FcShot *sh, int frame, const FcPose *p, unsigned groups) {
    if (groups & FC_G_LOC)
        for (int i = 0; i < 3; i++) fc_curve_insert(&sh->ch[FC_LOC_X + i], frame, p->pos[i]);
    if (groups & FC_G_ROT) {
        double q[4];
        fc_quat_from_yp(p->yaw, p->pitch, q);
        // the sign of the key before this frame's: interpolation then takes the shorter way round. Each component's
        // own last key before the frame (the four curves keep their keys on the same frames, but a component's
        // index is never assumed valid for another's curve)
        double dot = 0;
        int have = 1;
        for (int i = 0; i < 4 && have; i++) {
            const FcCurve *c = &sh->ch[FC_ROT_W + i];
            int prev = -1;
            for (int k = 0; k < c->n && c->k[k].f < frame; k++) prev = k;
            if (prev < 0) have = 0;
            else dot += q[i] * c->k[prev].v;
        }
        if (have && dot < 0)
            for (int i = 0; i < 4; i++) q[i] = -q[i];
        for (int i = 0; i < 4; i++) fc_curve_insert(&sh->ch[FC_ROT_W + i], frame, q[i]);
    }
    if (groups & FC_G_ROLL) fc_curve_insert(&sh->ch[FC_ROLL], frame, p->roll);
    if (groups & FC_G_LENS) fc_curve_insert(&sh->ch[FC_FOV], frame, p->fov);
}

unsigned fc_group_channels(unsigned groups) {
    unsigned m = 0;
    if (groups & FC_G_LOC) m |= 7u << FC_LOC_X;
    if (groups & FC_G_ROT) m |= 15u << FC_ROT_W;   // the quaternion's four parts together
    if (groups & FC_G_ROLL) m |= 1u << FC_ROLL;
    if (groups & FC_G_LENS) m |= 1u << FC_FOV;
    if (groups & FC_G_DOF) m |= 1u << FC_FOCUS | 1u << FC_DOF;
    if (groups & FC_G_LOOKAT) m |= 1u << FC_LOOKAT;
    if (groups & FC_G_DAMP) m |= 1u << FC_DAMP;
    if (groups & FC_G_POINT) m |= 7u << FC_PT_X;
    return m;
}

int fc_shot_delete_keys(FcShot *sh, unsigned groups, double frame) {
    unsigned m = fc_group_channels(groups);
    int n = 0;
    for (int c = 0; c < FC_SHOT_CH; c++)
        for (int i = (m >> c & 1) ? sh->ch[c].n - 1 : -1; i >= 0; i--)
            if (isnan(frame) || sh->ch[c].k[i].f == frame) fc_curve_delete(&sh->ch[c], i), n++;
    return n;
}

// Location at frame; along a constant-speed segment the frame is first moved to where an even speed would be. arc
// (or NULL) keeps the segment's arc-length table for the next call (fc_shot_eval_arc).
static double loc_frame(const FcShot *sh, double frame, FcArc *arc) {
    const FcCurve *cx = &sh->ch[FC_LOC_X];
    int i = -1;
    for (int k = 0; k + 1 < cx->n; k++)
        if (cx->k[k].f <= frame && frame < cx->k[k + 1].f) i = k;
    if (i < 0 || !cx->k[i].const_speed) return frame;
    double f0 = cx->k[i].f, f1 = cx->k[i + 1].f, own[ARC_SAMPLES + 1], *len = arc ? arc->len : own, prev[3];
    if (!arc || arc->seg != i) {
        len[0] = 0;
        for (int c = 0; c < 3; c++) prev[c] = fc_curve_eval(&sh->ch[FC_LOC_X + c], f0);
        for (int j = 1; j <= ARC_SAMPLES; j++) {
            double u = f0 + (f1 - f0) * j / ARC_SAMPLES, d = 0;
            for (int c = 0; c < 3; c++) {
                double v = fc_curve_eval(&sh->ch[FC_LOC_X + c], u);
                d += (v - prev[c]) * (v - prev[c]);
                prev[c] = v;
            }
            len[j] = len[j - 1] + sqrt(d);
        }
        if (arc) arc->seg = i, arc->builds++;
    }
    if (len[ARC_SAMPLES] <= 0) return frame;
    double want = (frame - f0) / (f1 - f0) * len[ARC_SAMPLES];
    int j = 1;
    while (j < ARC_SAMPLES && len[j] < want) j++;
    double seg = len[j] - len[j - 1], t = seg > 0 ? (want - len[j - 1]) / seg : 0;
    return f0 + (f1 - f0) * (j - 1 + t) / ARC_SAMPLES;
}

// The look-at channels: the target, the damping and the point (fc_shot_eval and fc_shot_eval_aim).
static void eval_aim(const FcShot *sh, double frame, FcEval *out) {
    out->lookat = 0;
    out->damping = 0;
    memcpy(out->point, sh->look_point, sizeof out->point);
    if (sh->ch[FC_LOOKAT].n) out->lookat = (int)lround(fc_curve_eval(&sh->ch[FC_LOOKAT], frame)), out->groups |= FC_G_LOOKAT;
    if (sh->ch[FC_DAMP].n) out->damping = fc_curve_eval(&sh->ch[FC_DAMP], frame), out->groups |= FC_G_DAMP;
    for (int i = 0; i < 3; i++)   // per axis: an axis without keys keeps the shot's look_point
        if (sh->ch[FC_PT_X + i].n) out->point[i] = fc_curve_eval(&sh->ch[FC_PT_X + i], frame), out->groups |= FC_G_POINT;
}

void fc_shot_eval(const FcShot *sh, double frame, FcEval *out) { fc_shot_eval_arc(sh, frame, out, NULL); }

void fc_shot_eval_arc(const FcShot *sh, double frame, FcEval *out, FcArc *arc) {
    memset(&out->pose, 0, sizeof out->pose);
    out->pose.fov = DEFAULT_FOV;
    out->groups = 0;
    out->focus = out->dof = 0;
    if (sh->ch[FC_LOC_X].n) {
        double lf = loc_frame(sh, frame, arc);
        for (int i = 0; i < 3; i++) out->pose.pos[i] = fc_curve_eval(&sh->ch[FC_LOC_X + i], lf);
        out->groups |= FC_G_LOC;
    }
    if (sh->ch[FC_ROT_W].n) {
        double q[4], n = 0;
        for (int i = 0; i < 4; i++) q[i] = fc_curve_eval(&sh->ch[FC_ROT_W + i], frame), n += q[i] * q[i];
        if (n > 0) {
            n = sqrt(n);
            for (int i = 0; i < 4; i++) q[i] /= n;
            fc_quat_to_yp(q, &out->pose.yaw, &out->pose.pitch);
            out->groups |= FC_G_ROT;
        }
    }
    if (sh->ch[FC_ROLL].n) out->pose.roll = fc_curve_eval(&sh->ch[FC_ROLL], frame), out->groups |= FC_G_ROLL;
    if (sh->ch[FC_FOV].n) out->pose.fov = fc_curve_eval(&sh->ch[FC_FOV], frame), out->groups |= FC_G_LENS;
    if (sh->ch[FC_FOCUS].n || sh->ch[FC_DOF].n) {
        out->focus = fc_curve_eval(&sh->ch[FC_FOCUS], frame);
        out->dof = fc_curve_eval(&sh->ch[FC_DOF], frame);
        out->groups |= FC_G_DOF;
    }
    eval_aim(sh, frame, out);
}

void fc_shot_eval_aim(const FcShot *sh, double frame, FcEval *out) {
    memset(&out->pose, 0, sizeof out->pose);
    out->pose.fov = DEFAULT_FOV;
    out->groups = 0;
    out->focus = out->dof = 0;
    eval_aim(sh, frame, out);
}

int fc_seq_cut_at(const FcSeq *s, double frame) {
    for (int i = 0; i < s->ncuts; i++)
        if (s->cuts[i].start <= frame && frame < s->cuts[i].end) return i;
    return -1;
}

void fc_seq_eval(const FcSeq *s, double frame, FcEval *out) {
    out->has_time = s->time.n > 0;
    out->time_min = out->has_time ? fc_curve_eval(&s->time, frame) : 0;
    int c = fc_seq_cut_at(s, frame);
    if (c < 0 || s->cuts[c].shot < 0 || s->cuts[c].shot >= s->nshots) {
        out->shot = -1, out->groups = 0;
        return;
    }
    out->shot = s->cuts[c].shot;
    out->shot_frame = s->cuts[c].offset + (frame - s->cuts[c].start);
    fc_shot_eval(&s->shots[out->shot], out->shot_frame, out);
}

int fc_seq_cut_set(FcSeq *s, int i, int start, int end) {
    if (i < 0 || i >= s->ncuts) return 0;
    int lo = i > 0 ? s->cuts[i - 1].end : s->start;
    int hi = i + 1 < s->ncuts ? s->cuts[i + 1].start : s->end;
    if (start < lo) start = lo;
    if (start > hi - 1) start = hi - 1;
    if (end > hi) end = hi;
    if (end < start + 1) end = start + 1;
    s->cuts[i].start = start, s->cuts[i].end = end;
    return 1;
}

int fc_seq_add_cut(FcSeq *s, FcCut cut) {
    if (cut.end <= cut.start) return -1;
    int i = 0;
    while (i < s->ncuts && s->cuts[i].start < cut.start) i++;
    if ((i > 0 && s->cuts[i - 1].end > cut.start) || (i < s->ncuts && s->cuts[i].start < cut.end)) return -1;
    s->cuts = realloc(s->cuts, (size_t)(s->ncuts + 1) * sizeof *s->cuts);
    memmove(&s->cuts[i + 1], &s->cuts[i], (size_t)(s->ncuts - i) * sizeof *s->cuts);
    s->cuts[i] = cut;
    s->ncuts++;
    return i;
}

void fc_seq_set_range(FcSeq *s, int start, int end) {
    if (end <= start) end = start + 1;
    int out = 0;
    for (int i = 0; i < s->ncuts; i++) {
        FcCut c = s->cuts[i];
        if (c.start == s->start && c.end == s->end) c.start = start, c.offset += start - s->start, c.end = end;
        if (c.start < start) c.offset += start - c.start, c.start = start;
        if (c.end > end) c.end = end;
        if (c.end > c.start) s->cuts[out++] = c;
    }
    s->ncuts = out;
    s->start = start, s->end = end;
}

void fc_seq_delete_cut(FcSeq *s, int i) {
    if (i < 0 || i >= s->ncuts) return;
    memmove(&s->cuts[i], &s->cuts[i + 1], (size_t)(s->ncuts - i - 1) * sizeof *s->cuts);
    s->ncuts--;
}

// The frames cut i may reach: from its left neighbour's end (or the range's start) to its right neighbour's start.
static void cut_room(const FcSeq *s, int i, int *lo, int *hi) {
    *lo = i > 0 ? s->cuts[i - 1].end : s->start;
    *hi = i + 1 < s->ncuts ? s->cuts[i + 1].start : s->end;
}

int fc_seq_cut_move(FcSeq *s, int i, int frames) {
    if (i < 0 || i >= s->ncuts) return 0;
    int lo, hi;
    cut_room(s, i, &lo, &hi);
    FcCut *c = &s->cuts[i];
    if (c->start + frames < lo) frames = lo - c->start;
    if (c->end + frames > hi) frames = hi - c->end;
    c->start += frames, c->end += frames;
    return frames;
}

void fc_seq_cut_trim(FcSeq *s, int i, int right, int frame) {
    if (i < 0 || i >= s->ncuts) return;
    int lo, hi;
    cut_room(s, i, &lo, &hi);
    FcCut *c = &s->cuts[i];
    if (right) {
        c->end = frame > hi ? hi : frame < c->start + 1 ? c->start + 1 : frame;
        return;
    }
    int start = frame < lo ? lo : frame > c->end - 1 ? c->end - 1 : frame;
    c->offset += start - c->start;
    c->start = start;
}

int fc_seq_blade(FcSeq *s, double frame, int shot) {
    int f = (int)floor(frame);
    if (shot < 0 || shot >= s->nshots || f < s->start || f >= s->end) return -1;
    int i = fc_seq_cut_at(s, f);
    if (i >= 0) {
        FcCut *c = &s->cuts[i];
        if (f == c->start) {
            if (c->shot != shot) c->shot = shot, c->offset = f;
            return i;
        }
        FcCut tail = {f, c->end, shot, shot == c->shot ? c->offset + (f - c->start) : f, ""};
        c->end = f;
        return fc_seq_add_cut(s, tail);
    }
    int next = s->end;
    for (int k = 0; k < s->ncuts; k++)
        if (s->cuts[k].start > f && s->cuts[k].start < next) next = s->cuts[k].start;
    return fc_seq_add_cut(s, (FcCut){f, next, shot, f, ""});
}

void fc_seq_add_marker(FcSeq *s, int frame, const char *name) {
    int i = 0;
    while (i < s->nmarkers && s->markers[i].frame < frame) i++;
    if (i < s->nmarkers && s->markers[i].frame == frame) {
        snprintf(s->markers[i].name, sizeof s->markers[i].name, "%s", name);
        return;
    }
    s->markers = realloc(s->markers, (size_t)(s->nmarkers + 1) * sizeof *s->markers);
    memmove(&s->markers[i + 1], &s->markers[i], (size_t)(s->nmarkers - i) * sizeof *s->markers);
    s->markers[i].frame = frame;
    snprintf(s->markers[i].name, sizeof s->markers[i].name, "%s", name);
    s->nmarkers++;
}

void fc_seq_delete_marker(FcSeq *s, int i) {
    if (i < 0 || i >= s->nmarkers) return;
    memmove(&s->markers[i], &s->markers[i + 1], (size_t)(s->nmarkers - i - 1) * sizeof *s->markers);
    s->nmarkers--;
}

double fc_time_wrap(double minutes) {
    double m = fmod(minutes, 1440.0);
    return m < 0 ? m + 1440 : m;
}
