// The freecam's Graph Editor (freecam_graph.h; spec section 5 "Graph Editor"), after Blender's: the curves of the shot
// under the playhead (and the sequence's time of day) over the sequence's frames, each channel in its own colour, with
// a list of the animated channels on the left whose names toggle their curve (Ctrl+click: that curve alone, again: all).
//
// Over the graph: click selects a key or a shown handle (Shift adds or removes), dragging moves what was clicked, dragging
// empty space box-selects keys. A key's handles show while it or one of them is selected. G grabs the selected keys (or,
// with none, the selected handles), S scales the handles of the selected keys and the selected handles about their keys
// (exaggerating or relaxing the curve); while either runs, X or Y keeps it to time or value and typed digits give an
// exact amount ('-' negates, Backspace edits; with Y the value, else frames; S a factor); the edit shows live until a
// click or Enter applies it and a right-click cancels. Shift+D duplicates and grabs; X or Delete deletes; A selects all,
// Alt+A none; Ctrl+C / Ctrl+V copy and paste at the playhead; V picks the handle type and T the interpolation and
// easing of the selected keys; Home frames all. The wheel zooms both axes around the mouse, Ctrl+wheel time only,
// Ctrl+Shift+wheel value only, Shift+wheel pans time; a middle-drag pans, Ctrl+middle-drag zooms each axis (sideways
// time, up and down value); the ruler scrubs. Keys and handles keep a minimum size on screen whatever the UI scale.
//
// Rotation is stored as a quaternion (four curves); the graph shows the yaw and pitch derived from it, yaw unwrapped so
// it never jumps by 360. Their keys move in time only: value changes to rotation are made by flying and keying again.
// Normalise draws each curve scaled to -1..1 so position and lens read together; values still move in their own units
// when the selection lies on one channel. Edits are undo steps (fc_edit.c, fc_doc.h). Present thread.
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

enum { CH_YAW = 100, CH_PITCH = 101 };   // derived from the rotation's quaternion curves

struct Chan { const char *name; int ch; ImU32 col; };
const Chan k_chan[] = {
    {"Location X", FC_LOC_X, IM_COL32(235, 85, 85, 255)},   {"Location Y", FC_LOC_Y, IM_COL32(120, 210, 90, 255)},
    {"Location Z", FC_LOC_Z, IM_COL32(90, 150, 255, 255)},  {"Yaw", CH_YAW, IM_COL32(240, 170, 60, 255)},
    {"Pitch", CH_PITCH, IM_COL32(200, 120, 230, 255)},      {"Roll", FC_ROLL, IM_COL32(90, 215, 215, 255)},
    {"Lens (FOV)", FC_FOV, IM_COL32(240, 220, 90, 255)},     {"Focus", FC_FOCUS, IM_COL32(170, 200, 140, 255)},
    {"DoF strength", FC_DOF, IM_COL32(210, 150, 150, 255)}, {"Damping", FC_DAMP, IM_COL32(190, 190, 190, 255)},
    {"Point X", FC_PT_X, IM_COL32(235, 140, 140, 255)},      {"Point Y", FC_PT_Y, IM_COL32(150, 215, 130, 255)},
    {"Point Z", FC_PT_Z, IM_COL32(130, 170, 255, 255)},     {"Time of day", FC_SHOT_CH, IM_COL32(150, 170, 255, 255)},
};
const int k_nchan = (int)(sizeof k_chan / sizeof k_chan[0]);

enum { MODE_NONE, MODE_PRESS, MODE_GRAB, MODE_SCALE, MODE_BOX, MODE_SCRUB, MODE_PAN, MODE_ZOOM };
enum { OP_KEYS, OP_HANDLES };   // what G moves
struct Norm { double mid = 0, half = 1; };   // Normalise: value = mid + shown * half

struct State {
    double y0 = -1, y1 = 1;     // the visible values (display units: normalised or the channel's own)
    bool fitted = false, normalise = true;   // on at first: positions in the thousands flatten the lens next to them
    float list_scroll = 0;      // the channel list scrolled up, pixels
    bool hidden[k_nchan] = {};
    int mode = MODE_NONE;
    bool by_drag = false;
    ImVec2 m0;
    double pan_v0 = 0, pan_y0 = 0, zoom_v[2] = {}, zoom_y[2] = {};
    bool press_handle = false;  // the press was on a handle: a drag moves handles
    int op = OP_KEYS, axis = 0;  // the live edit's subject; its axis: 0 both, 1 time (X), 2 value (Y)
    char num[24] = {};          // the amount typed during it
    ImVec2 pivot;               // S's pivot on screen
    std::vector<Norm> norms;    // the Normalise scale as the live edit began
} G;

uint8_t g_was[KEY_COUNT], g_now[KEY_COUNT];
void keys_frame(bool over) {
    memcpy(g_was, g_now, sizeof g_was);
    static const int watched[] = {KEY_G, KEY_S, KEY_D, KEY_X, KEY_Y, KEY_DELETE, KEY_A, KEY_C, KEY_V, KEY_T, KEY_HOME,
                                  KEY_ENTER, KEY_BACKSPACE, KEY_MINUS, KEY_NUM_SUB, KEY_PERIOD, KEY_NUM_DECIMAL};
    memset(g_now, 0, sizeof g_now);
    if (!over || !ikb_foreground() || freecam_ui_wants_keyboard()) return;
    for (int k : watched) g_now[k] = (uint8_t)ikb_down(k);
    for (int d = 0; d < 10; d++)   // typed amounts
        g_now[KEY_0 + d] = (uint8_t)ikb_down(KEY_0 + d), g_now[KEY_NUM0 + d] = (uint8_t)ikb_down(KEY_NUM0 + d);
}
bool pressed(int k) { return g_now[k] && !g_was[k]; }
bool ctrl() { return ikb_down(KEY_LCTRL) || ikb_down(KEY_RCTRL); }
bool shift() { return ikb_down(KEY_LSHIFT) || ikb_down(KEY_RSHIFT); }
bool alt() { return ikb_down(KEY_LALT); }

