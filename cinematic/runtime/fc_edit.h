// Key edits of the freecam sequencer (fc_edit.c), Blender's dope sheet and Graph Editor operations, on the selected
// keys of the edited shot (fc_player_target) and of the sequence's time curve. Each edit is one undo step (fc_doc.h);
// with nothing selected an edit does nothing. Present thread.
#pragma once
#include "fc_seq.h"

#define FC_CH_MASK(c) (1u << (c))          // a shot channel, for fc_edit_select_frames
#define FC_CH_TIME (1u << FC_SHOT_CH)      // the sequence's time curve
#define FC_CH_ALL ((1u << (FC_SHOT_CH + 1)) - 1)

void fc_edit_move(double dframes);                // G: by whole frames (rounded); a moved key replaces one it lands on
void fc_edit_move2(double dframes, double dvalue); // Graph Editor G: also by value (not on rotation, Task 7)
void fc_edit_scale(double factor, double pivot);  // S: frames around the pivot (the playhead)
void fc_edit_duplicate(void);                     // Shift+D: copies a frame later, selected
void fc_edit_delete(void);                        // X, Delete
void fc_edit_copy(void);                          // Ctrl+C: frames kept relative to the first selected key
void fc_edit_paste(double at);                    // Ctrl+V at a shot frame; the pasted keys become the selection
void fc_edit_set_interp(int interp);              // T
void fc_edit_set_handles(int type);               // V
void fc_edit_set_ease(int ease);
void fc_edit_set_const_speed(int on);   // the location segments after the selected keys at an even speed
// Graph Editor handles: the selected handles (sel_hl / sel_hr, of keys not selected themselves) move by frames and value;
// S scales the handles of the selected keys and the selected handles about their keys (factor > 0). Auto and vector
// handles become aligned, as when one is dragged (fc_curve_set_handle); an eased side stops being eased.
void fc_edit_move_handles(double dframes, double dvalue);
void fc_edit_scale_handles(double factor);
// A modal edit's live view (the Graph Editor's G and S): the keys are kept, previewed edits record no undo step, and
// restore puts the kept keys back (into the shot they were kept from); the edit is then made again, recorded, once
// confirmed. While one is live the sequencer's global keys wait (freecam_ui_busy) and the playback stops.
void fc_edit_snapshot(void);
void fc_edit_restore(void);
void fc_edit_preview(int on);
// Selection (not undo steps): every key on or off; the keys of the masked curves with frames in [f0, f1] on the
// sequence's timeline (shot keys mapped through the cut under the playhead), added to the selection or replacing it.
void fc_edit_select_all(int on);
void fc_edit_select_frames(unsigned mask, double f0, double f1, int add);
