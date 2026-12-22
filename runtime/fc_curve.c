// F-curves (fc_curve.h). Handles follow Blender's rules as far as the freecam needs them: a handle reaches a third of
// the frame gap toward its neighbour; auto handles take the slope between the neighbours; auto-clamped ones are flat
// at a local extreme and at the ends and keep their values between the neighbours', so the curve never overshoots a
// key. A Bezier segment's handles are shortened when together they reach past the segment, which keeps frame
// increasing along it, so a frame has exactly one point and bisection finds it.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fc_curve.h"

#define SAME_FRAME 1e-9
#define EASE_REACH (2.0 / 3)   // an eased handle reaches further along the segment: a gentler start or end

static void grow(FcCurve *c) {
    if (c->n < c->cap) return;
    c->cap = c->cap ? c->cap * 2 : 8;
    c->k = realloc(c->k, (size_t)c->cap * sizeof *c->k);
}

int fc_curve_insert(FcCurve *c, double frame, double value) {
    int i = 0;
    while (i < c->n && c->k[i].f < frame - SAME_FRAME) i++;
    if (i < c->n && fabs(c->k[i].f - frame) <= SAME_FRAME) {
        c->k[i].v = value;
        return i;
    }
    grow(c);
    memmove(&c->k[i + 1], &c->k[i], (size_t)(c->n - i) * sizeof *c->k);
    c->n++;
    FcKey k = {0};
    k.f = frame, k.v = value, k.interp = FC_BEZIER, k.htl = k.htr = FC_H_AUTO_CLAMPED;
    k.hl = (FcVec2){frame - 1, value}, k.hr = (FcVec2){frame + 1, value};
    c->k[i] = k;
    return i;
}

void fc_curve_delete(FcCurve *c, int i) {
    if (i < 0 || i >= c->n) return;
    memmove(&c->k[i], &c->k[i + 1], (size_t)(c->n - i - 1) * sizeof *c->k);
    c->n--;
}

static int key_cmp(const void *a, const void *b) {
    const FcKey *x = a, *y = b;
    if (x->f < y->f) return -1;
    if (x->f > y->f) return 1;
    return (int)y->sel - (int)x->sel;   // the selected key first on a shared frame
}

void fc_curve_sort(FcCurve *c) {
    if (c->n < 2) return;   // also keeps a null array away from qsort
    qsort(c->k, (size_t)c->n, sizeof *c->k, key_cmp);
    int out = 0;
    for (int i = 0; i < c->n; i++) {
        if (out && fabs(c->k[i].f - c->k[out - 1].f) <= SAME_FRAME) continue;   // the first (selected) one stays
        c->k[out++] = c->k[i];
    }
    c->n = out;
}

static double clampd(double x, double lo, double hi) {
    if (lo > hi) { double t = lo; lo = hi; hi = t; }
    return x < lo ? lo : x > hi ? hi : x;
}

void fc_curve_recalc(FcCurve *c) {
    for (int i = 0; i < c->n; i++) {
        FcKey *k = &c->k[i];
        const FcKey *p = i > 0 ? &c->k[i - 1] : NULL, *nx = i + 1 < c->n ? &c->k[i + 1] : NULL;
        double gl = p ? (k->f - p->f) / 3 : nx ? (nx->f - k->f) / 3 : 1;
        double gr = nx ? (nx->f - k->f) / 3 : gl;
        double slope = 0;
        if (p && nx) slope = (nx->v - p->v) / (nx->f - p->f);
        int extreme = p && nx && ((k->v >= p->v && k->v >= nx->v) || (k->v <= p->v && k->v <= nx->v));
        for (int side = 0; side < 2; side++) {
            int type = side ? k->htr : k->htl;
            FcVec2 *h = side ? &k->hr : &k->hl;
            double g = side ? gr : gl, dir = side ? 1 : -1;
            const FcKey *nb = side ? nx : p;
            if (type == FC_H_AUTO || type == FC_H_AUTO_CLAMPED) {
                double s = type == FC_H_AUTO_CLAMPED && (extreme || !p || !nx) ? 0 : slope;
                *h = (FcVec2){k->f + dir * g, k->v + dir * g * s};
                if (type == FC_H_AUTO_CLAMPED && nb) h->v = clampd(h->v, k->v, nb->v);
            } else if (type == FC_H_VECTOR) {
                *h = nb ? (FcVec2){k->f + (nb->f - k->f) / 3, k->v + (nb->v - k->v) / 3} : (FcVec2){k->f + dir * g, k->v};
            }
        }
    }
    // Easing presets of the segment after key i place its two inner handles while the preset is set, over what their
    // types gave above; the types stay, so another preset or none brings the type's own handle back.
    for (int i = 0; i + 1 < c->n; i++) {
        FcKey *a = &c->k[i], *b = &c->k[i + 1];
        double reach = (b->f - a->f) * EASE_REACH;
        if (a->ease == FC_EASE_IN || a->ease == FC_EASE_IN_OUT) a->hr = (FcVec2){a->f + reach, a->v};
        if (a->ease == FC_EASE_OUT || a->ease == FC_EASE_IN_OUT) b->hl = (FcVec2){b->f - reach, b->v};
    }
}

