// The freecam's open sequence and its undo (fc_doc.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fc_doc.h"
#include "fc_json.h"

#define FILE_MAX (64u << 20)   // a sequence file is a few hundred KiB at most; refuse anything absurd

static FcDoc doc;
static int ready;
// An undo step: the sequence as its JSON text, and each shot's actor liveness then (FcShot.actor_live and actor_epoch,
// which the file leaves out: a loaded actor is lost). Without it every undo would make every actor shot lost.
typedef struct { uint32_t actor, epoch; int live; } Live;
typedef struct { char *text; Live *live; int n; } Step;
static Step undo_st[FC_UNDO_MAX], redo_st[FC_UNDO_MAX];
static int nundo, nredo;

static void step_free(Step *st) { free(st->text), free(st->live); }

static void clear(Step *st, int *n) {
    for (int i = 0; i < *n; i++) step_free(&st[i]);
    *n = 0;
}

static void push(Step *st, int *n, Step step) {
    if (*n == FC_UNDO_MAX) {   // the oldest step goes
        step_free(&st[0]);
        memmove(st, st + 1, (FC_UNDO_MAX - 1) * sizeof *st);
        (*n)--;
    }
    st[(*n)++] = step;
}

static Step snapshot(void) {
    Step st = {NULL, NULL, doc.seq.nshots};
    size_t len;
    fc_json_save(&doc.seq, &st.text, &len);
    st.live = calloc((size_t)(st.n > 0 ? st.n : 1), sizeof *st.live);
    for (int i = 0; st.live && i < st.n; i++) {
        const FcShot *sh = &doc.seq.shots[i];
        st.live[i] = (Live){sh->actor, sh->actor_epoch, sh->actor_live};
    }
    return st;
}

// Puts the sequence of a snapshot in place (it was written by fc_json_save, so it reads). Each shot gets the actor
// liveness it had when the snapshot was taken, unless the same actor (handle and epoch) has been found lost since in
// the sequence being replaced (lost is for good: its slot may hold another actor now); while still live there, its
// newer last position comes along. Shot i of the text is shot i of the snapshot, so no matching is needed there; the
// sequence being replaced is matched by handle (an undone delete or duplicate moves shots).
static void restore(Step st) {
    FcSeq s;
    char err[128];
    if (fc_json_load(st.text, strlen(st.text), &s, err, sizeof err) == 0) {
        for (int i = 0; i < s.nshots && st.live && i < st.n; i++) {
            FcShot *sh = &s.shots[i];
            const Live *l = &st.live[i];
            if (!sh->actor || l->actor != sh->actor || !l->live) continue;
            sh->actor_live = 1, sh->actor_epoch = l->epoch;
            for (int k = 0; k < doc.seq.nshots; k++) {
                const FcShot *o = &doc.seq.shots[k];
                if (o->actor != sh->actor || o->actor_epoch != l->epoch) continue;
                if (!o->actor_live) {
                    sh->actor_live = 0;
                    break;
                }
                memcpy(sh->actor_last, o->actor_last, sizeof sh->actor_last);
            }
        }
        fc_seq_free(&doc.seq);
        doc.seq = s;
    }
    step_free(&st);
}

static unsigned long generation;
unsigned long fc_doc_generation(void) { return generation; }

void fc_doc_new(int fps, int start, int end) {
    generation++;
    if (ready) fc_seq_free(&doc.seq);
    clear(undo_st, &nundo), clear(redo_st, &nredo);
    fc_seq_new(&doc.seq, fps, start, end);
    doc.path[0] = 0, doc.dirty = 0;
    ready = 1;
}

FcDoc *fc_doc(void) {
    if (!ready) fc_doc_new(30, 0, 600);
    return &doc;
}

void fc_doc_edit_begin(void) {
    fc_doc();
    push(undo_st, &nundo, snapshot());
    clear(redo_st, &nredo);
    doc.dirty = 1;
}

int fc_doc_undo(void) {
    if (!nundo) return 0;
    push(redo_st, &nredo, snapshot());
    generation++;
    restore(undo_st[--nundo]);
    doc.dirty = 1;
    return 1;
}

int fc_doc_redo(void) {
    if (!nredo) return 0;
    push(undo_st, &nundo, snapshot());
    generation++;
    restore(redo_st[--nredo]);
    doc.dirty = 1;
    return 1;
}

int fc_doc_dirty(void) { return ready && doc.dirty; }

int fc_doc_save(const char *path) {
    fc_doc();
    char *text, tmp[600];
    size_t len;
    if ((size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) >= sizeof tmp) return -1;   // too long a path: not truncated
    fc_json_save(&doc.seq, &text, &len);
    FILE *f = fopen(tmp, "wb");   // written beside it, then renamed: a failed write never leaves half a file
    int ok = f && fwrite(text, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = 0;
    free(text);
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        return -1;
    }
    snprintf(doc.path, sizeof doc.path, "%s", path);
    doc.dirty = 0;
    return 0;
}

int fc_doc_load(const char *path, char *err, size_t errcap) {
    FILE *f = fopen(path, "rb");
    if (!f) return snprintf(err, errcap, "cannot open the file"), -1;
    char *text = NULL;
    size_t len = 0, cap = 0, got;
    do {
        if (len + 4096 > cap) text = realloc(text, cap = (cap + 4096) * 2);
        got = fread(text + len, 1, cap - len, f);
        len += got;
    } while (got && len < FILE_MAX);
    fclose(f);
    if (len >= FILE_MAX) return free(text), snprintf(err, errcap, "the file is too large"), -1;
    FcSeq s;
    int r = fc_json_load(text ? text : "", len, &s, err, errcap);
    free(text);
    if (r) return -1;
    fc_doc();
    fc_seq_free(&doc.seq);
    doc.seq = s;
    generation++;
    clear(undo_st, &nundo), clear(redo_st, &nredo);
    snprintf(doc.path, sizeof doc.path, "%s", path);
    doc.dirty = 0;
    return 0;
}
