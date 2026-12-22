// Freecam sequence files (fc_json.h). Numbers are written with 17 significant digits, so a sequence reads back exactly.
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fc_json.h"

static const char *const ch_names[FC_SHOT_CH] = {"loc_x", "loc_y", "loc_z", "rot_w", "rot_x", "rot_y", "rot_z",
                                                 "roll",  "fov",   "focus", "dof",   "lookat", "damping", "point_x", "point_y",
                                                 "point_z"};

// ---- writer
typedef struct { char *p; size_t n, cap; } Buf;

static void put(Buf *b, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int w = vsnprintf(b->p ? b->p + b->n : NULL, b->p ? b->cap - b->n : 0, fmt, ap);
        va_end(ap);
        if (w < 0) return;
        if (b->p && b->n + (size_t)w < b->cap) { b->n += (size_t)w; return; }
        b->cap = (b->cap + (size_t)w + 1) * 2;
        b->p = realloc(b->p, b->cap);
    }
}

static void put_str(Buf *b, const char *s) {
    put(b, "\"");
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') put(b, "\\%c", ch);
        else if (ch < 0x20) put(b, "\\u%04x", ch);
        else put(b, "%c", ch);
    }
    put(b, "\"");
}

static void put_curve(Buf *b, const FcCurve *c) {
    put(b, "[");
    for (int i = 0; i < c->n; i++) {
        const FcKey *k = &c->k[i];
        put(b, "%s[%.17g, %.17g, %.17g, %.17g, %.17g, %.17g, %d, %d, %d, %d, %d]", i ? ", " : "", k->f, k->v, k->hl.f,
            k->hl.v, k->hr.f, k->hr.v, k->interp, k->htl, k->htr, k->ease, k->const_speed);
    }
    put(b, "]");
}

int fc_json_save(const FcSeq *s, char **out, size_t *len) {
    Buf b = {0};
    put(&b, "{\"format\": %d, \"fps\": %d, \"start\": %d, \"end\": %d,\n \"shots\": [", FC_JSON_FORMAT, s->fps, s->start,
        s->end);
    for (int i = 0; i < s->nshots; i++) {
        const FcShot *sh = &s->shots[i];
        put(&b, "%s\n  {\"name\": ", i ? "," : "");
        put_str(&b, sh->name);
        put(&b, ", \"look_point\": [%.17g, %.17g, %.17g]", sh->look_point[0], sh->look_point[1], sh->look_point[2]);
        if (sh->actor)
            put(&b, ", \"actor\": {\"handle\": %u, \"last\": [%.17g, %.17g, %.17g]}", (unsigned)sh->actor,
                sh->actor_last[0], sh->actor_last[1], sh->actor_last[2]);
        put(&b, ", \"channels\": {");
        int first = 1;
        for (int c = 0; c < FC_SHOT_CH; c++) {
            if (!sh->ch[c].n) continue;
            put(&b, "%s\n    \"%s\": ", first ? "" : ",", ch_names[c]);
            put_curve(&b, &sh->ch[c]);
            first = 0;
        }
        put(&b, "}}");
    }
    put(&b, "],\n \"cuts\": [");
    for (int i = 0; i < s->ncuts; i++) {   // [start, end, shot, offset] and, when it has one, its name
        put(&b, "%s[%d, %d, %d, %d", i ? ", " : "", s->cuts[i].start, s->cuts[i].end, s->cuts[i].shot, s->cuts[i].offset);
        if (s->cuts[i].name[0]) put(&b, ", "), put_str(&b, s->cuts[i].name);
        put(&b, "]");
    }
    put(&b, "],\n \"time\": ");
    put_curve(&b, &s->time);
    put(&b, ",\n \"markers\": [");
    for (int i = 0; i < s->nmarkers; i++) {
        put(&b, "%s[%d, ", i ? ", " : "", s->markers[i].frame);
        put_str(&b, s->markers[i].name);
        put(&b, "]");
    }
    put(&b, "]}\n");
    *out = b.p, *len = b.n;
    return 0;
}

