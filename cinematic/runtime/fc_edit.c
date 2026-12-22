// Key edits of the freecam sequencer (fc_edit.h). The curves an edit reaches: the edited shot's channels, then the
// sequence's time curve (index FC_SHOT_CH).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fc_doc.h"
#include "fc_edit.h"
#include "fc_player.h"

#define NCURVES (FC_SHOT_CH + 1)

static FcCurve *curve(int i) {
    double sf;
    return i < FC_SHOT_CH ? &fc_player_target(&sf)->ch[i] : &fc_doc()->seq.time;
}

static int any_selected(void) {
    for (int i = 0; i < NCURVES; i++) {
        const FcCurve *c = curve(i);
        for (int k = 0; k < c->n; k++)
            if (c->k[k].sel) return 1;
    }
    return 0;
}

static int g_preview;   // fc_edit_preview: edits record no undo step
void fc_edit_preview(int on) { g_preview = on != 0; }
static void begin(void) {
    if (!g_preview) fc_doc_edit_begin();
}

static void done(void) {
    for (int i = 0; i < NCURVES; i++) fc_curve_sort(curve(i));
    fc_seq_touch(&fc_doc()->seq);
}

static void shift_key(FcKey *k, double nf, double scale) {
    k->hl.f = nf + (k->hl.f - k->f) * scale;
    k->hr.f = nf + (k->hr.f - k->f) * scale;
    k->f = nf;
}

void fc_edit_move2(double dframes, double dvalue) {
    if (!any_selected()) return;
    begin();
    for (int i = 0; i < NCURVES; i++) {
        FcCurve *c = curve(i);
        int rotation = i >= FC_ROT_W && i <= FC_ROT_Z;   // quaternion parts are moved in time only
        for (int k = 0; k < c->n; k++) {
            FcKey *key = &c->k[k];
            if (!key->sel) continue;
            shift_key(key, round(key->f + dframes), 1);
            if (!rotation && dvalue != 0) key->v += dvalue, key->hl.v += dvalue, key->hr.v += dvalue;
        }
    }
    done();
}

void fc_edit_move(double dframes) { fc_edit_move2(dframes, 0); }

void fc_edit_scale(double factor, double pivot) {
    if (!any_selected() || !(factor > 0)) return;
    begin();
    double sf;
    fc_player_target(&sf);
    double shift = fc_player()->frame - sf;   // the time curve is on the sequence's frames: its pivot is shifted
    for (int i = 0; i < NCURVES; i++) {
        FcCurve *c = curve(i);
        double pv = i < FC_SHOT_CH ? pivot : pivot + shift;
        for (int k = 0; k < c->n; k++)
            if (c->k[k].sel) shift_key(&c->k[k], round(pv + (c->k[k].f - pv) * factor), factor);
    }
    done();
}

void fc_edit_delete(void) {
    if (!any_selected()) return;
    begin();
    for (int i = 0; i < NCURVES; i++) {
        FcCurve *c = curve(i);
        for (int k = c->n - 1; k >= 0; k--)
            if (c->k[k].sel) fc_curve_delete(c, k);
    }
    done();
}

// Copies of the selected keys of curve i, moved by df, become the selection.
static void copy_selected(int i, const FcKey *src, int n, double df) {
    FcCurve *c = curve(i);
    for (int k = 0; k < c->n; k++) c->k[k].sel = 0;
    for (int k = 0; k < n; k++) {
        FcKey key = src[k];
        double nf = round(key.f + df);
        int at = fc_curve_insert(c, nf, key.v);
        shift_key(&key, nf, 1);
        key.sel = 1, key.sel_hl = key.sel_hr = 0;
        c->k[at] = key;
    }
}

static FcKey *selected(int i, int *n) {
    const FcCurve *c = curve(i);
    FcKey *out = malloc((size_t)(c->n ? c->n : 1) * sizeof *out);
    *n = 0;
    for (int k = 0; k < c->n; k++)
        if (c->k[k].sel) out[(*n)++] = c->k[k];
    return out;
}

void fc_edit_duplicate(void) {
    if (!any_selected()) return;
    begin();
    for (int i = 0; i < NCURVES; i++) {
        int n;
        FcKey *keys = selected(i, &n);
        if (n) copy_selected(i, keys, n, 1);
        free(keys);
    }
    done();
}

// ---- clipboard: per curve, the copied keys with frames relative to the first selected key of all
static FcKey *clip[NCURVES];
static int nclip[NCURVES];

void fc_edit_copy(void) {
    if (!any_selected()) return;
    double first = INFINITY;
    for (int i = 0; i < NCURVES; i++) {
        free(clip[i]);
        clip[i] = selected(i, &nclip[i]);
        for (int k = 0; k < nclip[i]; k++) first = fmin(first, clip[i][k].f);
    }
    for (int i = 0; i < NCURVES; i++)
        for (int k = 0; k < nclip[i]; k++) shift_key(&clip[i][k], clip[i][k].f - first, 1);
}

void fc_edit_paste(double at) {
    int any = 0;
    for (int i = 0; i < NCURVES; i++) any |= nclip[i] > 0;
    if (!any) return;
    begin();
    for (int i = 0; i < NCURVES; i++) copy_selected(i, clip[i], nclip[i], at);
    done();
}

