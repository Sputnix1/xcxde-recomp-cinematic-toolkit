// The freecam's timeline and dope sheet (freecam_ui.h freecam_timeline_layout; spec sections 5 and 9), after Blender's:
// a header with transport and playback settings, a frame ruler with the playhead, and rows of keys: a summary, the
// shot's channel groups (each expandable to its channels), the sequence's time of day, and markers; the cuts track is
// shown above them. Keys are drawn on the sequence's timeline; the shot's keys through the cut under the playhead.
//
// Over the timeline (as in Blender's dope sheet): click selects (Shift adds or removes), dragging a key moves the
// selection, dragging empty space box-selects; G grabs and S scales the selection (around the playhead) following the
// mouse until a click or Enter confirms and a right-click cancels; Shift+D duplicates and grabs; X or Delete deletes;
// A selects all, Alt+A none; Ctrl+C / Ctrl+V copy and paste at the playhead; M adds a marker; Home fits the range;
// Ctrl+wheel zooms, the wheel or a middle-drag pans; clicking or dragging the ruler scrubs; Tab (or the header's Graph
// box) shows the Graph Editor in its place (ui/freecam_graph.cpp). Edits are undo steps
// (fc_edit.c); selection is not. Present thread.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

extern "C" {
#include "fc_doc.h"
#include "fc_edit.h"
#include "fc_player.h"
#include "fc_seq.h"
#include "input_map.h"
#include "input_wsys.h"
}
#include "ui/freecam_graph.h"
#include "ui/freecam_ui.h"