// The curve behind a channel: a shot channel, the time curve, or (derived channels) the quaternion's W curve, whose keys
// stand for the rotation keys.
FcCurve *curve_of(int ch) {
    double sf;
    FcShot *sh = fc_player_target(&sf);
    if (ch == FC_SHOT_CH) return &fc_doc()->seq.time;
    return &sh->ch[ch == CH_YAW || ch == CH_PITCH ? FC_ROT_W : ch];
}
bool derived(int ch) { return ch == CH_YAW || ch == CH_PITCH; }
double shot_shift() {   // shot frame + shift = frame on the sequence's timeline
    double sf;
    fc_player_target(&sf);
    return fc_player()->frame - sf;
}
double shift_of(int ch) { return ch == FC_SHOT_CH ? 0 : shot_shift(); }

// A channel's value at a sequence frame (derived yaw and pitch from the normalised quaternion, in degrees).
double value_at(int ch, double f) {
    if (!derived(ch)) return fc_curve_eval(curve_of(ch), f - shift_of(ch));
    double sf;
    FcShot *sh = fc_player_target(&sf);
    double t = f - shot_shift(), q[4];
    for (int i = 0; i < 4; i++) q[i] = fc_curve_eval(&sh->ch[FC_ROT_W + i], t);
    double n = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (n < 1e-12) return 0;
    for (double &x : q) x /= n;
    double yaw, pitch;
    fc_quat_to_yp(q, &yaw, &pitch);
    return ch == CH_YAW ? yaw : pitch;
}
double unwrap(double v, double near) { return v + 360.0 * round((near - v) / 360.0); }

bool animated(int c) { return curve_of(k_chan[c].ch)->n > 0; }
bool shown(int c) { return animated(c) && !G.hidden[c]; }

// Normalise: each curve's own range (keys and their handles, and the samples of the sequence's range) maps to -1..1.
Norm norm_of(int c) {
    Norm n;
    if (!G.normalise) return n;
    const Chan &ch = k_chan[c];
    const FcSeq *s = &fc_doc()->seq;
    double lo = INFINITY, hi = -INFINITY, prev = 0;
    for (int i = 0; i <= 200; i++) {
        double v = value_at(ch.ch, s->start + (s->end - s->start) * i / 200.0);
        if (ch.ch == CH_YAW) v = i ? unwrap(v, prev) : v, prev = v;
        lo = std::min(lo, v), hi = std::max(hi, v);
    }
    if (!derived(ch.ch)) {
        const FcCurve *cv = curve_of(ch.ch);
        for (int k = 0; k < cv->n; k++)
            for (double v : {cv->k[k].v, cv->k[k].hl.v, cv->k[k].hr.v}) lo = std::min(lo, v), hi = std::max(hi, v);
    }
    n.mid = (lo + hi) / 2;
    n.half = hi - lo > 1e-9 ? (hi - lo) / 2 : 1;
    return n;
}

// The keys drawn this frame, for hit tests: channel row c, key index k of curve_of, its place on screen.
struct Pt { int c, k; ImVec2 p; bool sel; };

// Selects (on) the keys a channel shows at key index k; a derived channel's key is the four rotation keys on its frame.
void select_key(int c, int k, bool on) {
    int ch = k_chan[c].ch;
    FcCurve *cv = curve_of(ch);
    if (k < 0 || k >= cv->n) return;
    if (!derived(ch)) {
        cv->k[k].sel = on;
        return;
    }
    double f = cv->k[k].f, sf;
    FcShot *sh = fc_player_target(&sf);
    for (int i = FC_ROT_W; i <= FC_ROT_Z; i++)
        for (int j = 0; j < sh->ch[i].n; j++)
            if (fabs(sh->ch[i].k[j].f - f) < 1e-6) sh->ch[i].k[j].sel = on;
}

bool any_selected() {
    for (int c = 0; c < k_nchan; c++) {
        const FcCurve *cv = curve_of(k_chan[c].ch);
        for (int k = 0; k < cv->n; k++)
            if (cv->k[k].sel) return true;
    }
    return false;
}

// The one channel row every selected key belongs to (rotation keys count as Yaw), else -1: a value move needs one unit.
int selected_channel() {
    int found = -1;
    for (int c = 0; c < k_nchan; c++) {
        if (k_chan[c].ch == CH_PITCH) continue;
        const FcCurve *cv = curve_of(k_chan[c].ch);
        for (int k = 0; k < cv->n; k++)
            if (cv->k[k].sel) {
                if (found >= 0 && found != c) return -1;
                found = c;
            }
    }
    return found;
}

// A handle selected on its own (its key not selected), and the channel row of the first one, -1 none.
int handle_channel() {
    for (int c = 0; c < k_nchan; c++) {
        if (derived(k_chan[c].ch)) continue;
        const FcCurve *cv = curve_of(k_chan[c].ch);
        for (int k = 0; k < cv->n; k++)
            if (!cv->k[k].sel && (cv->k[k].sel_hl || cv->k[k].sel_hr)) return c;
    }
    return -1;
}
bool any_handle_selected() { return handle_channel() >= 0; }