// ---- reader: text -> a tree of values
enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };
typedef struct Jv {
    int t;
    double num;
    char *str;
    struct Jv *items;   // array items or object values
    char **keys;        // object keys
    int n;
} Jv;
typedef struct { const char *p, *end; const char *err; int depth; } Rd;

static void jv_free(Jv *v) {
    for (int i = 0; i < v->n; i++) {
        jv_free(&v->items[i]);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items), free(v->keys), free(v->str);
}

static void ws(Rd *r) {
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r')) r->p++;
}

static int parse(Rd *r, Jv *v);

static int parse_str(Rd *r, char **out) {
    if (r->p >= r->end || *r->p != '"') return r->err = "a string was expected", 0;
    r->p++;
    size_t cap = 16, n = 0;
    char *s = malloc(cap);
    while (r->p < r->end && *r->p != '"') {
        char ch = *r->p++;
        if (ch == '\\') {
            if (r->p >= r->end) break;
            char e = *r->p++;
            if (e == 'u') {
                if (r->end - r->p < 4) break;
                char hex[5] = {r->p[0], r->p[1], r->p[2], r->p[3], 0};
                r->p += 4;
                unsigned cp = (unsigned)strtoul(hex, NULL, 16);
                ch = cp < 0x80 ? (char)cp : '?';   // names are ASCII in practice; others become '?'
            } else {
                ch = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;
            }
        }
        if (n + 2 > cap) s = realloc(s, cap *= 2);
        s[n++] = ch;
    }
    if (r->p >= r->end) return free(s), r->err = "the file ends inside a string", 0;
    r->p++;
    s[n] = 0;
    *out = s;
    return 1;
}

static int parse_list(Rd *r, Jv *v, int obj) {
    char close = obj ? '}' : ']';
    r->p++;
    int cap = 0;
    ws(r);
    if (r->p < r->end && *r->p == close) return r->p++, 1;
    for (;;) {
        if (v->n == cap) {
            cap = cap ? cap * 2 : 4;
            v->items = realloc(v->items, (size_t)cap * sizeof *v->items);
            if (obj) v->keys = realloc(v->keys, (size_t)cap * sizeof *v->keys);
        }
        ws(r);
        if (obj) {
            if (!parse_str(r, &v->keys[v->n])) return 0;
            ws(r);
            if (r->p >= r->end || *r->p != ':') return free(v->keys[v->n]), r->err = "':' was expected", 0;
            r->p++;
        }
        memset(&v->items[v->n], 0, sizeof *v->items);
        if (!parse(r, &v->items[v->n])) {
            if (obj) free(v->keys[v->n]);
            jv_free(&v->items[v->n]);
            return 0;
        }
        v->n++;
        ws(r);
        if (r->p < r->end && *r->p == ',') { r->p++; continue; }
        if (r->p < r->end && *r->p == close) { r->p++; return 1; }
        return r->err = r->p >= r->end ? "the file ends early" : "',' or a closing bracket was expected", 0;
    }
}

static int parse(Rd *r, Jv *v) {
    ws(r);
    if (r->p >= r->end) return r->err = "the file ends early", 0;
    if (++r->depth > 32) return r->err = "too deeply nested", 0;
    int ok;
    char ch = *r->p;
    if (ch == '{' || ch == '[') v->t = ch == '{' ? J_OBJ : J_ARR, ok = parse_list(r, v, ch == '{');
    else if (ch == '"') v->t = J_STR, ok = parse_str(r, &v->str);
    else if (r->end - r->p >= 4 && !strncmp(r->p, "true", 4)) v->t = J_BOOL, v->num = 1, r->p += 4, ok = 1;
    else if (r->end - r->p >= 5 && !strncmp(r->p, "false", 5)) v->t = J_BOOL, r->p += 5, ok = 1;
    else if (r->end - r->p >= 4 && !strncmp(r->p, "null", 4)) v->t = J_NULL, r->p += 4, ok = 1;
    else {
        char tmp[64];
        size_t n = 0;
        while (r->p + n < r->end && n < sizeof tmp - 1 && strchr("+-0123456789.eE", r->p[n])) n++;
        memcpy(tmp, r->p, n);
        tmp[n] = 0;
        char *e;
        v->num = strtod(tmp, &e);
        ok = n && e == tmp + n && isfinite(v->num);
        if (!ok) r->err = "a value was expected";
        v->t = J_NUM, r->p += n;
    }
    r->depth--;
    return ok;
}

