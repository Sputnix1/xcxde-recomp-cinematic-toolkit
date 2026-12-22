// The freecam's open sequence (fc_doc.c): the sequence, its file, whether it changed since the last save, and undo.
// Every edit calls fc_doc_edit_begin first, which keeps the sequence as it was (as its JSON text, fc_json.h) as one
// undo step; FC_UNDO_MAX steps are kept. Present thread only (the player and the panel run there).
#pragma once
#include <stddef.h>

#include "fc_seq.h"

#define FC_UNDO_MAX 200

typedef struct { FcSeq seq; char path[512]; int dirty; } FcDoc;

FcDoc *fc_doc(void);                       // the open document; a new empty one (30 fps, 0..600) on first use
// Counts the changes that replace the sequence as a whole (new, load, undo, redo), for caches of what it holds.
unsigned long fc_doc_generation(void);
void fc_doc_new(int fps, int start, int end);   // replaces it; undo and redo are cleared
void fc_doc_edit_begin(void);              // one undo step for the edit that follows; marks the document changed
int fc_doc_undo(void);                     // 1 when there was a step to undo
int fc_doc_redo(void);
int fc_doc_dirty(void);
int fc_doc_save(const char *path);         // 0 ok; becomes the document's file, not changed any more
int fc_doc_load(const char *path, char *err, size_t errcap);   // 0 ok; on an error the open document stays