namespace {

enum { MODE_NONE, MODE_PRESS, MODE_GRAB, MODE_SCALE, MODE_BOX, MODE_SCRUB, MODE_PAN, MODE_CUT_MOVE, MODE_CUT_LEFT,
       MODE_CUT_RIGHT };

struct Group { const char *name; int ch0, nch; };
const Group k_groups[] = {{"Location", FC_LOC_X, 3}, {"Rotation", FC_ROT_W, 4}, {"Roll", FC_ROLL, 1},
                          {"Lens (FOV)", FC_FOV, 1}, {"Depth of field", FC_FOCUS, 2}, {"Look-at", FC_LOOKAT, 1},
                          {"Damping", FC_DAMP, 1}, {"Point", FC_PT_X, 3}};
const int k_ngroups = (int)(sizeof k_groups / sizeof k_groups[0]);
// A group with rows of its own channels: not the rotation, whose four quaternion parts are one key (editing one part
// alone would turn the camera wrongly and leave the curves on different frames)
bool expands(int g) { return k_groups[g].nch > 1 && k_groups[g].ch0 != FC_ROT_W; }
const char *const k_ch_name[FC_SHOT_CH] = {"X", "Y", "Z", "W", "X", "Y", "Z", "Roll", "FOV", "Focus", "Strength", "Target", "Damping", "X", "Y", "Z"};

enum { ROW_KEYS, ROW_CUTS, ROW_MARKERS };
struct Row { const char *name; unsigned mask; int kind, group; bool child; };

struct State {
    double v0 = 0, v1 = 600;    // the visible frames
    bool fitted = false;
    bool expanded[k_ngroups] = {};
    int mode = MODE_NONE;
    bool mode_by_drag = false;  // a grab started by dragging a key ends on release
    ImVec2 m0;                  // the mouse where the mode began
    double pan_v0 = 0;
    float scroll = 0;           // rows scrolled up, pixels
    bool graph = false;         // the Graph Editor instead of the dope sheet (Tab over the timeline)
    int sel_cut = -1;           // the selected clip of the cuts track (Delete removes it), -1 none
    FcCut cut0 = {};                // the clip as a move or trim of it began
    bool cut_began = false;     // that move has made its undo step
    int ncuts_seen = 0;         // the clip count sel_cut was chosen with (freecam_timeline_select_cut)
    bool tab_was = false;
} T;

uint8_t g_was[KEY_COUNT], g_now[KEY_COUNT];

void keys_frame(bool over) {
    memcpy(g_was, g_now, sizeof g_was);
    static const int watched[] = {KEY_G, KEY_S, KEY_D, KEY_X, KEY_DELETE, KEY_A, KEY_C, KEY_V, KEY_M, KEY_HOME, KEY_ENTER,
                                  KEY_B};
    memset(g_now, 0, sizeof g_now);
    if (!over || !ikb_foreground() || freecam_ui_wants_keyboard()) return;
    for (int k : watched) g_now[k] = (uint8_t)ikb_down(k);
}
bool pressed(int k) { return g_now[k] && !g_was[k]; }
bool ctrl() { return ikb_down(KEY_LCTRL) || ikb_down(KEY_RCTRL); }
bool shift() { return ikb_down(KEY_LSHIFT) || ikb_down(KEY_RSHIFT); }
bool alt() { return ikb_down(KEY_LALT); }

// The curve of bit i of a row mask: a shot channel, or the sequence's time curve.
FcCurve *curve_of(int i) {
    double sf;
    return i < FC_SHOT_CH ? &fc_player_target(&sf)->ch[i] : &fc_doc()->seq.time;
}

// Where the edited shot's keys show on the sequence's timeline: under each clip of that shot (shot frame + shift =
// sequence frame, within [s0, s1)), as Unreal maps a shot under its sections; a key no clip reaches shows nowhere (it
// has no effect either). In Shot only, or for a shot without clips, the shot's own frames over the whole timeline.
// The time of day is on the sequence's frames already.
struct Span { double s0, s1, shift; };
std::vector<Span> spans(int curve) {
    if (curve == FC_SHOT_CH) return {{-INFINITY, INFINITY, 0}};
    const FcSeq *s = &fc_doc()->seq;
    const FcPlayer *pl = fc_player();
    double sf;
    const FcShot *sh = fc_player_target(&sf);
    std::vector<Span> out;
    if (!pl->edit_shot)
        for (int c = 0; c < s->ncuts; c++)
            if (&s->shots[s->cuts[c].shot] == sh)
                out.push_back({(double)s->cuts[c].start, (double)s->cuts[c].end, (double)(s->cuts[c].start - s->cuts[c].offset)});
    if (out.empty()) out.push_back({-INFINITY, INFINITY, pl->frame - sf});
    return out;
}

// Each key of the masked curves at each place it shows: fn(curve, key, sequence frame, shift).
template <class F> void each_shown(unsigned mask, F fn) {
    for (int i = 0; i <= FC_SHOT_CH; i++) {
        if (!(mask & (1u << i))) continue;
        FcCurve *c = curve_of(i);
        for (const Span &sp : spans(i))
            for (int k = 0; k < c->n; k++) {
                double f = c->k[k].f + sp.shift;
                if (f >= sp.s0 - 1e-9 && f < sp.s1) fn(c, k, f, i == FC_SHOT_CH ? NAN : sp.shift);   // NAN: sequence frames
            }
    }
}

struct Diamond { double f, shift; bool sel; };

std::vector<Diamond> diamonds(unsigned mask) {
    std::vector<Diamond> out;
    each_shown(mask, [&](FcCurve *c, int k, double f, double shift) {
        auto it = std::find_if(out.begin(), out.end(), [&](const Diamond &d) { return fabs(d.f - f) < 1e-6; });
        if (it == out.end()) out.push_back({f, shift, c->k[k].sel != 0});
        else it->sel = it->sel || c->k[k].sel;
    });
    return out;
}

// Selects (on) or deselects the keys of mask shown at sequence frame f, or (box) within [f, f1].
void set_sel(unsigned mask, double f, bool on, double f1 = NAN) {
    each_shown(mask, [&](FcCurve *c, int k, double at, double) {
        if (std::isnan(f1) ? fabs(at - f) < 1e-6 : at >= f - 1e-9 && at <= f1 + 1e-9) c->k[k].sel = on;
    });
}

bool any_selected() {
    for (int i = 0; i <= FC_SHOT_CH; i++) {
        const FcCurve *c = curve_of(i);
        for (int k = 0; k < c->n; k++)
            if (c->k[k].sel) return true;
    }
    return false;
}

std::vector<Row> build_rows() {
    std::vector<Row> rows;
    unsigned shot_all = (1u << FC_SHOT_CH) - 1;
    rows.push_back({"Summary", shot_all | FC_CH_TIME, ROW_KEYS, -1, false});
    rows.push_back({"Cuts", 0, ROW_CUTS, -1, false});   // always: Ctrl+B adds the first clip after the last is gone
    for (int g = 0; g < k_ngroups; g++) {
        unsigned m = 0;
        for (int c = 0; c < k_groups[g].nch; c++) m |= FC_CH_MASK(k_groups[g].ch0 + c);
        rows.push_back({k_groups[g].name, m, ROW_KEYS, g, false});
        if (T.expanded[g] && expands(g))
            for (int c = 0; c < k_groups[g].nch; c++)
                rows.push_back({k_ch_name[k_groups[g].ch0 + c], FC_CH_MASK(k_groups[g].ch0 + c), ROW_KEYS, g, true});
    }
    rows.push_back({"Time of day", FC_CH_TIME, ROW_KEYS, -1, false});
    rows.push_back({"Markers", 0, ROW_MARKERS, -1, false});
    return rows;
}

// The header's controls wrap to another line when the next would not fit (no fixed pixel widths).
bool g_first;
void next(float w) {
    if (g_first) { g_first = false; return; }
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < w) ImGui::NewLine();
}
float bw(const char *l) { return ImGui::CalcTextSize(l, nullptr, true).x + 2 * ImGui::GetStyle().FramePadding.x; }
float cw(const char *l) { return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(l).x; }
bool button(const char *l) { next(bw(l)); return ImGui::Button(l); }
bool check(const char *l, bool *v) { next(cw(l)); return ImGui::Checkbox(l, v); }