// ---- tree -> sequence
static const Jv *get(const Jv *o, const char *key) {
    if (o->t != J_OBJ) return NULL;
    for (int i = 0; i < o->n; i++)
        if (!strcmp(o->keys[i], key)) return &o->items[i];
    return NULL;
}

static int num(const Jv *v, double *out) { return v && v->t == J_NUM ? (*out = v->num, 1) : 0; }

static int inum(const Jv *v, int lo, int hi, int *out) {
    double d;
    if (!num(v, &d) || d != floor(d) || d < lo || d > hi) return 0;
    *out = (int)d;
    return 1;
}

static int read_curve(const Jv *a, FcCurve *c, const char **err) {
    if (!a || a->t != J_ARR) return *err = "a curve is not a list of keys", 0;
    for (int i = 0; i < a->n; i++) {
        const Jv *k = &a->items[i];
        double d[6];
        int e[5];
        if (k->t != J_ARR || k->n != 11) return *err = "a key is not 11 numbers", 0;
        for (int j = 0; j < 6; j++)
            if (!num(&k->items[j], &d[j])) return *err = "a key holds something other than a number", 0;
        static const int hi[5] = {FC_BEZIER, FC_H_FREE, FC_H_FREE, FC_EASE_IN_OUT, 1};
        for (int j = 0; j < 5; j++)
            if (!inum(&k->items[6 + j], 0, hi[j], &e[j])) return *err = "a key's interpolation or handles are unknown", 0;
        if (c->n && d[0] <= c->k[c->n - 1].f) return *err = "keys are not in frame order", 0;
        int idx = fc_curve_insert(c, d[0], d[1]);
        FcKey *key = &c->k[idx];
        key->hl = (FcVec2){d[2], d[3]}, key->hr = (FcVec2){d[4], d[5]};
        key->interp = (uint8_t)e[0], key->htl = (uint8_t)e[1], key->htr = (uint8_t)e[2], key->ease = (uint8_t)e[3];
        key->const_speed = (uint8_t)e[4];
    }
    return 1;
}