double nice_step(double units_per_px, double min_px) {   // 1, 2, 5 x 10^n, at least min_px apart
    double raw = units_per_px * min_px, p = pow(10, floor(log10(raw > 0 ? raw : 1)));
    for (double m : {1.0, 2.0, 5.0, 10.0})
        if (m * p >= raw) return m * p;
    return 10 * p;
}

}  // namespace

namespace {
std::vector<Pt> g_last_pts;   // the keys drawn last frame (freecam_graph_key_pos)
struct HPt { int ch, k, r; ImVec2 p; };
std::vector<HPt> g_last_handles;   // the handles drawn last frame (freecam_graph_handle_pos)
}

bool *freecam_graph_normalise(void) { return &G.normalise; }

bool freecam_graph_busy(void) { return G.mode == MODE_GRAB || G.mode == MODE_SCALE; }

void freecam_graph_cancel(void) {
    if (G.mode == MODE_GRAB || G.mode == MODE_SCALE) fc_edit_restore();
    G.mode = MODE_NONE;
}

void freecam_graph_solo(int ch) {
    bool alone = ch >= 0;   // ch already shows alone: then every channel comes back
    for (int c = 0; c < k_nchan; c++)
        if (animated(c) && (k_chan[c].ch == ch) == G.hidden[c]) alone = false;
    for (int c = 0; c < k_nchan; c++) G.hidden[c] = ch >= 0 && !alone && k_chan[c].ch != ch;
    G.fitted = false;   // frame what shows now
}

bool freecam_graph_key_pos(int ch, int k, ImVec2 *out) {
    for (const Pt &p : g_last_pts)
        if (k_chan[p.c].ch == ch && p.k == k) return *out = p.p, true;
    return false;
}

bool freecam_graph_handle_pos(int ch, int k, int r, ImVec2 *out) {
    for (const HPt &h : g_last_handles)
        if (h.ch == ch && h.k == k && h.r == r) return *out = h.p, true;
    return false;
}