void header(float) {
    FcPlayer *pl = fc_player();
    FcSeq *s = &fc_doc()->seq;
    g_first = true;
    if (button("|<")) fc_player_goto(s->start);
    if (button("<K")) fc_player_jump_key(-1);
    if (button(pl->playing ? "Pause##play" : "Play##play")) pl->playing = !pl->playing, pl->dir = 1;
    if (button("K>")) fc_player_jump_key(+1);
    if (button(">|")) fc_player_goto(s->end - 1);
    if (button("Record##capture")) freecam_ui_capture(nullptr);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Smooth capture: plays the range once at a fixed step of 1/fps, one frame per game frame,\n"
                          "saving each as a PNG (FREECAM_CAPTURE_DIR). The panels hide; F4 or Esc stops it.");
    bool b = pl->autokey;
    if (check("Auto-key", &b)) pl->autokey = b;
    b = pl->lock_view;
    if (check("Lock to view", &b)) pl->lock_view = b;
    b = pl->loop;
    if (check("Loop", &b)) pl->loop = b;
    b = pl->edit_shot;   // the selected shot on its own frames, without the cuts
    if (check("Shot only", &b)) pl->edit_shot = b;
    if (check("Graph (Tab)", &T.graph)) T.mode = MODE_NONE, freecam_graph_cancel();
    if (T.graph) check("Normalise", freecam_graph_normalise());
    int f = (int)lround(pl->frame);
    float fw = ImGui::CalcTextSize("frame 000000").x + 2 * ImGui::GetStyle().FramePadding.x;
    next(fw);
    ImGui::SetNextItemWidth(fw);
    if (ImGui::DragInt("##frame", &f, 0.2f, s->start, s->end - 1, "frame %d")) fc_player_goto(f);
    // the range applies when the drag or typing ends: one undo step, and cuts the range passes over on the way are
    // trimmed only by where it ends up
    static int range[2];
    static bool ranging = false;
    if (!ranging) range[0] = s->start, range[1] = s->end;
    float rw = 2 * (ImGui::CalcTextSize("000000").x + 2 * ImGui::GetStyle().FramePadding.x);
    next(rw);
    ImGui::SetNextItemWidth(rw);
    ImGui::DragInt2("##range", range, 0.5f, -100000, 100000, "%d");
    ranging = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && range[1] > range[0] && (range[0] != s->start || range[1] != s->end)) {
        fc_doc_edit_begin();
        fc_seq_set_range(&fc_doc()->seq, range[0], range[1]);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Start and end frame");
    static const int rates[] = {24, 30, 60};
    int ri = s->fps == 24 ? 0 : s->fps == 60 ? 2 : 1;
    float cmw = ImGui::CalcTextSize("00").x + ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x;
    next(cmw + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("fps").x);
    ImGui::SetNextItemWidth(cmw);
    if (ImGui::Combo("fps", &ri, "24\0" "30\0" "60\0") && rates[ri] != s->fps) {
        fc_doc_edit_begin();
        fc_doc()->seq.fps = rates[ri];
    }
}

// The ruler's step: ticks at least min_px apart (its widest number and some air, so the numbers never run together)
}  // namespace

// The ruler's step in frames, at least min_px apart: a whole fraction of a second (the frame rate's divisors) or whole
// seconds (1, 2, 5, 10, 15, 30 s, minutes), so the lines fall on seconds at any frame rate.
double freecam_frame_step(double px_per_frame, double min_px, int fps) {
    if (fps < 1) fps = 30;
    for (int d = 1; d < fps; d++)
        if (fps % d == 0 && d * px_per_frame >= min_px) return d;
    static const int secs[] = {1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600};
    for (int sec : secs)
        if ((double)sec * fps * px_per_frame >= min_px) return (double)sec * fps;
    return 7200.0 * fps;
}

namespace {

}  // namespace

bool *freecam_timeline_graph(void) { return &T.graph; }
int freecam_timeline_sel_cut(void) { return T.sel_cut; }
void freecam_timeline_select_cut(int c) { T.sel_cut = c, T.ncuts_seen = fc_doc()->seq.ncuts; }

// A transform or a clip drag under way in either view: the sequencer's global keys wait (freecam.c), and hiding the
// panels ends it (a clip drag keeps what it did, one undo step; G and S are dropped)
extern "C" int freecam_ui_busy(void) {
    return T.mode == MODE_GRAB || T.mode == MODE_SCALE || T.mode == MODE_CUT_MOVE || T.mode == MODE_CUT_LEFT ||
           T.mode == MODE_CUT_RIGHT || freecam_graph_busy() || freecam_ui_key_frame_live();
}
extern "C" void freecam_timeline_cancel(void) {
    T.mode = MODE_NONE;
    freecam_graph_cancel();
}

double freecam_timeline_scrub(double raw, double ppf) {
    const FcSeq *s = &fc_doc()->seq;
    double at = fc_player()->frame, to = round(raw);
    if (ctrl() || to == at || ppf <= 0) return to;
    bool sticky = at == s->start || at == s->end - 1;
    for (int c = 0; c < s->ncuts && !sticky; c++) sticky = at == s->cuts[c].start || at == s->cuts[c].end - 1;
    for (int i = 0; i < s->nmarkers && !sticky; i++) sticky = at == s->markers[i].frame;
    if (!sticky)
        each_shown((1u << (FC_SHOT_CH + 1)) - 1, [&](FcCurve *, int, double f, double) { sticky = sticky || fabs(f - at) < 1e-6; });
    // half a frame (where rounding leaves it anyway) plus the resistance, in window pixels whatever the UI scale
    float win = std::max(ImGui::GetIO().DisplaySize.y, 720.0f) / 1080.0f;
    return sticky && fabs(raw - at) * ppf < 0.5 * ppf + 10 * win ? at : to;
}