static int read_seq(const Jv *root, FcSeq *s, const char **err) {
    int fmt;
    if (root->t != J_OBJ) return *err = "not a freecam sequence (no object at the top)", 0;
    if (!inum(get(root, "format"), 0, 1000000, &fmt)) return *err = "no format number", 0;
    if (fmt != FC_JSON_FORMAT) return *err = "made by a newer freecam (unknown format)", 0;
    if (!inum(get(root, "fps"), 1, 1000, &s->fps) || !inum(get(root, "start"), -1000000, 1000000, &s->start) ||
        !inum(get(root, "end"), -1000000, 1000000, &s->end) || s->end <= s->start)
        return *err = "the frame rate or range is not valid", 0;
    const Jv *shots = get(root, "shots"), *cuts = get(root, "cuts");
    if (!shots || shots->t != J_ARR || !shots->n) return *err = "no shots", 0;
    for (int i = 0; i < shots->n; i++) {
        const Jv *sh = &shots->items[i], *name = get(sh, "name"), *chs = get(sh, "channels"), *lp = get(sh, "look_point");
        if (sh->t != J_OBJ || !name || name->t != J_STR) return *err = "a shot has no name", 0;
        int idx = fc_seq_add_shot(s, name->str);   // it reallocates the array: index first, then the pointer
        FcShot *dst = &s->shots[idx];
        if (lp && (lp->t != J_ARR || lp->n != 3 || !num(&lp->items[0], &dst->look_point[0]) ||
                   !num(&lp->items[1], &dst->look_point[1]) || !num(&lp->items[2], &dst->look_point[2])))
            return *err = "a shot's look-at point is not 3 numbers", 0;
        const Jv *ac = get(sh, "actor");
        if (ac) {   // optional; the actor is lost after a load (actor_live and actor_epoch stay 0)
            const Jv *hd = get(ac, "handle"), *la = get(ac, "last");
            double h;
            if (ac->t != J_OBJ || !num(hd, &h) || h < 1 || h > 4294967295.0 || h != floor(h) || !la || la->t != J_ARR ||
                la->n != 3 || !num(&la->items[0], &dst->actor_last[0]) || !num(&la->items[1], &dst->actor_last[1]) ||
                !num(&la->items[2], &dst->actor_last[2]))
                return *err = "a shot's actor is not a handle and a position", 0;
            dst->actor = (uint32_t)h;
        }
        if (chs && chs->t != J_OBJ) return *err = "a shot's channels are not an object", 0;
        for (int c = 0; chs && c < FC_SHOT_CH; c++) {
            const Jv *cv = get(chs, ch_names[c]);
            if (cv && !read_curve(cv, &dst->ch[c], err)) return 0;
        }
        // the rotation is one quaternion: its four curves key the same frames (the editors move them together)
        for (int c = FC_ROT_X; c <= FC_ROT_Z; c++) {
            const FcCurve *w = &dst->ch[FC_ROT_W], *o = &dst->ch[c];
            int same = o->n == w->n;
            for (int k = 0; same && k < w->n; k++) same = o->k[k].f == w->k[k].f;
            if (!same) return *err = "a shot's rotation keys are not on the same frames", 0;
        }
    }
    if (!cuts || cuts->t != J_ARR) return *err = "no cuts", 0;
    for (int i = 0; i < cuts->n; i++) {
        const Jv *c = &cuts->items[i];
        FcCut cut = {0, 0, 0, 0, ""};
        if (c->t != J_ARR || (c->n != 4 && !(c->n == 5 && c->items[4].t == J_STR)) || !inum(&c->items[0], -1000000, 1000000, &cut.start) ||
            !inum(&c->items[1], -1000000, 1000000, &cut.end) || !inum(&c->items[2], 0, s->nshots - 1, &cut.shot) ||
            !inum(&c->items[3], -1000000, 1000000, &cut.offset))
            return *err = "a cut is not valid", 0;
        if (c->n == 5) snprintf(cut.name, sizeof cut.name, "%s", c->items[4].str);
        // clamped to the range (an earlier build let the range shrink under its cuts); nothing left: dropped
        if (cut.start < s->start) cut.offset += s->start - cut.start, cut.start = s->start;
        if (cut.end > s->end) cut.end = s->end;
        if (cut.end <= cut.start) continue;
        if (fc_seq_add_cut(s, cut) < 0) return *err = "cuts overlap", 0;
    }
    const Jv *time = get(root, "time"), *markers = get(root, "markers");
    if (time && !read_curve(time, &s->time, err)) return 0;
    if (markers) {
        if (markers->t != J_ARR) return *err = "markers are not a list", 0;
        for (int i = 0; i < markers->n; i++) {   // in frame order whatever the file's (fc_seq_add_marker sorts)
            const Jv *m = &markers->items[i];
            int frame;
            if (m->t != J_ARR || m->n != 2 || !inum(&m->items[0], -1000000, 1000000, &frame) || m->items[1].t != J_STR)
                return *err = "a marker is not a frame and a name", 0;
            fc_seq_add_marker(s, frame, m->items[1].str);
        }
    }
    return 1;
}

int fc_json_load(const char *text, size_t len, FcSeq *out, char *err, size_t errcap) {
    Rd r = {text, text + len, NULL, 0};
    Jv root = {0};
    const char *why = NULL;
    if (!parse(&r, &root)) why = r.err;
    else {
        ws(&r);
        if (r.p != r.end) why = "something follows the sequence";
    }
    FcSeq s;
    memset(&s, 0, sizeof s);
    if (!why && !read_seq(&root, &s, &why)) fc_seq_free(&s);
    jv_free(&root);
    if (why) {
        snprintf(err, errcap, "%s", why);
        return -1;
    }
    fc_seq_touch(&s);
    *out = s;
    return 0;
}