static void set_each(int what, int value) {
    if (!any_selected()) return;
    begin();
    for (int i = 0; i < NCURVES; i++) {
        FcCurve *c = curve(i);
        for (int k = 0; k < c->n; k++) {
            FcKey *key = &c->k[k];
            if (!key->sel) continue;
            if (what == 0) key->interp = (uint8_t)value;
            else if (what == 1) key->htl = key->htr = (uint8_t)value;
            else if (what == 2) key->ease = (uint8_t)value;
            else key->const_speed = (uint8_t)value;
        }
    }
    if (what == 3) {   // the location's segment speed lives on its X key (fc_seq.c loc_frame): Y or Z selected sets it
        FcCurve *x = curve(FC_LOC_X);
        for (int i = FC_LOC_Y; i <= FC_LOC_Z; i++) {
            const FcCurve *c = curve(i);
            for (int k = 0; k < c->n; k++)
                for (int j = 0; c->k[k].sel && j < x->n; j++)
                    if (x->k[j].f == c->k[k].f) x->k[j].const_speed = (uint8_t)value;
        }
    }
    done();
}

void fc_edit_set_interp(int interp) { set_each(0, interp); }
void fc_edit_set_handles(int type) { set_each(1, type); }
void fc_edit_set_ease(int ease) { set_each(2, ease); }
void fc_edit_set_const_speed(int on) { set_each(3, on != 0); }

void fc_edit_select_all(int on) {   // all keys, or nothing: keys and handles
    for (int i = 0; i < NCURVES; i++) {
        FcCurve *c = curve(i);
        for (int k = 0; k < c->n; k++) {
            c->k[k].sel = (uint8_t)(on != 0);
            if (!on) c->k[k].sel_hl = c->k[k].sel_hr = 0;
        }
    }
}

// ---- handles (Graph Editor). Not on the rotation's quaternion parts: the graph shows yaw and pitch derived from them.
static int handle_curve(int i) { return i < FC_ROT_W || i > FC_ROT_Z; }

static int any_handle(int keys_too) {
    for (int i = 0; i < NCURVES; i++) {
        if (!handle_curve(i)) continue;
        const FcCurve *c = curve(i);
        for (int k = 0; k < c->n; k++)
            if ((keys_too && c->k[k].sel) || c->k[k].sel_hl || c->k[k].sel_hr) return 1;
    }
    return 0;
}

void fc_edit_move_handles(double dframes, double dvalue) {
    if (!any_handle(0)) return;
    begin();
    for (int i = 0; i < NCURVES; i++) {
        if (!handle_curve(i)) continue;
        FcCurve *c = curve(i);
        for (int k = 0; k < c->n; k++) {
            if (c->k[k].sel) continue;   // a selected key moves with fc_edit_move2, its handles with it
            for (int r = 0; r < 2; r++) {
                if (!(r ? c->k[k].sel_hr : c->k[k].sel_hl)) continue;
                FcVec2 h = r ? c->k[k].hr : c->k[k].hl;
                fc_curve_set_handle(c, k, r, (FcVec2){h.f + dframes, h.v + dvalue});
            }
        }
    }
    done();
}

void fc_edit_scale_handles(double factor) {
    if (!(factor > 0) || !any_handle(1)) return;
    begin();
    for (int i = 0; i < NCURVES; i++) {
        if (!handle_curve(i)) continue;
        FcCurve *c = curve(i);
        for (int k = 0; k < c->n; k++) {
            FcKey *key = &c->k[k];
            for (int r = 0; r < 2; r++) {
                if (!key->sel && !(r ? key->sel_hr : key->sel_hl)) continue;
                FcVec2 h = r ? key->hr : key->hl;   // read after the other side: an aligned partner was set from it
                fc_curve_set_handle(c, k, r, (FcVec2){key->f + (h.f - key->f) * factor, key->v + (h.v - key->v) * factor});
            }
        }
    }
    done();
}

// ---- the live view of a modal edit
static FcKey *snap[NCURVES];
static int nsnap[NCURVES];
static int snap_shot = -1;   // the shot the keys were kept from: restore puts them back there, not into another shot

void fc_edit_snapshot(void) {
    double sf;
    snap_shot = (int)(fc_player_target(&sf) - fc_doc()->seq.shots);
    for (int i = 0; i < NCURVES; i++) {
        const FcCurve *c = curve(i);
        free(snap[i]);
        snap[i] = malloc((size_t)(c->n ? c->n : 1) * sizeof *snap[i]);
        if (c->n) memcpy(snap[i], c->k, (size_t)c->n * sizeof *c->k);
        nsnap[i] = c->n;
    }
}

void fc_edit_restore(void) {
    FcSeq *s = &fc_doc()->seq;
    if (snap_shot < 0 || snap_shot >= s->nshots) return;   // that shot is gone (an undo): nothing to put back
    for (int i = 0; i < NCURVES; i++) {
        if (!snap[i]) continue;
        FcCurve *c = i < FC_SHOT_CH ? &s->shots[snap_shot].ch[i] : &s->time;
        if (c->cap < nsnap[i]) c->k = realloc(c->k, (size_t)nsnap[i] * sizeof *c->k), c->cap = nsnap[i];
        if (nsnap[i]) memcpy(c->k, snap[i], (size_t)nsnap[i] * sizeof *c->k);
        c->n = nsnap[i];
    }
    fc_seq_touch(&fc_doc()->seq);
}

void fc_edit_select_frames(unsigned mask, double f0, double f1, int add) {
    double sf;
    fc_player_target(&sf);
    double shift = fc_player()->frame - sf;   // shot frame + shift = sequence frame
    if (f0 > f1) { double x = f0; f0 = f1; f1 = x; }
    for (int i = 0; i < NCURVES; i++) {
        FcCurve *c = curve(i);
        double s = i < FC_SHOT_CH ? shift : 0;
        for (int k = 0; k < c->n; k++) {
            int in = (mask & (1u << i)) && c->k[k].f + s >= f0 - 1e-9 && c->k[k].f + s <= f1 + 1e-9;
            c->k[k].sel = (uint8_t)(in || (add && c->k[k].sel));
        }
    }
}