void freecam_graph_view(ImVec2 a, ImVec2 area_b, float sc, double *pv0, double *pv1) {
    FcSeq *s = &fc_doc()->seq;
    FcPlayer *pl = fc_player();
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    double &v0 = *pv0, &v1 = *pv1;
    float sb = ImGui::GetStyle().ScrollbarSize, ruler_h = ImGui::GetFrameHeight(), row_h = ImGui::GetFrameHeight() * 0.85f;
    float name_w = ImGui::CalcTextSize("DoF strength").x + 2.5f * ImGui::GetFontSize() + sb;   // with its scrollbar
    ImVec2 b(area_b.x, area_b.y - sb);   // above the time scrollbar
    float x0 = a.x + name_w, x1 = b.x, gy0 = a.y + ruler_h, gy1 = b.y;
    ImGui::InvisibleButton("##graph", ImVec2(b.x - a.x, b.y - a.y), ImGuiButtonFlags_MouseButtonLeft |
                                          ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    keys_frame(hovered || G.mode != MODE_NONE);
    ImVec2 m = io.MousePos;
    if (v1 - v0 < 4) v1 = v0 + 4;
    if (G.y1 - G.y0 < 1e-6) G.y1 = G.y0 + 1e-6;

    // ---- the channels list (left): one row per animated channel, its name toggling its curve; the wheel scrolls it
    int nrows = 0, hit_chan = -1;
    for (int c = 0; c < k_nchan; c++) nrows += animated(c);
    bool over_list = hovered && m.x < x0 && m.y >= gy0;
    float list_max = std::max(0.0f, nrows * row_h - (gy1 - gy0));
    if (over_list && io.MouseWheel != 0) G.list_scroll -= io.MouseWheel * row_h * 2;
    G.list_scroll = std::min(std::max(G.list_scroll, 0.0f), list_max);
    for (int c = 0, r = 0; c < k_nchan; c++) {
        if (!animated(c)) continue;
        float y = gy0 + r++ * row_h - G.list_scroll;
        if (over_list && m.x < x0 - sb && m.y >= y && m.y < y + row_h) hit_chan = c;  // not on its scrollbar
    }

    // ---- framing: Home or the first show fits the visible curves (time stays the dope sheet's unless Home)
    auto fit_values = [&]() {
        double lo = INFINITY, hi = -INFINITY;
        for (int c = 0; c < k_nchan; c++) {
            if (!shown(c)) continue;
            Norm n = norm_of(c);
            double prev = 0;
            for (int i = 0; i <= 200; i++) {
                double v = value_at(k_chan[c].ch, v0 + (v1 - v0) * i / 200.0);
                if (k_chan[c].ch == CH_YAW) v = i ? unwrap(v, prev) : v, prev = v;
                v = (v - n.mid) / n.half;
                lo = std::min(lo, v), hi = std::max(hi, v);
            }
            if (!derived(k_chan[c].ch)) {
                const FcCurve *cv = curve_of(k_chan[c].ch);
                for (int k = 0; k < cv->n; k++)
                    for (double v : {cv->k[k].v, cv->k[k].hl.v, cv->k[k].hr.v}) {
                        double f = cv->k[k].f + shift_of(k_chan[c].ch);
                        if (f < v0 || f > v1) continue;
                        v = (v - n.mid) / n.half;
                        lo = std::min(lo, v), hi = std::max(hi, v);
                    }
            }
        }
        if (!(lo <= hi)) lo = -1, hi = 1;
        double padv = std::max((hi - lo) * 0.1, 1e-3);
        G.y0 = lo - padv, G.y1 = hi + padv;
    };
    if (hovered && pressed(KEY_HOME)) v0 = s->start, v1 = s->end, fit_values();
    static bool norm_was;
    if (!G.fitted || norm_was != G.normalise) fit_values(), G.fitted = true;
    norm_was = G.normalise;

    double ppf = (x1 - x0) / (v1 - v0), ppv = (gy1 - gy0) / (G.y1 - G.y0);   // pixels per frame and per value
    auto fx = [&](double f) { return (float)(x0 + (f - v0) * ppf); };
    auto xf = [&](float x) { return v0 + (x - x0) / ppf; };
    auto vy = [&](double v) { return (float)(gy1 - (v - G.y0) * ppv); };
    auto yv = [&](float y) { return G.y0 + (gy1 - y) / ppv; };

    // ---- view: the wheel zooms around the mouse (Ctrl time only, Ctrl+Shift value only), Shift+wheel pans time, a
    // middle-drag pans, Ctrl+middle-drag zooms each axis
    bool over_graph = hovered && m.x >= x0 && m.y >= gy0;
    if (hovered && !over_list && io.MouseWheel != 0) {
        double k = pow(0.85, io.MouseWheel), at_f = xf(m.x), at_v = yv(m.y);
        if (shift() && !ctrl()) {
            double d = (v1 - v0) * 0.1 * io.MouseWheel;
            v0 -= d, v1 -= d;
        } else {
            if (!(ctrl() && shift())) v0 = at_f + (v0 - at_f) * k, v1 = at_f + (v1 - at_f) * k;
            if (!ctrl() || shift()) G.y0 = at_v + (G.y0 - at_v) * k, G.y1 = at_v + (G.y1 - at_v) * k;
        }
    }
    if (hovered && G.mode == MODE_NONE && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
        G.mode = ctrl() ? MODE_ZOOM : MODE_PAN, G.m0 = m, G.pan_v0 = v0, G.pan_y0 = G.y0;
        G.zoom_v[0] = v0, G.zoom_v[1] = v1, G.zoom_y[0] = G.y0, G.zoom_y[1] = G.y1;
    }
    if (G.mode == MODE_PAN) {
        double len = v1 - v0, vl = G.y1 - G.y0;
        v0 = G.pan_v0 - (m.x - G.m0.x) / ppf, v1 = v0 + len;
        G.y0 = G.pan_y0 + (m.y - G.m0.y) / ppv, G.y1 = G.y0 + vl;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) G.mode = MODE_NONE;
    } else if (G.mode == MODE_ZOOM) {
        double kx = pow(0.995, m.x - G.m0.x), ky = pow(0.995, G.m0.y - m.y);
        double cf = (G.zoom_v[0] + G.zoom_v[1]) / 2, cv = (G.zoom_y[0] + G.zoom_y[1]) / 2;
        v0 = cf + (G.zoom_v[0] - cf) * kx, v1 = cf + (G.zoom_v[1] - cf) * kx;
        G.y0 = cv + (G.zoom_y[0] - cv) * ky, G.y1 = cv + (G.zoom_y[1] - cv) * ky;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) G.mode = MODE_NONE;
    }
    ppf = (x1 - x0) / (v1 - v0), ppv = (gy1 - gy0) / (G.y1 - G.y0);

    // ---- the keys and handles on screen. A live edit (G, S) is taken back first: hit tests and the edit itself start
    // from the keys as they were, and its Normalise scale stays as it began (it would follow the edit otherwise).
    bool modal = G.mode == MODE_GRAB || G.mode == MODE_SCALE;
    if (modal) fc_edit_restore();
    std::vector<Norm> norms(k_nchan);
    for (int c = 0; c < k_nchan; c++)
        if (shown(c)) norms[c] = modal && (int)G.norms.size() == k_nchan ? G.norms[c] : norm_of(c);
    // yaw keys sit on the unwrapped curve: each takes the turn nearest the curve drawn through its frame
    auto yaw_curve_at = [&](double f) {
        double prev = value_at(CH_YAW, v0), v = prev;
        int n = std::max(1, (int)((f - v0) / std::max(1.0, (v1 - v0) / 400)));
        for (int i = 1; i <= n; i++) v = unwrap(value_at(CH_YAW, v0 + (f - v0) * i / n), prev), prev = v;
        return v;
    };
    auto build_pts = [&]() {
        std::vector<Pt> out;
        for (int c = 0; c < k_nchan; c++) {
            if (!shown(c)) continue;
            int ch = k_chan[c].ch;
            const FcCurve *cv = curve_of(ch);
            double sh = shift_of(ch);
            for (int k = 0; k < cv->n; k++) {
                double f = cv->k[k].f + sh, v = derived(ch) ? unwrap(value_at(ch, f), ch == CH_YAW ? yaw_curve_at(f) : 0)
                                                           : cv->k[k].v;
                if (ch == CH_PITCH) v = value_at(ch, f);
                out.push_back({c, k, ImVec2(fx(f), vy((v - norms[c].mid) / norms[c].half)), cv->k[k].sel != 0});
            }
        }
        return out;
    };
    std::vector<Pt> pts = build_pts();
    g_last_pts = pts;
    // a key's handles show while it or one of them is selected (of a Bezier segment)
    auto handle_shown = [](const FcKey &k) { return k.interp == FC_BEZIER && (k.sel || k.sel_hl || k.sel_hr); };
    auto handle_pos = [&](int c, const FcKey &k, int r) {
        const FcVec2 &h = r ? k.hr : k.hl;
        return ImVec2(fx(h.f + shift_of(k_chan[c].ch)), vy((h.v - norms[c].mid) / norms[c].half));
    };
    // sizes: never below a few window pixels, so keys stay easy to hit with small text (UI scale 0.5)
    float win = std::max(io.DisplaySize.y, 720.0f) / 1080.0f;
    float key_r = std::max(4 * sc, 5.5f * win), handle_r = std::max(3.5f * sc, 5 * win), hit_r = std::max(7 * sc, 13 * win);

    auto start_modal = [&](int mode, int op, bool by_drag, ImVec2 at) {
        pl->playing = 0;   // the playhead stays in the shot being edited
        G.mode = mode, G.op = op, G.by_drag = by_drag, G.m0 = at, G.axis = 0, G.num[0] = 0;
        G.norms = norms;
        float sx = 0, sy = 0;   // S's pivot: the middle of the keys whose handles it scales, on screen
        int n = 0;
        for (const Pt &p : pts) {
            const FcKey &k = curve_of(k_chan[p.c].ch)->k[p.k];
            if (!derived(k_chan[p.c].ch) && (k.sel || k.sel_hl || k.sel_hr)) sx += p.p.x, sy += p.p.y, n++;
        }
        G.pivot = n ? ImVec2(sx / n, sy / n) : at;
        fc_edit_snapshot();
    };

    // ---- input
    bool in_ruler = hovered && m.y >= a.y && m.y < gy0 && m.x >= x0;
    if (G.mode == MODE_NONE && hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (in_ruler) {
                G.mode = MODE_SCRUB;
            } else if (hit_chan >= 0) {
                if (ctrl()) freecam_graph_solo(k_chan[hit_chan].ch);
                else G.hidden[hit_chan] = !G.hidden[hit_chan];
            } else if (over_graph) {
                // a shown handle first, then the nearest key, else a box
                int hc = -1, hk = -1, hside = 0;
                float best = hit_r * hit_r;
                for (int c = 0; c < k_nchan; c++) {
                    if (!shown(c) || derived(k_chan[c].ch)) continue;
                    const FcCurve *cv = curve_of(k_chan[c].ch);
                    for (int k = 0; k < cv->n; k++) {
                        if (!handle_shown(cv->k[k])) continue;
                        for (int r = 0; r < 2; r++) {
                            ImVec2 hp = handle_pos(c, cv->k[k], r);
                            float d = (hp.x - m.x) * (hp.x - m.x) + (hp.y - m.y) * (hp.y - m.y);
                            if (d < best) best = d, hc = c, hk = k, hside = r;
                        }
                    }
                }
                if (hc >= 0) {   // a handle: selected alone (Shift adds or removes), a drag moves it
                    FcKey &k = curve_of(k_chan[hc].ch)->k[hk];
                    bool on = hside ? k.sel_hr : k.sel_hl;
                    if (shift()) on = !on;
                    else if (!on) fc_edit_select_all(0), on = true;
                    FcKey &k2 = curve_of(k_chan[hc].ch)->k[hk];
                    (hside ? k2.sel_hr : k2.sel_hl) = on;
                    G.mode = MODE_PRESS, G.m0 = m, G.press_handle = true;
                } else {
                    const Pt *hit = nullptr;
                    best = hit_r * hit_r;
                    for (const Pt &p : pts) {
                        float d = (p.p.x - m.x) * (p.p.x - m.x) + (p.p.y - m.y) * (p.p.y - m.y);
                        if (d < best) best = d, hit = &p;
                    }
                    if (hit) {
                        if (shift()) select_key(hit->c, hit->k, !hit->sel);
                        else if (!hit->sel) fc_edit_select_all(0), select_key(hit->c, hit->k, true);
                        G.mode = MODE_PRESS, G.m0 = m, G.press_handle = false;
                    } else {   // the selection clears on release, so the handles shown now can be boxed
                        G.mode = MODE_BOX, G.m0 = m;
                    }
                }
            }
        }
        if (pressed(KEY_G)) {   // the selected keys, else the selected handles
            if (any_selected()) start_modal(MODE_GRAB, OP_KEYS, false, m);
            else if (any_handle_selected()) start_modal(MODE_GRAB, OP_HANDLES, false, m);
        }
        if (pressed(KEY_S) && !ctrl() && (any_selected() || any_handle_selected()))
            start_modal(MODE_SCALE, OP_HANDLES, false, m);
        if (pressed(KEY_D) && shift() && any_selected()) {
            fc_edit_duplicate();
            pts = build_pts();
            start_modal(MODE_GRAB, OP_KEYS, false, ImVec2(m.x - (float)ppf, m.y));
        }
        if ((pressed(KEY_X) || pressed(KEY_DELETE)) && !ctrl()) fc_edit_delete();
        if (pressed(KEY_A) && !ctrl()) fc_edit_select_all(!alt());
        if (pressed(KEY_C) && ctrl()) fc_edit_copy();
        if (pressed(KEY_V) && ctrl()) {
            double sf;
            fc_player_target(&sf);
            fc_edit_paste(round(sf));
        }
        if (pressed(KEY_V) && !ctrl() && any_selected()) ImGui::OpenPopup("##graph_handles");
        if (pressed(KEY_T) && any_selected()) ImGui::OpenPopup("##graph_interp");
    }
    switch (G.mode) {
    case MODE_SCRUB:
        fc_player_goto(freecam_timeline_scrub(xf(m.x), ppf));
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) G.mode = MODE_NONE;
        break;
    case MODE_PRESS:
        if (fabsf(m.x - G.m0.x) > 4 * sc || fabsf(m.y - G.m0.y) > 4 * sc)
            start_modal(MODE_GRAB, G.press_handle ? OP_HANDLES : OP_KEYS, true, G.m0);
        else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) G.mode = MODE_NONE;
        break;
    case MODE_BOX:
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // as Blender's box select with handles: the handles shown as the box was drawn and inside it are selected
            // on their own (one side of several keys, for S), the keys inside it with both of theirs. Shift adds.
            ImRect box(ImMin(G.m0, m), ImMax(G.m0, m));
            struct H { int c, k, r; };
            std::vector<H> hs;
            for (int c = 0; c < k_nchan; c++) {
                if (!shown(c) || derived(k_chan[c].ch)) continue;
                const FcCurve *cv = curve_of(k_chan[c].ch);
                for (int k = 0; k < cv->n; k++)
                    for (int r = 0; r < 2 && handle_shown(cv->k[k]); r++)
                        if (box.Contains(handle_pos(c, cv->k[k], r))) hs.push_back({c, k, r});
            }
            if (!shift()) fc_edit_select_all(0);
            for (const Pt &p : pts)
                if (box.Contains(p.p)) select_key(p.c, p.k, true);
            for (const H &h : hs) {
                FcKey &k = curve_of(k_chan[h.c].ch)->k[h.k];
                (h.r ? k.sel_hr : k.sel_hl) = 1;
            }
            G.mode = MODE_NONE;
        }
        break;
    }

    // ---- a live edit: G moves keys or handles, S scales handles about their keys. X or Y keeps it to time or value
    // (again: both); typed digits ('-' negates, Backspace edits) give its amount: frames, or with Y the value, or S's
    // factor. The edit shows as it would be (fc_edit_preview) until a click or Enter applies it as one undo step.
    double e_df = 0, e_dv = 0, e_f = 1;
    int unit_c = -1;   // the channel whose units a value move is in
    if (G.mode == MODE_GRAB || G.mode == MODE_SCALE) {
        if (pressed(KEY_X)) G.axis = G.axis == 1 ? 0 : 1;
        if (pressed(KEY_Y)) G.axis = G.axis == 2 ? 0 : 2;
        size_t nl = strlen(G.num);
        for (int d = 0; d < 10; d++)
            if ((pressed(KEY_0 + d) || pressed(KEY_NUM0 + d)) && nl + 1 < sizeof G.num) G.num[nl++] = (char)('0' + d), G.num[nl] = 0;
        if ((pressed(KEY_PERIOD) || pressed(KEY_NUM_DECIMAL)) && !strchr(G.num, '.') && nl + 1 < sizeof G.num)
            G.num[nl++] = '.', G.num[nl] = 0;
        if (pressed(KEY_MINUS) || pressed(KEY_NUM_SUB)) {
            if (G.num[0] == '-') memmove(G.num, G.num + 1, nl--);
            else if (nl + 1 < sizeof G.num) memmove(G.num + 1, G.num, nl + 1), G.num[0] = '-', nl++;
        }
        if (pressed(KEY_BACKSPACE) && nl) G.num[--nl] = 0;
        char *end = nullptr;
        double num = strtod(G.num, &end);
        bool typed = end && end != G.num && strspn(G.num, "-.") != nl;
        unit_c = G.op == OP_KEYS ? selected_channel() : handle_channel();
        bool value_ok = unit_c >= 0 && !derived(k_chan[unit_c].ch);
        double half = unit_c >= 0 && (int)G.norms.size() == k_nchan ? G.norms[unit_c].half : 1;
        if (G.mode == MODE_GRAB) {
            e_df = (m.x - G.m0.x) / ppf, e_dv = value_ok ? (G.m0.y - m.y) / ppv * half : 0;
            if (G.axis == 1) e_dv = 0;
            if (G.axis == 2) e_df = 0;
            if (typed) {
                if (G.axis == 2) e_df = 0, e_dv = value_ok ? num : 0;
                else e_df = num, e_dv = 0;
            }
            if (G.op == OP_KEYS) e_df = round(e_df);   // keys stay on whole frames
        } else {
            float d0 = hypotf(G.m0.x - G.pivot.x, G.m0.y - G.pivot.y), d1 = hypotf(m.x - G.pivot.x, m.y - G.pivot.y);
            d0 = std::max(d0, 20 * win);
            e_f = typed ? num : std::min(20.0, std::max(0.05, (double)(d1 / d0)));
        }
        auto apply = [&]() {
            if (G.mode == MODE_SCALE) fc_edit_scale_handles(e_f);
            else if (G.op == OP_KEYS) fc_edit_move2(e_df, e_dv);
            else fc_edit_move_handles(e_df, e_dv);
        };
        bool none = G.mode == MODE_SCALE ? e_f == 1 : e_df == 0 && e_dv == 0;
        bool confirm = G.by_drag ? !ImGui::IsMouseDown(ImGuiMouseButton_Left)
                                 : ImGui::IsMouseClicked(ImGuiMouseButton_Left) || pressed(KEY_ENTER);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            G.mode = MODE_NONE;   // cancelled: the keys were put back above
        } else if (confirm) {
            if (!none) apply();   // recorded
            G.mode = MODE_NONE;
        } else if (!none) {
            fc_edit_preview(1);
            apply();
            fc_edit_preview(0);
        }
        pts = build_pts();   // drawn as they now are
    }
    // V and T: Blender's menus for the selected keys
    if (ImGui::BeginPopup("##graph_handles")) {
        ImGui::TextDisabled("Handle type");
        static const char *const names[] = {"Auto clamped", "Auto", "Vector", "Aligned", "Free"};
        for (int i = 0; i < 5; i++)
            if (ImGui::Selectable(names[i])) fc_edit_set_handles(i);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##graph_interp")) {
        ImGui::TextDisabled("Interpolation");
        static const char *const interp[] = {"Constant", "Linear", "Bezier"};
        for (int i = 0; i < 3; i++)
            if (ImGui::Selectable(interp[i])) fc_edit_set_interp(i);
        ImGui::Separator();
        ImGui::TextDisabled("Easing");
        static const char *const ease[] = {"None", "Ease in", "Ease out", "Ease in and out"};
        for (int i = 0; i < 4; i++)
            if (ImGui::Selectable(ease[i])) fc_edit_set_ease(i);
        ImGui::EndPopup();
    }

    // ---- drawing
    ImU32 c_bg = IM_COL32(30, 32, 38, 220), c_grid = IM_COL32(255, 255, 255, 22), c_text = ImGui::GetColorU32(ImGuiCol_Text);
    ImU32 c_dim = ImGui::GetColorU32(ImGuiCol_TextDisabled), c_sel = IM_COL32(255, 160, 40, 255);
    ImU32 c_head = IM_COL32(80, 140, 255, 255), c_range = IM_COL32(0, 0, 0, 90);
    dl->PushClipRect(a, b, true);
    dl->AddRectFilled(a, b, c_bg);
    // channel names: colour swatch, dimmed when hidden; scrolled under the ruler
    {
        int r = 0;
        dl->PushClipRect(ImVec2(a.x, gy0), ImVec2(x0, gy1), true);
        if (!nrows) dl->AddText(ImVec2(a.x + 6 * sc, gy0 + 2 * sc), c_dim, "No keys");
        for (int c = 0; c < k_nchan; c++) {
            if (!animated(c)) continue;
            float y = gy0 + r++ * row_h - G.list_scroll, sw = row_h * 0.5f;
            if (r % 2 == 0) dl->AddRectFilled(ImVec2(a.x, y), ImVec2(x0, y + row_h), IM_COL32(38, 40, 48, 220));
            ImU32 col = G.hidden[c] ? IM_COL32(90, 90, 90, 255) : k_chan[c].col;
            dl->AddRectFilled(ImVec2(a.x + 6 * sc, y + (row_h - sw) / 2), ImVec2(a.x + 6 * sc + sw, y + (row_h + sw) / 2), col, 2 * sc);
            dl->AddText(ImVec2(a.x + 12 * sc + sw, y + (row_h - ImGui::GetFontSize()) / 2), G.hidden[c] ? c_dim : c_text,
                        k_chan[c].name);
        }
        dl->PopClipRect();
    }
    dl->PushClipRect(ImVec2(x0, a.y), b, true);
    dl->AddRectFilled(ImVec2(x0, gy0), ImVec2(std::max(x0, fx(s->start)), gy1), c_range);
    dl->AddRectFilled(ImVec2(std::min(x1, fx(s->end)), gy0), ImVec2(x1, gy1), c_range);
    // the ruler and the time grid
    {
        char widest[16];
        snprintf(widest, sizeof widest, "%.0f", std::max(fabs(v0), fabs(v1)) + 1);
        double step = freecam_frame_step(ppf, ImGui::CalcTextSize(widest).x + 3 * sc + ImGui::GetFontSize(), s->fps);
        for (double f = ceil(v0 / step) * step; f <= v1; f += step) {
            char lab[16];
            snprintf(lab, sizeof lab, "%.0f", f);
            dl->AddLine(ImVec2(fx(f), a.y + ruler_h * 0.6f), ImVec2(fx(f), gy1), c_grid);
            dl->AddText(ImVec2(fx(f) + 3 * sc, a.y), c_dim, lab);
        }
    }
    dl->PushClipRect(ImVec2(x0, gy0), ImVec2(x1, gy1), true);
    // the value grid, labelled at the left edge (in the curves' units, or -1..1 normalised)
    {
        double step = nice_step(1 / ppv, ImGui::GetFontSize() * 2.5f);
        for (double v = ceil(G.y0 / step) * step; v <= G.y1; v += step) {
            char lab[24];
            snprintf(lab, sizeof lab, "%g", fabs(v) < step * 1e-6 ? 0.0 : v);
            dl->AddLine(ImVec2(x0, vy(v)), ImVec2(x1, vy(v)), c_grid);
            dl->AddText(ImVec2(x0 + 3 * sc, vy(v) - ImGui::GetFontSize()), c_dim, lab);
        }
    }
    // the curves, one sample per two pixels; then the handles shown (selected ones orange) and the keys
    g_last_handles.clear();
    for (int c = 0; c < k_nchan; c++) {
        if (!shown(c)) continue;
        int ch = k_chan[c].ch;
        const Norm &n = norms[c];
        std::vector<ImVec2> line;
        double prev = 0;
        for (float x = x0; x <= x1 + 2; x += 2) {
            double v = value_at(ch, xf(x));
            if (ch == CH_YAW) v = line.empty() ? v : unwrap(v, prev), prev = v;
            line.push_back(ImVec2(x, vy((v - n.mid) / n.half)));
        }
        dl->AddPolyline(line.data(), (int)line.size(), k_chan[c].col, ImDrawFlags_None, 1.5f * sc);
        if (derived(ch)) continue;
        const FcCurve *cv = curve_of(ch);
        double sh = shift_of(ch);
        for (int k = 0; k < cv->n; k++) {
            if (!handle_shown(cv->k[k])) continue;
            ImVec2 kp(fx(cv->k[k].f + sh), vy((cv->k[k].v - n.mid) / n.half));
            for (int r = 0; r < 2; r++) {
                ImVec2 hp = handle_pos(c, cv->k[k], r);
                g_last_handles.push_back({ch, k, r, hp});
                bool hs = r ? cv->k[k].sel_hr : cv->k[k].sel_hl;
                dl->AddLine(kp, hp, hs ? IM_COL32(255, 190, 110, 220) : IM_COL32(255, 255, 255, 140), 1.0f);
                dl->AddCircleFilled(hp, handle_r, hs ? c_sel : IM_COL32(220, 220, 220, 255));
                dl->AddCircle(hp, handle_r, IM_COL32(0, 0, 0, 200));
            }
        }
    }
    for (const Pt &p : pts) {
        dl->AddCircleFilled(p.p, key_r, p.sel ? c_sel : IM_COL32(235, 235, 235, 255));
        dl->AddCircle(p.p, key_r, IM_COL32(0, 0, 0, 220));
    }
    if (G.mode == MODE_SCALE) {   // the pivot, and a line from it to the mouse
        dl->AddLine(G.pivot, m, IM_COL32(255, 255, 255, 90), 1.0f);
        dl->AddCircle(G.pivot, key_r * 1.6f, c_sel, 0, 1.5f);
    }
    if (G.mode == MODE_BOX) {
        dl->AddRectFilled(G.m0, m, IM_COL32(255, 255, 255, 25));
        dl->AddRect(G.m0, m, IM_COL32(255, 255, 255, 120));
    }
    dl->PopClipRect();
    // the playhead
    float px = fx(pl->frame);
    dl->AddLine(ImVec2(px, a.y), ImVec2(px, gy1), c_head, 2 * sc);
    char lab[24];
    snprintf(lab, sizeof lab, "%.0f", pl->frame);
    ImVec2 ls = ImGui::CalcTextSize(lab);
    dl->AddRectFilled(ImVec2(px - ls.x / 2 - 4 * sc, a.y), ImVec2(px + ls.x / 2 + 4 * sc, a.y + ruler_h * 0.9f), c_head, 3 * sc);
    dl->AddText(ImVec2(px - ls.x / 2, a.y + 1), IM_COL32(255, 255, 255, 255), lab);
    if (G.mode == MODE_GRAB || G.mode == MODE_SCALE) {   // what is pending, in the top-left corner of the graph
        char tip[192], how[160];
        const char *what = G.op == OP_KEYS ? "keys" : "handles";
        const char *ax = G.axis == 1 ? ", time only (X)" : G.axis == 2 ? ", value only (Y)" : "";
        if (G.mode == MODE_SCALE)
            snprintf(tip, sizeof tip, "Scale handles x%.4g%s", e_f, e_f > 0 ? "" : " (must be above 0)");
        else if (unit_c >= 0 && !derived(k_chan[unit_c].ch))
            snprintf(tip, sizeof tip, "Move %s %+.4g frames, %+.4g %s%s", what, e_df, e_dv, k_chan[unit_c].name, ax);
        else
            snprintf(tip, sizeof tip, "Move %s %+.4g frames (%s: in time only)", what, e_df,
                     unit_c >= 0 ? "rotation" : "several channels");
        if (G.num[0])
            snprintf(how, sizeof how, "typed %s (%s; - negates, Backspace edits)   Enter applies", G.num,
                     G.mode == MODE_SCALE ? "factor" : G.axis == 2 ? "value" : "frames");
        else
            snprintf(how, sizeof how, "X / Y: one axis   digits: an exact amount   click or Enter applies, right-click cancels");
        ImVec2 ts = ImGui::CalcTextSize(tip), hs = ImGui::CalcTextSize(how), tp(x0 + 6 * sc, gy0 + 4 * sc);
        dl->AddRectFilled(ImVec2(tp.x - 4 * sc, tp.y - 2 * sc),
                          ImVec2(tp.x + std::max(ts.x, hs.x) + 4 * sc, tp.y + ts.y + hs.y + 6 * sc), IM_COL32(0, 0, 0, 200), 3 * sc);
        dl->AddText(tp, c_sel, tip);
        dl->AddText(ImVec2(tp.x, tp.y + ts.y + 4 * sc), c_dim, how);
    }
    dl->PopClipRect();
    dl->PopClipRect();
    if (list_max > 0) {   // the channel list's scrollbar, inside its column
        ImS64 ls = (ImS64)lround(G.list_scroll);
        ImRect lbb(ImVec2(x0 - sb, gy0), ImVec2(x0, gy1));
        if (ImGui::ScrollbarEx(lbb, ImGui::GetID("##graph_list"), ImGuiAxis_Y, &ls, (ImS64)lround(gy1 - gy0),
                               (ImS64)lround(nrows * row_h), ImDrawFlags_RoundCornersAll))
            G.list_scroll = (float)ls;
    }
    // the time scrollbar, as the dope sheet's
    double lo = std::min<double>(s->start, v0), hi = std::max<double>(s->end, v1), len = v1 - v0;
    ImS64 hs = (ImS64)lround((v0 - lo) * 100);
    ImRect hbb(ImVec2(x0, b.y), ImVec2(b.x, b.y + sb));
    if (ImGui::ScrollbarEx(hbb, ImGui::GetID("##graph_h"), ImGuiAxis_X, &hs, (ImS64)lround(len * 100),
                           (ImS64)lround((hi - lo) * 100), ImDrawFlags_RoundCornersAll))
        v0 = lo + hs / 100.0, v1 = v0 + len;
}