static std::vector<ImRect> g_cut_rects;   // the clips as drawn last frame (freecam_timeline_cut_rect)
bool freecam_timeline_cut_rect(int i, ImVec2 *min, ImVec2 *max) {
    if (i < 0 || i >= (int)g_cut_rects.size()) return false;
    *min = g_cut_rects[i].Min, *max = g_cut_rects[i].Max;
    return true;
}

extern "C" void freecam_timeline_layout(int w, int h, float sc, float right_reserve, float height) {
    FcSeq *s = &fc_doc()->seq;
    FcPlayer *pl = fc_player();
    if (!T.fitted) T.v0 = s->start, T.v1 = s->end, T.fitted = true;
    // clips added or removed since the panels last chose one (undo, a deleted shot): the index may name another clip
    if (s->ncuts != T.ncuts_seen) T.sel_cut = -1, T.ncuts_seen = s->ncuts;
    float th = height, pad = 8 * sc;
    ImGui::SetNextWindowPos(ImVec2(pad, h - th - pad), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w - right_reserve - pad, th), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.85f);
    if (!ImGui::Begin("Timeline", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                               ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }
    // Tab over the timeline switches between the dope sheet and the Graph Editor (spec section 9)
    bool tab = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ikb_foreground() && !freecam_ui_wants_keyboard() &&
               ikb_down(KEY_TAB);
    if (tab && !T.tab_was) T.graph = !T.graph, T.mode = MODE_NONE, freecam_graph_cancel();
    T.tab_was = tab;
    header(sc);
    if (T.graph) {
        ImVec2 ga = ImGui::GetCursorScreenPos(), gav = ImGui::GetContentRegionAvail();
        freecam_graph_view(ga, ImVec2(ga.x + gav.x, ga.y + gav.y), sc, &T.v0, &T.v1);
        ImGui::End();
        return;
    }
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 a = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    float ruler_h = ImGui::GetFrameHeight(), row_h = ImGui::GetFrameHeight() * 0.85f;
    float sb = ImGui::GetStyle().ScrollbarSize;   // the scrollbars: along the bottom and down the right
    float name_w = ImGui::CalcTextSize("Depth of field").x + 2.5f * ImGui::GetFontSize();
    ImVec2 b(a.x + avail.x - sb, a.y + avail.y - sb);   // the rows area, without the scrollbars
    float x0 = a.x + name_w, x1 = b.x;
    ImGui::InvisibleButton("##area", ImVec2(b.x - a.x, b.y - a.y), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                                ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    keys_frame(hovered || T.mode != MODE_NONE);
    if (T.v1 - T.v0 < 4) T.v1 = T.v0 + 4;
    double ppf = (x1 - x0) / (T.v1 - T.v0);   // pixels per frame
    auto fx = [&](double f) { return (float)(x0 + (f - T.v0) * ppf); };
    auto xf = [&](float x) { return T.v0 + (x - x0) / ppf; };
    ImVec2 m = io.MousePos;

    // ---- view: Home fits, Ctrl+wheel zooms around the mouse, the wheel and a middle-drag pan
    if (hovered && pressed(KEY_HOME)) T.v0 = s->start, T.v1 = s->end;
    bool wheel_rows = false;   // the plain wheel scrolls the rows (applied once the rows are known)
    if (hovered && io.MouseWheel != 0) {
        if (ctrl()) {
            double at = xf(m.x), k = pow(0.85, io.MouseWheel);
            T.v0 = at + (T.v0 - at) * k, T.v1 = at + (T.v1 - at) * k;
        } else if (shift()) {
            double d = (T.v1 - T.v0) * 0.1 * io.MouseWheel;
            T.v0 -= d, T.v1 -= d;
        } else {
            wheel_rows = true;
        }
    }
    if (hovered && T.mode == MODE_NONE && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
        T.mode = MODE_PAN, T.m0 = m, T.pan_v0 = T.v0;
    if (T.mode == MODE_PAN) {
        double len = T.v1 - T.v0;
        T.v0 = T.pan_v0 - (m.x - T.m0.x) / ppf, T.v1 = T.v0 + len;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) T.mode = MODE_NONE;
    }

    // ---- rows and their layout
    std::vector<Row> rows = build_rows();
    float ry0 = a.y + ruler_h;
    float max_scroll = std::max(0.0f, rows.size() * row_h - (b.y - ry0));
    if (wheel_rows) T.scroll -= io.MouseWheel * row_h * 2;
    T.scroll = std::min(std::max(T.scroll, 0.0f), max_scroll);
    auto row_y = [&](int i) { return ry0 + i * row_h - T.scroll; };
    int hit_row = -1;
    if (m.y >= ry0) hit_row = (int)((m.y - ry0 + T.scroll) / row_h);
    if (hit_row >= (int)rows.size()) hit_row = -1;

    // ---- the pending transform of the selection (grab / scale), for the preview and on confirm
    double grab_df = T.mode == MODE_GRAB ? round((m.x - T.m0.x) / ppf) : 0;
    double pivot = pl->frame;
    double scale = 1;
    if (T.mode == MODE_SCALE) {
        // the mouse's distance from the playhead against the distance it started at, as in Blender; a start close to
        // the playhead counts as at least k_min_px away, and the factor stays within 0.05..20 (never mirrored)
        const double k_min_px = 60 * sc;
        double d0 = T.m0.x - fx(pivot), d1 = m.x - fx(pivot);
        if (fabs(d0) < k_min_px) d0 = d0 < 0 ? -k_min_px : k_min_px;
        scale = std::min(20.0, std::max(0.05, d1 / d0));
    }
    // where a selected key shown at sequence frame f (shot frame f - shift) lands: G moves it, S scales its shot frame
    // around the playhead's
    double psf;
    fc_player_target(&psf);
    auto moved = [&](double f, double shift) {
        if (T.mode == MODE_GRAB) return f + grab_df;
        if (T.mode != MODE_SCALE) return f;
        if (std::isnan(shift)) return round(pivot + (f - pivot) * scale);   // the time of day: around the playhead itself
        return shift + round(psf + (f - shift - psf) * scale);
    };

    // ---- input
    bool in_ruler = m.y >= a.y && m.y < ry0 && m.x >= x0;
    bool in_keys = hit_row >= 0 && m.x >= x0 && m.x <= x1;
    float edge = std::max(5 * sc, 7 * std::max(io.DisplaySize.y, 720.0f) / 1080.0f);   // a clip's edge trims it
    if (T.mode == MODE_NONE && hovered && in_keys && rows[hit_row].kind == ROW_CUTS)
        for (int c = 0; c < s->ncuts; c++)
            if (fabsf(m.x - fx(s->cuts[c].start)) <= edge || fabsf(m.x - fx(s->cuts[c].end)) <= edge)
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (T.mode == MODE_CUT_LEFT || T.mode == MODE_CUT_RIGHT) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (T.mode == MODE_NONE && hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (in_ruler) {
                T.mode = MODE_SCRUB;
            } else if (in_keys && rows[hit_row].kind == ROW_KEYS) {
                const Row &r = rows[hit_row];
                const Diamond *hit = nullptr;
                auto ds = diamonds(r.mask);
                // at least a few window pixels away, whatever the UI scale (small text keeps keys easy to hit)
                float best = std::max(8 * sc, 13 * std::max(io.DisplaySize.y, 720.0f) / 1080.0f);
                for (auto &d : ds)
                    if (fabs(fx(d.f) - m.x) < best) best = fabs(fx(d.f) - m.x), hit = &d;
                T.sel_cut = -1;   // keys, not a clip, are what Delete removes now
                if (hit) {
                    if (shift()) set_sel(r.mask, hit->f, !hit->sel);
                    else if (!hit->sel) fc_edit_select_all(0), set_sel(r.mask, hit->f, true);
                    T.mode = MODE_PRESS, T.m0 = m;   // a drag from here moves the selection
                } else {
                    if (!shift()) fc_edit_select_all(0);
                    T.mode = MODE_BOX, T.m0 = m;
                }
            } else if (in_keys && rows[hit_row].kind == ROW_CUTS) {
                // a clip: selected, its shot the edited one (the playhead goes into it); a drag moves it, or trims it
                // from an edge
                T.sel_cut = -1;
                for (int c = 0; c < s->ncuts; c++) {
                    float cx0 = fx(s->cuts[c].start), cx1 = fx(s->cuts[c].end);
                    if (m.x < cx0 - edge || m.x > cx1 + edge) continue;
                    T.sel_cut = c, T.cut0 = s->cuts[c], T.cut_began = false, T.m0 = m;
                    T.mode = fabsf(m.x - cx0) <= edge ? MODE_CUT_LEFT : fabsf(m.x - cx1) <= edge ? MODE_CUT_RIGHT : MODE_CUT_MOVE;
                    pl->edit_shot = 0;
                    if (s->cuts[c].shot >= 0 && s->cuts[c].shot < s->nshots) pl->sel_shot = s->cuts[c].shot;
                    if (pl->frame < s->cuts[c].start || pl->frame >= s->cuts[c].end)
                        fc_player_goto(std::min(std::max(round(xf(m.x)), (double)s->cuts[c].start), s->cuts[c].end - 1.0));
                    break;
                }
            } else if (hit_row >= 0 && m.x < x0 && rows[hit_row].group >= 0 && !rows[hit_row].child) {
                bool &e = T.expanded[rows[hit_row].group];
                e = !e;
            } else if (in_keys && rows[hit_row].kind == ROW_MARKERS) {
                for (int i = 0; i < s->nmarkers; i++)
                    if (fabs(fx(s->markers[i].frame) - m.x) < 8 * sc) fc_player_goto(s->markers[i].frame);
            }
        }
        if (pressed(KEY_G) && any_selected()) T.mode = MODE_GRAB, T.m0 = m, T.mode_by_drag = false;
        if (pressed(KEY_S) && !ctrl() && any_selected()) T.mode = MODE_SCALE, T.m0 = m, T.mode_by_drag = false;
        if (pressed(KEY_D) && shift() && any_selected()) {
            fc_edit_duplicate();   // the copies land a frame later and become the selection: grab them
            T.mode = MODE_GRAB, T.m0 = ImVec2(m.x - (float)ppf, m.y), T.mode_by_drag = false;
        }
        if ((pressed(KEY_X) || pressed(KEY_DELETE)) && !ctrl()) {
            if (T.sel_cut >= 0 && T.sel_cut < s->ncuts) {   // the selected clip
                fc_doc_edit_begin();
                fc_seq_delete_cut(&fc_doc()->seq, T.sel_cut);
                freecam_timeline_select_cut(-1);
            } else {
                fc_edit_delete();
            }
        }
        if (pressed(KEY_B) && ctrl()) {   // a cut for the selected shot at the playhead (fc_seq_blade)
            int f = (int)floor(pl->frame);
            if (pl->sel_shot >= 0 && pl->sel_shot < s->nshots && f >= s->start && f < s->end) {
                fc_doc_edit_begin();
                freecam_timeline_select_cut(fc_seq_blade(&fc_doc()->seq, f, pl->sel_shot));
                pl->edit_shot = 0;
            }
        }
        if (pressed(KEY_A) && !ctrl()) fc_edit_select_all(!alt()), T.sel_cut = -1;   // keys, not a clip, now
        if (pressed(KEY_C) && ctrl()) fc_edit_copy();
        if (pressed(KEY_V) && ctrl()) {
            double sf;
            fc_player_target(&sf);
            fc_edit_paste(round(sf));
        }
        if (pressed(KEY_M) && !ctrl()) {
            char name[32];
            int fr = (int)lround(pl->frame);
            snprintf(name, sizeof name, "F%d", fr);
            fc_doc_edit_begin();
            fc_seq_add_marker(&fc_doc()->seq, fr, name);
        }
    }
    switch (T.mode) {
    case MODE_SCRUB:
        fc_player_goto(freecam_timeline_scrub(xf(m.x), ppf));
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) T.mode = MODE_NONE;
        break;
    case MODE_PRESS:
        if (fabs(m.x - T.m0.x) > 4 * sc) T.mode = MODE_GRAB, T.mode_by_drag = true;
        else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) T.mode = MODE_NONE;
        break;
    case MODE_GRAB:
    case MODE_SCALE: {
        bool confirm = T.mode_by_drag ? !ImGui::IsMouseDown(ImGuiMouseButton_Left)
                                      : ImGui::IsMouseClicked(ImGuiMouseButton_Left) || pressed(KEY_ENTER);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            T.mode = MODE_NONE;   // cancelled: nothing changes
        } else if (confirm) {
            if (T.mode == MODE_GRAB && grab_df != 0) fc_edit_move(grab_df);
            if (T.mode == MODE_SCALE && scale != 1) {
                double sf;
                fc_player_target(&sf);
                fc_edit_scale(scale, sf);   // the pivot as a shot frame: the playhead
            }
            T.mode = MODE_NONE;
        }
        break;
    }
    case MODE_CUT_MOVE:
    case MODE_CUT_LEFT:
    case MODE_CUT_RIGHT: {   // live: the clip as it began, then moved or trimmed by whole frames; one undo step
        int df = (int)lround((m.x - T.m0.x) / ppf);
        if (T.sel_cut >= 0 && T.sel_cut < s->ncuts && (df || T.cut_began)) {
            if (!T.cut_began) fc_doc_edit_begin(), T.cut_began = true;
            FcSeq *ds = &fc_doc()->seq;
            ds->cuts[T.sel_cut] = T.cut0;
            if (T.mode == MODE_CUT_MOVE) fc_seq_cut_move(ds, T.sel_cut, df);
            else if (T.mode == MODE_CUT_LEFT) fc_seq_cut_trim(ds, T.sel_cut, 0, T.cut0.start + df);
            else fc_seq_cut_trim(ds, T.sel_cut, 1, T.cut0.end + df);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) T.mode = MODE_NONE;
        break;
    }
    case MODE_BOX:
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            float ya = std::min(T.m0.y, m.y), yb = std::max(T.m0.y, m.y);
            unsigned mask = 0;
            for (size_t i = 0; i < rows.size(); i++)
                if (rows[i].kind == ROW_KEYS && row_y((int)i) + row_h > ya && row_y((int)i) < yb) mask |= rows[i].mask;
            if (mask) set_sel(mask, xf(std::min(T.m0.x, m.x)), true, xf(std::max(T.m0.x, m.x)));
            T.mode = MODE_NONE;
        }
        break;
    }

    // ---- drawing
    ImU32 c_bg = IM_COL32(30, 32, 38, 220), c_alt = IM_COL32(38, 40, 48, 220), c_text = ImGui::GetColorU32(ImGuiCol_Text);
    ImU32 c_dim = ImGui::GetColorU32(ImGuiCol_TextDisabled), c_sel = IM_COL32(255, 160, 40, 255);
    ImU32 c_key = IM_COL32(235, 235, 235, 255), c_head = IM_COL32(80, 140, 255, 255), c_range = IM_COL32(0, 0, 0, 90);
    dl->PushClipRect(a, b, true);
    dl->AddRectFilled(a, b, c_bg);
    dl->PushClipRect(ImVec2(a.x, ry0), b, true);   // the rows scroll under the ruler
    for (size_t i = 0; i < rows.size(); i++) {
        float y = row_y((int)i);
        if (i % 2) dl->AddRectFilled(ImVec2(a.x, y), ImVec2(b.x, y + row_h), c_alt);
        const Row &r = rows[i];
        float tx = a.x + 6 * sc + (r.child ? 18 * sc : 0);
        if (r.group >= 0 && !r.child && expands(r.group))
            dl->AddText(ImVec2(a.x + 4 * sc, y + 1), c_dim, T.expanded[r.group] ? "v" : ">"), tx += 14 * sc;
        dl->AddText(ImVec2(tx, y + (row_h - ImGui::GetFontSize()) / 2), r.child ? c_dim : c_text, r.name);
    }
    dl->PopClipRect();
    dl->PushClipRect(ImVec2(x0, a.y), b, true);   // keys, cuts and markers stay right of the names
    // outside the sequence's range
    dl->AddRectFilled(ImVec2(x0, ry0), ImVec2(std::max(x0, fx(s->start)), b.y), c_range);
    dl->AddRectFilled(ImVec2(std::min(x1, fx(s->end)), ry0), ImVec2(x1, b.y), c_range);
    // ruler
    char widest[16];
    snprintf(widest, sizeof widest, "%.0f", std::max(fabs(T.v0), fabs(T.v1)) + 1);
    double step = freecam_frame_step(ppf, ImGui::CalcTextSize(widest).x + 3 * sc + ImGui::GetFontSize(), s->fps);
    for (double f = ceil(T.v0 / step) * step; f <= T.v1; f += step) {
        float x = fx(f);
        char lab[16];
        snprintf(lab, sizeof lab, "%.0f", f);
        bool second = fmod(f, s->fps) == 0;   // whole seconds a little brighter than the lines between
        dl->AddLine(ImVec2(x, a.y + ruler_h * 0.6f), ImVec2(x, b.y), IM_COL32(255, 255, 255, second ? 40 : 20));
        dl->AddText(ImVec2(x + 3 * sc, a.y), c_dim, lab);
    }
    // the cuts track: one block per clip in its shot's colour, labelled with its name; the selected one outlined, the
    // edited shot's brighter (dim in Shot only)
    dl->PushClipRect(ImVec2(x0, ry0), b, true);
    for (size_t i = 0; i < rows.size(); i++) {
        float y = row_y((int)i);
        if (rows[i].kind == ROW_CUTS) {
            g_cut_rects.clear();
            for (int c = 0; c < s->ncuts; c++) {
                const FcCut &cut = s->cuts[c];
                ImU32 col = ImGui::ColorConvertFloat4ToU32(ImColor::HSV((cut.shot * 0.17f) - floorf(cut.shot * 0.17f), 0.5f, 0.7f));
                ImVec2 p0(fx(cut.start), y + 2), p1(fx(cut.end) - 1, y + row_h - 2);
                g_cut_rects.push_back(ImRect(p0, p1));
                if (pl->edit_shot) col = (col & 0x00FFFFFF) | 0x60000000;
                dl->AddRectFilled(p0, p1, col, 3 * sc);
                if (c == T.sel_cut) dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 255), 3 * sc, 0, 2 * sc);
                else if (cut.shot == pl->sel_shot && !pl->edit_shot) dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 90), 3 * sc);
                if (cut.shot >= 0 && cut.shot < s->nshots) {   // its name (else its shot's) within its own block
                    dl->PushClipRect(p0, p1, true);
                    dl->AddText(ImVec2(p0.x + 4 * sc, y + (row_h - ImGui::GetFontSize()) / 2), IM_COL32(0, 0, 0, 255),
                                cut.name[0] ? cut.name : s->shots[cut.shot].name);
                    dl->PopClipRect();
                }
            }
        } else if (rows[i].kind == ROW_MARKERS) {
            for (int k = 0; k < s->nmarkers; k++) {
                float x = fx(s->markers[k].frame);
                dl->AddTriangleFilled(ImVec2(x, y + row_h - 2), ImVec2(x - 5 * sc, y + 3), ImVec2(x + 5 * sc, y + 3), c_text);
                dl->AddText(ImVec2(x + 7 * sc, y + (row_h - ImGui::GetFontSize()) / 2), c_dim, s->markers[k].name);
            }
        } else {
            float r = row_h * 0.3f, cy = y + row_h / 2;
            bool moving = T.mode == MODE_GRAB || T.mode == MODE_SCALE;
            for (auto &d : diamonds(rows[i].mask)) {
                if (moving && d.sel) {   // where it was, faint, while the move is pending
                    float gx = fx(d.f);
                    ImVec2 gp[4] = {ImVec2(gx, cy - r), ImVec2(gx + r, cy), ImVec2(gx, cy + r), ImVec2(gx - r, cy)};
                    dl->AddPolyline(gp, 4, IM_COL32(255, 160, 40, 110), ImDrawFlags_Closed, 1.0f);
                }
                float x = fx(d.sel ? moved(d.f, d.shift) : d.f);
                ImVec2 pt[4] = {ImVec2(x, cy - r), ImVec2(x + r, cy), ImVec2(x, cy + r), ImVec2(x - r, cy)};
                dl->AddConvexPolyFilled(pt, 4, d.sel ? c_sel : c_key);
                dl->AddPolyline(pt, 4, IM_COL32(0, 0, 0, 200), ImDrawFlags_Closed, 1.0f);
            }
        }
    }
    dl->PopClipRect();
    // the box being dragged
    if (T.mode == MODE_BOX) {
        dl->AddRectFilled(T.m0, m, IM_COL32(255, 255, 255, 25));
        dl->AddRect(T.m0, m, IM_COL32(255, 255, 255, 120));
    }
    // the playhead
    float px = fx(pl->frame);
    dl->AddLine(ImVec2(px, a.y), ImVec2(px, b.y), c_head, 2 * sc);
    char lab[24];
    snprintf(lab, sizeof lab, "%.0f", pl->frame);
    ImVec2 ls = ImGui::CalcTextSize(lab);
    dl->AddRectFilled(ImVec2(px - ls.x / 2 - 4 * sc, a.y), ImVec2(px + ls.x / 2 + 4 * sc, a.y + ruler_h * 0.9f), c_head, 3 * sc);
    dl->AddText(ImVec2(px - ls.x / 2, a.y + 1), IM_COL32(255, 255, 255, 255), lab);
    dl->PopClipRect();
    if (T.mode == MODE_SCALE) {   // the pivot
        float x = fx(pivot);
        for (float y = ry0; y < b.y; y += 8 * sc) dl->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + 4 * sc, b.y)), c_sel, 2 * sc);
    }
    bool cut_mode = (T.mode == MODE_CUT_MOVE || T.mode == MODE_CUT_LEFT || T.mode == MODE_CUT_RIGHT) && T.sel_cut >= 0 &&
                    T.sel_cut < s->ncuts;
    if (T.mode == MODE_GRAB || T.mode == MODE_SCALE || cut_mode) {   // what is pending, in the corner of the names column
        char tip[128];
        const FcCut &cc = s->cuts[cut_mode ? T.sel_cut : 0];
        if (T.mode == MODE_GRAB) snprintf(tip, sizeof tip, "Move %+.0f frames", grab_df);
        else if (T.mode == MODE_SCALE) snprintf(tip, sizeof tip, "Scale x%.2f around frame %.0f", scale, pivot);
        else if (T.mode == MODE_CUT_MOVE)
            snprintf(tip, sizeof tip, "Move clip %+d frames: %d to %d", cc.start - T.cut0.start, cc.start, cc.end - 1);
        else
            snprintf(tip, sizeof tip, "Trim %s %+d: %d to %d, %d frames", T.mode == MODE_CUT_LEFT ? "start" : "end",
                     T.mode == MODE_CUT_LEFT ? cc.start - T.cut0.start : cc.end - T.cut0.end, cc.start, cc.end - 1,
                     cc.end - cc.start);
        ImVec2 ts = ImGui::CalcTextSize(tip);
        ImVec2 tp(x0 + 6 * sc, ry0 + 4 * sc);
        dl->AddRectFilled(ImVec2(tp.x - 4 * sc, tp.y - 2 * sc), ImVec2(tp.x + ts.x + 4 * sc, tp.y + ts.y + 2 * sc),
                          IM_COL32(0, 0, 0, 200), 3 * sc);
        dl->AddText(tp, c_sel, tip);
        const char *how = cut_mode ? "release applies" : "click or Enter applies, right-click cancels";
        dl->AddText(ImVec2(tp.x, tp.y + ts.y + 4 * sc), c_dim, how);
    }
    dl->PopClipRect();
    // the scrollbars: time over the sequence's range and the view, rows over all of them
    {
        double lo = std::min<double>(s->start, T.v0), hi = std::max<double>(s->end, T.v1), len = T.v1 - T.v0;
        ImS64 hs = (ImS64)lround((T.v0 - lo) * 100);
        ImRect hbb(ImVec2(x0, b.y), ImVec2(b.x, b.y + sb));
        if (ImGui::ScrollbarEx(hbb, ImGui::GetID("##tl_h"), ImGuiAxis_X, &hs, (ImS64)lround(len * 100),
                               (ImS64)lround((hi - lo) * 100), ImDrawFlags_RoundCornersAll))
            T.v0 = lo + hs / 100.0, T.v1 = T.v0 + len;
        ImS64 vs = (ImS64)lround(T.scroll);
        ImRect vbb(ImVec2(b.x, ry0), ImVec2(b.x + sb, b.y));
        if (ImGui::ScrollbarEx(vbb, ImGui::GetID("##tl_v"), ImGuiAxis_Y, &vs, (ImS64)lround(b.y - ry0),
                               (ImS64)lround(std::max<float>(rows.size() * row_h, b.y - ry0)), ImDrawFlags_RoundCornersAll))
            T.scroll = (float)vs;
    }
    ImGui::End();
}