void fc_curve_set_handle(FcCurve *c, int i, int right, FcVec2 to) {
    if (i < 0 || i >= c->n) return;
    FcKey *k = &c->k[i];
    // an eased handle that is dragged keeps the drag: that side of the segment's easing ends
    FcKey *owner = right ? k : i > 0 ? &c->k[i - 1] : NULL;
    int part = right ? FC_EASE_IN : FC_EASE_OUT;
    if (owner && (owner->ease == part || owner->ease == FC_EASE_IN_OUT))
        owner->ease = (uint8_t)(owner->ease == FC_EASE_IN_OUT ? FC_EASE_IN_OUT - part : FC_EASE_NONE);
    if (k->htl <= FC_H_VECTOR || k->htr <= FC_H_VECTOR) k->htl = k->htr = FC_H_ALIGNED;
    // a handle stays on its own side of the key in frame
    if (right && to.f <= k->f) to.f = k->f + 1e-6;
    if (!right && to.f >= k->f) to.f = k->f - 1e-6;
    FcVec2 *h = right ? &k->hr : &k->hl, *o = right ? &k->hl : &k->hr;
    *h = to;
    if ((right ? k->htl : k->htr) == FC_H_ALIGNED && (right ? k->htr : k->htl) == FC_H_ALIGNED) {
        double dx = to.f - k->f, dy = to.v - k->v, d = sqrt(dx * dx + dy * dy);
        double ox = o->f - k->f, oy = o->v - k->v, len = sqrt(ox * ox + oy * oy);
        if (d > 0) *o = (FcVec2){k->f - dx / d * len, k->v - dy / d * len};
    }
}

static double bez(double a, double b, double c, double d, double t) {
    double u = 1 - t;
    return u * u * u * a + 3 * u * u * t * b + 3 * u * t * t * c + t * t * t * d;
}

double fc_curve_eval(const FcCurve *c, double frame) {
    if (!c->n) return 0;
    if (frame <= c->k[0].f) return c->k[0].v;
    if (frame >= c->k[c->n - 1].f) return c->k[c->n - 1].v;
    int i = 0;
    while (i + 2 < c->n && c->k[i + 1].f <= frame) i++;
    const FcKey *a = &c->k[i], *b = &c->k[i + 1];
    if (a->interp == FC_CONST) return a->v;
    double gap = b->f - a->f;
    if (a->interp == FC_LINEAR || gap <= 0) return a->v + (b->v - a->v) * (frame - a->f) / (gap > 0 ? gap : 1);
    // the handles, shortened together when they reach past each other in frame (Blender's correction)
    double r1 = a->hr.f - a->f, r2 = b->f - b->hl.f;
    double s = r1 + r2 > gap ? gap / (r1 + r2) : 1;
    double p1f = a->f + r1 * s, p1v = a->v + (a->hr.v - a->v) * s;
    double p2f = b->f - r2 * s, p2v = b->v + (b->hl.v - b->v) * s;
    double lo = 0, hi = 1;
    for (int it = 0; it < 64; it++) {
        double t = (lo + hi) / 2;
        if (bez(a->f, p1f, p2f, b->f, t) < frame) lo = t;
        else hi = t;
    }
    return bez(a->v, p1v, p2v, b->v, (lo + hi) / 2);
}

void fc_curve_free(FcCurve *c) {
    free(c->k);
    *c = (FcCurve){0};
}
