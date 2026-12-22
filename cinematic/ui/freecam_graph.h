// The freecam's Graph Editor (ui/freecam_graph.cpp), drawn by the timeline (ui/freecam_timeline.cpp) in place of the
// dope sheet. C++ only: the present thread, between ImGui::Begin("Timeline") and End.
#pragma once
#include "imgui.h"

// The view in the box a..b (its time scrollbar along the bottom); v0..v1 is the visible frame range, shared with the
// dope sheet.
void freecam_graph_view(ImVec2 a, ImVec2 b, float scale, double *v0, double *v1);
bool *freecam_graph_normalise(void);   // the Normalise option (each curve drawn scaled to -1..1)
bool *freecam_timeline_graph(void);    // ui/freecam_timeline.cpp: the Graph Editor shows instead of the dope sheet
// The tests (ui/freecam_ui.cpp): where key k of shot channel ch (FC_SHOT_CH: the time curve) was drawn last frame
bool freecam_graph_key_pos(int ch, int k, ImVec2 *out);
bool freecam_graph_handle_pos(int ch, int k, int r, ImVec2 *out);   // its left (r 0) or right handle, if shown
// Ctrl+click on a channel name: only channel ch shows; again (or ch -1) every channel shows
void freecam_graph_solo(int ch);
bool freecam_graph_busy(void);         // a live G or S is under way
void freecam_graph_cancel(void);       // a live G or S ends, its keys as they were (the view switches away)
// The tests: where clip i of the cuts track was drawn last frame (ui/freecam_timeline.cpp)
bool freecam_timeline_cut_rect(int i, ImVec2 *min, ImVec2 *max);
// ui/freecam_timeline.cpp: the playhead frame a scrub to raw frame `raw` goes to, at ppf pixels per frame. The
// playhead sticks to a clip's first and last frame, a key, a marker and the range's ends: it leaves one only once the
// mouse is a few pixels past the frame (nothing pulls it in on the way there). Ctrl held: no sticking.
double freecam_timeline_scrub(double raw, double ppf);
// The ruler's step in frames at ppf pixels per frame, at least min_px apart: fractions of a second or whole seconds
double freecam_frame_step(double px_per_frame, double min_px, int fps);
// The selected clip of the cuts track, -1 none (the Shots section of Properties selects one too)
int freecam_timeline_sel_cut(void);
void freecam_timeline_select_cut(int c);
