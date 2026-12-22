// The freecam's Properties panel (freecam_ui.h; spec section 9): the freecam and its camera, game time, the sequence
// file, shots, the selected key, markers and the interface. Present thread: freecam_tick, the sequencer and this panel
// all run there (ui/menu.cpp menu_overlay_frame), so they share the sequence without locks.
//
// Layout rules, so nothing is cut off at any window size or UI scale: sizes come from the font (which the UI scale
// sets), never from fixed pixels; label / value pairs are rows of a table whose value column takes what is left;
// buttons wrap to the next line when they would not fit (wrap_next); free text wraps. Docked, the panel takes the
// width the game picture leaves (freecam_ui_game_rect). XCX_FREECAM_UI_CHECK=1 logs every item that still sticks out
// of its window (ImGui's item hooks, ui/menu.cpp), and XCX_FREECAM_UI_TEST takes screenshots at several UI scales.
#include <algorithm>
#include <atomic>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef _WIN32
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "imgui.h"
#include "imgui_internal.h"

extern "C" {
#include "cfg.h"
#include "fc_capture.h"
#include "fc_doc.h"
#include "fc_edit.h"
#include "fc_math.h"
#include "fc_player.h"
#include "fc_seq.h"
#include "freecam.h"
#include "freecam_fly.h"
#include "host.h"
#include "input_map.h"
#include "input_sdl.h"
#include "input_wsys.h"
#include "test_hooks.h"
#include "ui/menu.h"
}
#include "ui/freecam_graph.h"
#include "ui/freecam_ui.h"

static std::atomic<int> g_shown{1}, g_hover{0}, g_wants_kb{0}, g_rmb{0}, g_test_force{0}, g_cursor{0};
static int g_text_on;

extern "C" int freecam_ui_visible(void) {
    if (fc_capture_active()) return 0;   // never in captured frames, whatever FREECAM_HIDE_UI_PLAY says
    // the tests show the panels without the freecam (the title screen will do), playback still hides them
    if (!g_test_force.load() && (!g_shown.load() || !freecam_on())) return 0;
    return !(fc_player_playing() && cfg_bool("XCX_FREECAM_HIDE_UI_PLAY"));
}

extern "C" void freecam_ui_toggle(void) {
    g_shown.store(!g_shown.load());
    ikb_cursor_update();
}

extern "C" int freecam_ui_wants_keyboard(void) { return freecam_ui_visible() && g_wants_kb.load(); }

extern "C" int freecam_ui_cursor(void) { return freecam_ui_visible() ? g_cursor.load() : 0; }
extern "C" int freecam_ui_cursor_free(void) { return freecam_ui_visible() && !g_rmb.load(); }
extern "C" int freecam_ui_mouse_over(void) { return freecam_ui_visible() && g_hover.load(); }

extern "C" int freecam_ui_mouse_button(int right, int down) {
    if (!right) return 0;
    if (down && freecam_ui_visible() && !g_hover.load()) {
        g_rmb.store(1);
        ikb_cursor_update();
        return 1;
    }
    if (!down && g_rmb.exchange(0)) {
        ikb_cursor_update();
        return 1;
    }
    return 0;
}

// ---- metrics. The window's scale (as ui/menu.cpp menu_scale) times the player's UI scale (FREECAM_UI_SCALE) gives
// every size; docked, the right column is what the game picture leaves of the width.
static float user_scale() {
    double s = cfg_double("XCX_FREECAM_UI_SCALE");
    return (float)(s < 0.2 ? 0.2 : s > 2.0 ? 2.0 : s);
}
static float ui_scale(int h) { return (h >= 720 ? h : 720) / 1080.0f * user_scale(); }
static float pad(float sc) { return 8 * sc; }
// Tall enough for a header on two lines, the ruler and about six rows at the font size (26 px at 1080 lines)
static float timeline_h(int h, float sc) { return std::max(h * 0.3f, 26 * sc * 16); }
static bool docked() { return cfg_bool("XCX_FREECAM_DOCK") != 0; }
static std::atomic<float> g_aspect{16.0f / 9};   // the game picture's, from the last present

static float right_reserve(int w, int h, float sc) {
    float min_w = 380 * sc + 2 * pad(sc), max_w = w * 0.6f;
    if (!docked()) return std::min(max_w, std::max(min_w, 500 * sc + 2 * pad(sc)));
    float ah = h - timeline_h(h, sc) - 2 * pad(sc);   // the game picture as tall as the space above the timeline
    float r = w - ah * g_aspect.load();
    return std::min(max_w, std::max(min_w, r));
}

extern "C" int freecam_ui_game_rect(int cw, int ch, int dw, int dh, int out[4]) {
    if (!docked() || !freecam_ui_visible() || cw <= 0 || ch <= 0) return 0;
    g_aspect.store((float)cw / ch);
    float sc = ui_scale(dh);
    int aw = dw - (int)right_reserve(dw, dh, sc), ah = dh - (int)(timeline_h(dh, sc) + 2 * pad(sc));
    if (aw < 64 || ah < 64) return 0;
    out[0] = out[1] = 0, out[2] = aw, out[3] = ah;
    if ((int64_t)aw * ch > (int64_t)ah * cw) out[2] = (int)((int64_t)ah * cw / ch);   // the area is wider: as tall
    else out[3] = (int)((int64_t)aw * ch / cw);
    out[2] &= ~1, out[3] &= ~1;
    return 1;
}

// ---- layout helpers
// Before each button of a row: on the same line when it fits, else on the next. begin_wrap() starts a row.
static bool g_wrap_first = true;
static void begin_wrap() { g_wrap_first = true; }
static void wrap_next(float w) {
    if (g_wrap_first) { g_wrap_first = false; return; }
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < w) ImGui::NewLine();
}
static float button_w(const char *label, bool small = false) {
    const ImGuiStyle &st = ImGui::GetStyle();
    return ImGui::CalcTextSize(label, nullptr, true).x + 2 * (small ? st.FramePadding.x : st.FramePadding.x);
}
static bool wbutton(const char *label) {
    wrap_next(button_w(label));
    return ImGui::Button(label);
}
static bool wsmall(const char *label) {
    wrap_next(button_w(label, true));
    return ImGui::SmallButton(label);
}

// ---- files: <profile>/freecam/<name>.json
static std::string seq_dir() {
    const char *p = rt_config() ? rt_config()->profile : nullptr;
    return std::string(p && *p ? p : rt_default_profile) + "/freecam";
}

static std::vector<std::string> list_files() {
    std::vector<std::string> out;
#ifndef _WIN32
    if (DIR *d = opendir(seq_dir().c_str())) {
        while (dirent *e = readdir(d)) {
            size_t n = strlen(e->d_name);
            if (n > 5 && !strcmp(e->d_name + n - 5, ".json")) out.emplace_back(e->d_name, n - 5);
        }
        closedir(d);
    }
#endif
    std::sort(out.begin(), out.end());
    return out;
}

static char g_status[512];   // room for a capture folder's path
static char g_name[FC_NAME_MAX] = "sequence";
enum { PEND_NONE, PEND_NEW, PEND_LOAD };
static int g_pending;
static std::string g_pending_file;

static void save_as(const char *name) {
    std::string dir = seq_dir();
#ifndef _WIN32
    mkdir(dir.c_str(), 0755);
#endif
    std::string path = dir + "/" + name + ".json";
    if (fc_doc_save(path.c_str()) == 0) snprintf(g_status, sizeof g_status, "Saved %s", name);
    else snprintf(g_status, sizeof g_status, "Could not save %s", path.c_str());
}

extern "C" void freecam_ui_save(void) { save_as(g_name); }

// The timeline's Record button: smooth capture of the open sequence under its name, or under name (the test plan's
// "freecam capture"), fc_capture.c. The panels hide while it runs; when it ends, its outcome shows in the status line
// (freecam_ui_layout).
static bool g_capturing;
extern "C" void freecam_ui_capture(const char *name) {
    g_capturing = fc_capture_start(name ? name : g_name) != 0;
    snprintf(g_status, sizeof g_status, "%s", fc_capture_status());
}

static void do_pending() {
    if (g_pending == PEND_NEW) {
        fc_doc_new(30, 0, 600);
        *fc_player() = FcPlayer{0, 0, 1, 1, 0, 0, 0, 0, 0};
        snprintf(g_status, sizeof g_status, "New sequence");
    } else if (g_pending == PEND_LOAD) {
        char err[160];
        std::string path = seq_dir() + "/" + g_pending_file + ".json";
        if (fc_doc_load(path.c_str(), err, sizeof err) == 0) {
            snprintf(g_name, sizeof g_name, "%s", g_pending_file.c_str());
            fc_player_goto(fc_doc()->seq.start);
            snprintf(g_status, sizeof g_status, "Loaded %s", g_pending_file.c_str());
        } else {
            snprintf(g_status, sizeof g_status, "Could not load %s: %s", g_pending_file.c_str(), err);
        }
    }
    g_pending = PEND_NONE;
}

// New and Load ask first when the open sequence has unsaved changes: an inline row, not a modal popup (a modal left
// the panel's text fields unable to keep an edit afterwards, and one opened from the Load list never showed).
static bool g_confirm;

static void request(int what, const std::string &file = "") {
    g_pending = what, g_pending_file = file;
    g_confirm = fc_doc_dirty();
    if (!g_confirm) do_pending();
}

static const ImVec4 k_warn(1.0f, 0.75f, 0.3f, 1.0f);

static void warn_text(const char *fmt, const char *arg) {
    ImGui::PushStyleColor(ImGuiCol_Text, k_warn);
    ImGui::TextWrapped(fmt, arg);
    ImGui::PopStyleColor();
}

static void confirm_row() {
    if (!g_confirm || g_pending == PEND_NONE) return;
    warn_text("%s", "Discard unsaved changes?");
    begin_wrap();
    if (wsmall("Discard")) g_confirm = false, do_pending();
    if (wsmall("Cancel")) g_confirm = false, g_pending = PEND_NONE;
}

// ---- rows of a three-column table: the label, the value filling the middle, and a reset icon that shows only while
// the value differs from its default. Reset as in Blender: R over the value, its right-click menu, or the icon.
static bool g_r_pressed;   // R went down this frame (input_wsys.h; keys reach ImGui only while it types)

static void reset_icon(ImVec2 a, ImVec2 b, bool hovered) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImGuiStyle &st = ImGui::GetStyle();
    dl->AddRectFilled(a, b, ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button), st.FrameRounding);
    float sz = b.x - a.x, r = sz * 0.27f, th = sz * 0.09f, hs = sz * 0.17f;
    ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
    ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
    const float a0 = -1.1f, a1 = 3.9f;   // an open circle of about 290 degrees (screen angles grow clockwise)
    dl->PathArcTo(c, r, a0, a1, 24);
    dl->PathStroke(col, 0, th);
    // the arrowhead at the arc's start, pointing back along it (counter-clockwise): "undo"
    ImVec2 q(c.x + r * cosf(a0), c.y + r * sinf(a0)), tg(sinf(a0), -cosf(a0)), n(cosf(a0), sinf(a0));
    dl->AddTriangleFilled(ImVec2(q.x + tg.x * hs, q.y + tg.y * hs), ImVec2(q.x + n.x * hs * 0.75f, q.y + n.y * hs * 0.75f),
                          ImVec2(q.x - n.x * hs * 0.75f, q.y - n.y * hs * 0.75f), col);
}

// The label column fits the widest of the labels given (NULL-terminated).
static bool begin_table(const char *id, std::initializer_list<const char *> labels) {
    if (!ImGui::BeginTable(id, 3)) return false;
    float lw = 0;
    for (const char *l : labels) lw = std::max(lw, ImGui::CalcTextSize(l).x);
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, lw);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("reset", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
    return true;
}

// The label cell; the value cell is next, its item as wide as the cell.
static void row(const char *label) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

// After the value's item: whether the value is to be reset.
static bool row_reset(const char *id, bool differs) {
    bool r = differs && g_r_pressed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
             !ImGui::IsAnyItemActive();
    if (ImGui::BeginPopupContextItem(id)) {
        if (ImGui::MenuItem("Reset to default", "R", false, differs)) r = true;
        ImGui::EndPopup();
    }
    ImGui::TableSetColumnIndex(2);
    if (differs) {
        float sz = ImGui::GetFrameHeight();
        ImGui::PushID(id);
        if (ImGui::InvisibleButton("reset", ImVec2(sz, sz))) r = true;
        bool hov = ImGui::IsItemHovered();
        reset_icon(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), hov);
        if (hov) ImGui::SetTooltip("Reset to default (R)");
        ImGui::PopID();
    }
    return r;
}

static bool differ(double a, double b, double eps) { return fabs(a - b) > eps; }

// A drag field (double-click or Ctrl+click types a value), clamped to [lo, hi] when they differ.
static bool drag(const char *id, double *v, float speed, double lo, double hi, const char *fmt, int flags = 0) {
    return ImGui::DragScalar(id, ImGuiDataType_Double, v, speed, lo < hi ? &lo : nullptr, lo < hi ? &hi : nullptr, fmt,
                             flags | (lo < hi ? ImGuiSliderFlags_AlwaysClamp : 0));
}

// ---- sections
// ---- keying a field (Blender: I over a property keys it). A field of an animatable group shows its state in its
// background, as Blender's state colours: green animated, yellow keyed on this frame, orange changed from what the
// keys give here (I would key the change). I over it keys its group at the playhead, Alt+I deletes that group's key
// there, Shift+Alt+I clears its keys (freecam.c sequencer_keys reads freecam_ui_key_hover).
static unsigned g_key_hover;                     // this frame's: the group of the keyable field under the mouse
static std::atomic<unsigned> g_key_hover_pub{0};  // the last laid-out frame's
extern "C" unsigned freecam_ui_key_hover(void) { return freecam_ui_visible() ? g_key_hover_pub.load() : 0; }

enum { AS_NONE, AS_ANIMATED, AS_KEYED, AS_CHANGED };
struct KeyState { FcEval ev; double sf; const FcShot *sh; };
static KeyState key_state() {
    KeyState k;
    k.sh = fc_player_target(&k.sf);
    fc_shot_eval(k.sh, k.sf, &k.ev);
    return k;
}
// The state of a field of `group` whose value is `live` where the keys give `keyed` (angles compare modulo 360).
static int anim_state(const KeyState &k, unsigned group, double live, double keyed, double tol, bool angle) {
    unsigned m = fc_group_channels(group);
    bool animated = false, here = false;
    double f = (double)lround(k.sf);
    for (int c = 0; c < FC_SHOT_CH; c++) {
        if (!(m >> c & 1) || !k.sh->ch[c].n) continue;
        animated = true;
        for (int i = 0; i < k.sh->ch[c].n; i++) here = here || k.sh->ch[c].k[i].f == f;
    }
    if (!animated) return AS_NONE;
    double d = live - keyed;
    if (angle) d = remainder(d, 360.0);
    if (fabs(d) > tol) return AS_CHANGED;
    return here ? AS_KEYED : AS_ANIMATED;
}
static int key_colors(int st) {   // pushed before the field; key_field pops them
    static const ImVec4 c[] = {{0, 0, 0, 0}, {0.20f, 0.42f, 0.20f, 1}, {0.55f, 0.48f, 0.08f, 1}, {0.68f, 0.36f, 0.08f, 1}};
    if (st == AS_NONE) return 0;
    ImVec4 b = c[st], h(b.x + 0.08f, b.y + 0.08f, b.z + 0.08f, 1), a(b.x + 0.14f, b.y + 0.14f, b.z + 0.14f, 1);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, b);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, h);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, a);
    return 3;
}
static void key_field(int pushed, unsigned group, const char *what) {
    ImGui::PopStyleColor(pushed);
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) return;
    g_key_hover = group;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && !ImGui::IsItemActive())
        ImGui::SetTooltip("I: key %s here\nAlt+I: delete its key here\nShift+Alt+I: clear its keys", what);
}

static void section_camera() {
    if (!begin_table("##camera", {"Flight speed", "Position X", "Roll (Z/C)", "FOV (+/-)", "From player"})) return;
    row("Freecam");
    bool on = freecam_on();
    if (ImGui::Checkbox("F3##on", &on)) freecam_toggle();
    row_reset("rs_on", false);
    row("Flight speed");
    double mul = freecam_fly_speed();
    if (drag("##speed", &mul, 0.01f, 0.01, 100, "x%.2f", ImGuiSliderFlags_Logarithmic)) freecam_set_fly_speed(mul);
    if (row_reset("rs_speed", differ(mul, 1, 1e-3))) freecam_set_fly_speed(1);
    FcPose p, g;
    freecam_get(&p);
    freecam_game_pose(&g);   // the defaults: where the game camera is, its FOV
    if (!fc_pose_valid(&p) && fc_pose_valid(&g)) p = g;   // no freecam pose yet: show the game camera's
    bool ch = false;
    static const char *const axis[3] = {"Position X", "Position Y", "Position Z"};
    static const char *const axis_id[3] = {"##px", "##py", "##pz"}, *const axis_rs[3] = {"rs_px", "rs_py", "rs_pz"};
    KeyState ks = key_state();
    for (int i = 0; i < 3; i++) {
        row(axis[i]);
        int kc = key_colors(anim_state(ks, FC_G_LOC, p.pos[i], ks.ev.pose.pos[i], 5e-3, false));
        ch |= drag(axis_id[i], &p.pos[i], 0.1f, 0, 0, "%.2f");
        key_field(kc, FC_G_LOC, "the location");
        if (row_reset(axis_rs[i], differ(p.pos[i], g.pos[i], 1e-2))) p.pos[i] = g.pos[i], ch = true;
    }
    row("Yaw");
    int kc = key_colors(anim_state(ks, FC_G_ROT, p.yaw, ks.ev.pose.yaw, 0.05, true));
    ch |= drag("##yaw", &p.yaw, 0.2f, 0, 0, "%.1f deg");
    key_field(kc, FC_G_ROT, "the rotation (yaw and pitch)");
    if (row_reset("rs_yaw", differ(p.yaw, g.yaw, 0.05))) p.yaw = g.yaw, ch = true;
    row("Pitch");
    kc = key_colors(anim_state(ks, FC_G_ROT, p.pitch, ks.ev.pose.pitch, 0.05, true));
    ch |= drag("##pitch", &p.pitch, 0.2f, -89, 89, "%.1f deg");
    key_field(kc, FC_G_ROT, "the rotation (yaw and pitch)");
    if (row_reset("rs_pitch", differ(p.pitch, g.pitch, 0.05))) p.pitch = g.pitch, ch = true;
    row("Roll (Z/C)");
    kc = key_colors(anim_state(ks, FC_G_ROLL, p.roll, ks.ev.pose.roll, 0.05, true));
    ch |= drag("##roll", &p.roll, 0.2f, 0, 0, "%.1f deg");
    key_field(kc, FC_G_ROLL, "the roll");
    if (row_reset("rs_roll", differ(p.roll, 0, 0.05))) p.roll = 0, ch = true;
    row("FOV (+/-)");
    kc = key_colors(anim_state(ks, FC_G_LENS, p.fov, ks.ev.pose.fov, 0.05, false));
    ch |= drag("##fov", &p.fov, 0.2f, 5, 120, "%.1f deg", 0);
    key_field(kc, FC_G_LENS, "the lens");
    double fov0 = g.fov >= 5 && g.fov <= 120 ? g.fov : 40;
    if (row_reset("rs_fov", differ(p.fov, fov0, 0.05))) p.fov = fov0, ch = true;
    row("Lens");
    if (p.fov >= 5 && p.fov <= 120) ImGui::TextDisabled("%.0f mm", 12.0 / tan(p.fov * M_PI / 360));   // 35 mm, 24 mm tall
    else ImGui::TextDisabled("-");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Focal length on 35 mm film");
    row_reset("rs_mm", false);
    // how far the player is: the game streams the world around them, so far from them it may show missing or coarse
    // models (the spec's milestone 2 decision); amber beyond 300 m
    row("From player");
    double pl[3];
    if (freecam_player_pos(pl)) {
        double d = sqrt((p.pos[0] - pl[0]) * (p.pos[0] - pl[0]) + (p.pos[1] - pl[1]) * (p.pos[1] - pl[1]) +
                        (p.pos[2] - pl[2]) * (p.pos[2] - pl[2]));
        if (d > 300) ImGui::TextColored(k_warn, "%.0f m", d);
        else ImGui::TextDisabled("%.0f m", d);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(d > 300 ? "Far from the player: the game loads the world around them,\nso it may show "
                                        "missing or coarse models here"
                                      : "The camera's distance from the player");
    } else {
        ImGui::TextDisabled("-");
    }
    row_reset("rs_dist", false);
    ImGui::EndTable();
    if (ch && fc_pose_valid(&p)) freecam_set(&p);
}

// The actor target's rows: its status ("Tracking", "Lost: last seen N m away", none picked) for the shot at the playhead
// when that shot looks at an actor (what a capture needs), else for the live freecam's; and Pick actor, which waits for
// a click on a character in the game picture (freecam_ui_layout pick_frame; Tab steps through those near the camera,
// Esc gives up). The cursor stays free: the click does not start mouse look.
static void actor_rows(FcAim &a, const KeyState &ks, bool &ch) {
    row("Actor");
    FcActorRef r = a.actor;
    const char *whose = "";
    if (fc_shot_has_actor(ks.sh)) {
        r = FcActorRef{ks.sh->actor, {ks.sh->actor_last[0], ks.sh->actor_last[1], ks.sh->actor_last[2]},
                       ks.sh->actor_live, ks.sh->actor_epoch};
        whose = "Shot: ";
    }
    FcPose p;
    freecam_get(&p);
    double d = sqrt((r.last[0] - p.pos[0]) * (r.last[0] - p.pos[0]) + (r.last[1] - p.pos[1]) * (r.last[1] - p.pos[1]) +
                    (r.last[2] - p.pos[2]) * (r.last[2] - p.pos[2]));
    if (freecam_pick_actor_state()) ImGui::TextColored(k_warn, "Click a character (Tab: next, Esc: cancel)");
    else if (!r.handle) ImGui::TextDisabled("%sNone picked", whose);
    else if (r.live) ImGui::Text("%sTracking", whose);
    else if (std::isfinite(d)) ImGui::TextColored(k_warn, "%sLost: last seen %.0f m away", whose, d);
    else ImGui::TextColored(k_warn, "%sLost", whose);
    if (ImGui::IsItemHovered() && r.handle && !r.live)
        ImGui::SetTooltip("The actor despawned, or a save or another map loaded: the camera looks at\nwhere it was "
                          "last seen. Pick the actor again to track it (a capture\nwaits for that).");
    row_reset("rs_actor", false);
    row("Pick");
    bool picking = freecam_pick_actor_state() != 0;
    if (ImGui::Button(picking ? "Cancel##pick" : "Pick actor")) {
        if (picking) freecam_pick_actor_end();
        else {
            if (ch) freecam_aim_set(&a), ch = false;   // the target combo changed this frame: keep it
            freecam_pick_actor_begin();
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Then click a character in the picture: the nearest to the click is "
                                                  "picked.\nTab steps through the characters near the camera, Esc stops.");
    row_reset("rs_pick", false);
}

// Look-at and orbit (spec section 8; freecam.c fly_aimed). The mode field keys the look-at channel (stepped): look-at
// keys its target, the other modes none; orbit's own keys are ordinary pose keys.
static void section_aim() {
    if (!begin_table("##aim", {"Distance", "Target", "Radius", "Damping", "Stick to surface"})) return;
    FcAim a;
    freecam_aim_get(&a);
    bool ch = false, point_edited = false;
    row("Mode");
    static const char *const modes[] = {"Free", "Look at", "Orbit"};
    KeyState ks = key_state();
    int live = a.mode == FC_MODE_LOOKAT ? a.target : FC_AIM_NONE;
    int kc = key_colors(anim_state(ks, FC_G_LOOKAT, live, ks.ev.lookat, 0.5, false));
    ch |= ImGui::Combo("##mode", &a.mode, modes, 3);
    key_field(kc, FC_G_LOOKAT, "the look-at");   // look at: turns to the target; orbit: mouse round and up, wheel in
    if (row_reset("rs_mode", a.mode != FC_MODE_FREE)) a.mode = FC_MODE_FREE, ch = true;
    row("Target");
    static const char *const targets[] = {"Player", "Point", "Actor"};
    static const int target_of[] = {FC_AIM_PLAYER, FC_AIM_POINT, FC_AIM_ACTOR};
    int t = a.target == FC_AIM_POINT ? 1 : a.target == FC_AIM_ACTOR ? 2 : 0;
    if (ImGui::Combo("##target", &t, targets, 3)) a.target = target_of[t], ch = true;
    if (row_reset("rs_target", a.target != FC_AIM_PLAYER)) a.target = FC_AIM_PLAYER, ch = true;
    if (a.target == FC_AIM_ACTOR) actor_rows(a, ks, ch);
    row("Damping");   // how slowly the aim catches up with the target: 0 rigid
    kc = key_colors(anim_state(ks, FC_G_DAMP, a.damping, ks.ev.damping, 0.005, false));
    ch |= drag("##damping", &a.damping, 0.005f, 0, 1, "%.2f");
    key_field(kc, FC_G_DAMP, "the damping");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && !ImGui::IsItemActive())
        ImGui::SetTooltip("How slowly the aim catches up with its target: 0 rigid, 1 trails by about a second\n"
                          "I: key the damping here\nAlt+I: delete its key here\nShift+Alt+I: clear its keys");
    if (row_reset("rs_damping", differ(a.damping, 0, 1e-4))) a.damping = 0, ch = true;
    if (a.target == FC_AIM_POINT) {
        row("Distance");
        if (drag("##pdist", &a.point_dist, 0.1f, 0.5, 10000, "%.1f m", ImGuiSliderFlags_Logarithmic)) ch = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far ahead Pick puts the point");
        if (row_reset("rs_pdist", differ(a.point_dist, FC_POINT_DIST, 1e-3))) a.point_dist = FC_POINT_DIST, ch = true;
        row("Point");
        bool pick = ImGui::Button("Pick");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The point the camera looks at now, Distance ahead");
        row_reset("rs_point", false);
        if (pick) {
            if (ch) freecam_aim_set(&a), ch = false;
            freecam_aim_pick();
            fc_player_point_changed();   // auto-key, as a gizmo drag let go
            freecam_aim_get(&a);
        }
        // the point's X, Y, Z with Plan 2's key state colours (I keys all three, FC_G_POINT); while the gizmo drags,
        // where it is now (it changes the point when let go: ui/freecam_ghosts.cpp freecam_gizmo_frame)
        static const char *const pt_label[3] = {"Point X", "Point Y", "Point Z"};
        static const char *const pt_id[3] = {"##ptx", "##pty", "##ptz"};
        static const char *const pt_rs[3] = {"rs_ptx", "rs_pty", "rs_ptz"};
        double shown[3];
        bool dragging = freecam_gizmo_dragging(shown) != 0;
        for (int i = 0; i < 3; i++) {
            row(pt_label[i]);
            double v = dragging ? shown[i] : a.point[i];
            kc = key_colors(anim_state(ks, FC_G_POINT, v, ks.ev.point[i], 5e-3, false));
            if (drag(pt_id[i], &v, 0.05f, 0, 0, "%.2f") && !dragging) a.point[i] = v, ch = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) point_edited = true;
            key_field(kc, FC_G_POINT, "the point (X, Y and Z)");
            row_reset(pt_rs[i], false);
        }
        row("Stick to surface");
        bool stick = freecam_gizmo_stick(-1) != 0;
        if (ImGui::Checkbox("##stick", &stick)) freecam_gizmo_stick(stick);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Dragging the point's ring in the picture puts it on the surface under the mouse\n"
                              "(the sky leaves it where it is; water and glass are not surfaces).\n"
                              "Off: it moves in the plane facing the camera. The arrows move it along X, Y, Z.");
        row_reset("rs_stick", false);
    }
    if (a.mode == FC_MODE_ORBIT) {
        row("Radius");
        if (drag("##radius", &a.radius, 0.1f, 1, 200, "%.1f m", ImGuiSliderFlags_Logarithmic)) ch = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The mouse wheel");
        row_reset("rs_radius", false);
        row("Height");
        if (drag("##oheight", &a.height, 0.05f, 0, 0, "%.1f m")) ch = true;
        row_reset("rs_oheight", false);
    }
    ImGui::EndTable();
    if (ch) freecam_aim_set(&a);
    if (point_edited) fc_player_point_changed();   // auto-key: one key (one undo step) per field edit
}

// The freecam's depth of field (spec section 7; vk_bokeh.c): in place of the menu's preset while on. Focus and
// strength key together (I over either).
static void section_dof() {
    if (!begin_table("##dof", {"Strength", "Focus"})) return;
    FcDof d;
    freecam_dof_get(&d);
    bool ch = false;
    row("On");
    bool on = d.on;
    if (ImGui::Checkbox("##dofon", &on)) d.on = on, ch = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Replaces the menu's depth of field while the freecam is on.\nThe blur starts at the focus "
                          "distance and grows behind it;\nnearer things stay sharp");
    if (row_reset("rs_dofon", d.on)) d.on = 0, ch = true;
    KeyState ks = key_state();
    row("Focus");
    int kc = key_colors(anim_state(ks, FC_G_DOF, d.focus, ks.ev.focus, 0.01, false));
    ch |= drag("##focus", &d.focus, 0.05f, 0.5, 5000, "%.1f m", ImGuiSliderFlags_Logarithmic);   // fc_math.h's range
    key_field(kc, FC_G_DOF, "the depth of field");
    if (row_reset("rs_focus", differ(d.focus, 10, 1e-3))) d.focus = 10, ch = true;
    row("Strength");
    kc = key_colors(anim_state(ks, FC_G_DOF, d.strength, ks.ev.dof, 0.005, false));
    ch |= drag("##dofstr", &d.strength, 0.005f, 0, 1, "%.2f");
    key_field(kc, FC_G_DOF, "the depth of field");
    if (row_reset("rs_dofstr", differ(d.strength, 0.5, 1e-3))) d.strength = 0.5, ch = true;
    ImGui::EndTable();
    if (ch) freecam_dof_set(&d);
}

// The time of day field's state: the sequence's own curve (FcSeq.time) on the sequence's frames, whatever the shot.
static int time_state(double live) {
    const FcCurve *c = &fc_doc()->seq.time;
    if (!c->n) return AS_NONE;
    double frame = fc_player()->frame, f = (double)lround(frame);
    bool here = false;
    for (int i = 0; i < c->n; i++) here = here || c->k[i].f == f;
    if (fabs(remainder(live - fc_curve_eval(c, frame), 1440.0)) > 0.5) return AS_CHANGED;
    return here ? AS_KEYED : AS_ANIMATED;
}

// h:mm or h (0 to 23, 0 to 59) to minutes of the day
static bool parse_hhmm(const char *t, double *min) {
    unsigned h = 0, m = 0;
    char extra;
    int n = sscanf(t, "%u:%u%c", &h, &m, &extra);
    if (n != 2 && !(n == 1 && !strchr(t, ':'))) return false;
    if (h > 23 || m > 59) return false;
    *min = h * 60.0 + m;
    return true;
}

// The time of day as hh:mm: dragged a game minute per pixel (wrapping through midnight), or typed as h:mm after a
// double-click or Ctrl+click, as the other drag fields. True with *v the new time when it changed.
static bool g_tod_typing;   // the time field is a text box; cleared when the panels hide (freecam_ui_layout)
static bool time_field(double *v) {
    bool &typing = g_tod_typing;
    static bool focus;
    static char text[8];
    if (typing) {
        if (focus) ImGui::SetKeyboardFocusHere(), focus = false;
        bool done = ImGui::InputText("##todtext", text, sizeof text,
                                     ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll |
                                         ImGuiInputTextFlags_CharsNoBlank);
        if (done || ImGui::IsItemDeactivated()) typing = false;
        return done && parse_hhmm(text, v);
    }
    unsigned m = (unsigned)floor(fmod(fmod(*v, 1440.0) + 1440.0, 1440.0)) % 1440;
    char fmt[8];
    snprintf(fmt, sizeof fmt, "%02u:%02u", m / 60, m % 60);   // no conversion in it: ImGui shows it as it is
    double x = *v;
    bool ch = ImGui::DragScalar("##tod", ImGuiDataType_Double, &x, 1.0f, nullptr, nullptr, fmt,
                                ImGuiSliderFlags_NoInput | ImGuiSliderFlags_NoRoundToFormat);
    bool ctrl_click = ImGui::IsItemActivated() && ImGui::GetIO().KeyCtrl;
    if (ImGui::IsItemHovered() && (ImGui::IsMouseDoubleClicked(0) || ctrl_click)) {
        snprintf(text, sizeof text, "%u:%02u", m / 60, m % 60);
        typing = focus = true;
        return false;
    }
    if (ch) *v = fmod(fmod(x, 1440.0) + 1440.0, 1440.0);
    return ch;
}

static void section_game() {
    if (!begin_table("##game", {"Game speed", "Time of day", "Lock time"})) return;
    row("Freeze");
    bool fr = freecam_frozen();
    if (ImGui::Checkbox("F5##freeze", &fr)) freecam_set_freeze(fr);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Stops the game. The time of day stops with it, unless it is locked\nor a sequence with "
                          "time of day keys plays; the clock is put back when the freecam turns off");
    if (row_reset("rs_freeze", freecam_frozen())) freecam_set_freeze(0);
    row("Game speed");
    double sp = freecam_game_speed();
    if (drag("##gspeed", &sp, 0.01f, 0.05, 2, "x%.2f")) freecam_set_speed(sp);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("F6 slower, F7 faster");
    if (row_reset("rs_gspeed", differ(sp, 1, 1e-3))) freecam_set_speed(1);
    row("Hide HUD");   // saved to xcx.ini, as the Interface rows
    bool hh = cfg_bool("XCX_FREECAM_HIDE_HUD") != 0;
    if (ImGui::Checkbox("##hidehud", &hh)) cfg_set("XCX_FREECAM_HIDE_HUD", hh ? "1" : "0"), cfg_save();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's HUD, minimap and prompts hide while the freecam is on, and so do its own menus and dialogue boxes (they share the HUD's UI root)");
    if (row_reset("rs_hidehud", !hh)) cfg_set("XCX_FREECAM_HIDE_HUD", "1"), cfg_save();
    // the time of day: the game thread writes it to the clock (freecam.c "Time of day"); the freecam turning off puts
    // the clock back to its time at entry
    row("Time of day");
    double now = freecam_time_now(), entry = freecam_time_entry();
    if (std::isfinite(now)) {
        int kc = key_colors(time_state(now));
        if (time_field(&now)) freecam_time_set(now);
        key_field(kc, FC_KEY_TIME, "the time of day");
    } else {
        ImGui::TextDisabled("-");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("No game clock to read (the title screen or a load).\nAfter a save loaded while the "
                              "freecam was on, turn the freecam off and on again");
    }
    if (row_reset("rs_tod", std::isfinite(now) && std::isfinite(entry) && fabs(remainder(now - entry, 1440.0)) > 0.5))
        freecam_time_set(entry);
    row("Lock time");
    bool lk = freecam_time_locked();
    ImGui::BeginDisabled(!std::isfinite(now));
    if (ImGui::Checkbox("##todlock", &lk)) freecam_time_lock(lk);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Stops the clock at this time; setting the time moves the lock.\nThe clock is put back to "
                          "its time at entry when the freecam turns off");
    if (row_reset("rs_todlock", lk)) freecam_time_lock(0);
    ImGui::EndTable();
}

static void section_file() {
    FcDoc *d = fc_doc();
    ImGui::TextWrapped("Sequence: %s%s", d->path[0] ? g_name : "(not saved)", fc_doc_dirty() ? " *" : "");
    begin_wrap();
    if (wbutton("New")) request(PEND_NEW);
    if (wbutton("Save")) save_as(g_name);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+S");
    if (wbutton("Load...")) ImGui::OpenPopup("load");
    float sa = button_w("Save as") + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - sa, ImGui::GetFontSize() * 4));
    ImGui::InputText("##name", g_name, sizeof g_name, ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_CallbackCharFilter,
                     [](ImGuiInputTextCallbackData *d) { return d->EventChar == '/' || d->EventChar == '\\' ? 1 : 0; });
    g_wrap_first = false;
    // a file name inside <profile>/freecam: no folders, nothing hidden or above it
    if (wbutton("Save as") && g_name[0] && g_name[0] != '.' && !strpbrk(g_name, "/\\")) save_as(g_name);
    static std::string del;   // the file a Delete click asks about (inline confirmation)
    if (ImGui::BeginPopup("load", ImGuiWindowFlags_NoNav)) {
        auto files = list_files();
        if (files.empty()) ImGui::TextDisabled("No sequences in %s", seq_dir().c_str());
        for (auto &f : files) {
            ImGui::PushID(f.c_str());
            if (del == f) {
                warn_text("Delete \"%s\" for good?", f.c_str());
                begin_wrap();
                if (wsmall("Delete")) {
                    std::string path = seq_dir() + "/" + f + ".json";
                    snprintf(g_status, sizeof g_status, remove(path.c_str()) == 0 ? "Deleted %s" : "Could not delete %s",
                             f.c_str());
                    del.clear();
                }
                if (wsmall("Cancel")) del.clear();
            } else {
                if (ImGui::Selectable(f.c_str(), false, ImGuiSelectableFlags_None,
                                      ImVec2(ImGui::CalcTextSize(f.c_str()).x + ImGui::GetFontSize() * 4, 0)))
                    ImGui::CloseCurrentPopup(), request(PEND_LOAD, f);
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete")) del = f;
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    } else {
        del.clear();
    }
    confirm_row();
    if (g_status[0]) ImGui::TextWrapped("%s", g_status);
}

static int g_rename = -1;
static char g_rename_buf[FC_NAME_MAX];

// The shot keys go into from now (fc_player_target: the clip under the playhead decides): the playhead moves into the
// shot's first clip unless it is in one already; a shot without clips is edited in Shot only (its own frames).
static void select_shot(int i) {
    FcSeq *s = &fc_doc()->seq;
    FcPlayer *pl = fc_player();
    if (i < 0 || i >= s->nshots) return;
    pl->sel_shot = i;
    int at = fc_seq_cut_at(s, pl->frame), first = -1;
    for (int c = 0; c < s->ncuts && first < 0; c++)
        if (s->cuts[c].shot == i) first = c;
    if (first < 0) pl->edit_shot = 1;
    else if (pl->edit_shot || at < 0 || s->cuts[at].shot != i) pl->edit_shot = 0, fc_player_goto(s->cuts[first].start);
}

static void select_cut(int c) {
    FcSeq *s = &fc_doc()->seq;
    FcPlayer *pl = fc_player();
    if (c < 0 || c >= s->ncuts) return;
    freecam_timeline_select_cut(c);
    pl->edit_shot = 0;
    if (s->cuts[c].shot >= 0 && s->cuts[c].shot < s->nshots) pl->sel_shot = s->cuts[c].shot;
    if (pl->frame < s->cuts[c].start || pl->frame >= s->cuts[c].end) fc_player_goto(s->cuts[c].start);
}

// The selected clip: its name (empty: its shot's), its shot, where it starts and ends. A drag of a number is one undo
// step however long it lasts.
static void section_cut() {
    FcSeq *s = &fc_doc()->seq;
    int c = freecam_timeline_sel_cut();
    if (c < 0 || c >= s->ncuts) return;
    ImGui::SeparatorText("Selected cut");
    const FcCut k = s->cuts[c];
    const char *shot_name = k.shot >= 0 && k.shot < s->nshots ? s->shots[k.shot].name : "";
    if (!begin_table("##cut", {"First frame", "Last frame"})) return;
    static char name[FC_NAME_MAX];
    static bool naming = false, began = false;
    if (!naming) snprintf(name, sizeof name, "%s", k.name);
    row("Name");
    ImGui::InputTextWithHint("##cutname", shot_name, name, sizeof name);
    naming = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && strcmp(name, k.name)) {
        fc_doc_edit_begin();
        snprintf(fc_doc()->seq.cuts[c].name, FC_NAME_MAX, "%s", name);
    }
    row_reset("rs_cutname", false);
    row("Shot");
    if (ImGui::BeginCombo("##cutshot", shot_name)) {
        for (int i = 0; i < s->nshots; i++) {
            ImGui::PushID(i);
            if (ImGui::Selectable(s->shots[i].name, i == k.shot) && i != k.shot) {
                fc_doc_edit_begin();
                fc_doc()->seq.cuts[c].shot = i;
                fc_player()->sel_shot = i;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    row_reset("rs_cutshot", false);
    // the numbers: a change trims the clip within its neighbours and the range (fc_seq_cut_trim)
    auto number = [&](const char *label, const char *id, int v, int lo, int right, int base) {
        row(label);
        int was = v;
        bool changed = ImGui::DragInt(id, &v, 0.2f, lo, INT_MAX, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemActivated()) began = false;
        if (changed && v != was) {
            if (!began) fc_doc_edit_begin(), began = true;
            fc_seq_cut_trim(&fc_doc()->seq, c, right, base + v);
        }
        row_reset(id, false);
    };
    number("First frame", "##cutstart", k.start, s->start, 0, 0);
    number("Last frame", "##cutlast", k.end - 1, k.start, 1, 1);
    number("Length", "##cutlen", k.end - k.start, 1, 1, k.start);
    ImGui::EndTable();
    begin_wrap();
    if (wbutton("Delete cut")) {
        fc_doc_edit_begin();
        fc_seq_delete_cut(&fc_doc()->seq, c);
        freecam_timeline_select_cut(-1);
    }
}

static void section_shots() {
    FcSeq *s = &fc_doc()->seq;
    FcPlayer *pl = fc_player();
    double sf;
    const FcShot *cur = fc_player_target(&sf);
    for (int i = 0; i < s->nshots; i++) {
        int cuts = 0;
        for (int k = 0; k < s->ncuts; k++) cuts += s->cuts[k].shot == i;
        char label[FC_NAME_MAX + 40];
        snprintf(label, sizeof label, "%s  (%d cut%s)##shot%d", s->shots[i].name, cuts, cuts == 1 ? "" : "s", i);
        if (g_rename == i) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##rename", g_rename_buf, sizeof g_rename_buf, ImGuiInputTextFlags_EnterReturnsTrue) ||
                ImGui::IsItemDeactivated()) {
                if (g_rename_buf[0] && strcmp(g_rename_buf, s->shots[i].name)) {
                    fc_doc_edit_begin();
                    snprintf(fc_doc()->seq.shots[i].name, FC_NAME_MAX, "%s", g_rename_buf);
                }
                g_rename = -1;
            }
        } else if (ImGui::Selectable(label, cur == &s->shots[i])) {
            select_shot(i);
        }
        // its clips, indented: name, first and last frame, length; a click selects one and puts the playhead in it
        for (int c = 0; c < s->ncuts; c++) {
            const FcCut &k = s->cuts[c];
            if (k.shot != i) continue;
            char cl[FC_NAME_MAX + 64];
            snprintf(cl, sizeof cl, "%s   %d-%d  (%d)##cut%d", k.name[0] ? k.name : s->shots[i].name, k.start, k.end - 1,
                     k.end - k.start, c);
            ImGui::Indent();
            if (ImGui::Selectable(cl, freecam_timeline_sel_cut() == c)) select_cut(c);
            ImGui::Unindent();
        }
    }
    begin_wrap();
    if (wbutton("Add shot")) {
        fc_doc_edit_begin();
        char name[32];
        snprintf(name, sizeof name, "Shot %d", fc_doc()->seq.nshots + 1);
        select_shot(fc_seq_add_shot(&fc_doc()->seq, name));   // no clip yet: edited in Shot only
    }
    int sel = pl->sel_shot;
    if (wbutton("Rename") && sel >= 0 && sel < s->nshots) {
        g_rename = sel;
        snprintf(g_rename_buf, sizeof g_rename_buf, "%s", s->shots[sel].name);
    }
    if (wbutton("Duplicate") && sel >= 0 && sel < s->nshots)
        fc_doc_edit_begin(), select_shot(fc_seq_dup_shot(&fc_doc()->seq, sel));
    static int confirm_delete = -1;   // an inline row, not a modal (see confirm_row)
    static int confirm_n = 0;         // the shot count it was asked with: an undo or add in between drops it
    if (confirm_delete >= 0 && confirm_n != s->nshots) confirm_delete = -1;
    ImGui::BeginDisabled(s->nshots < 2);
    if (wbutton("Delete")) confirm_delete = sel, confirm_n = s->nshots;
    ImGui::EndDisabled();
    // with the shot buttons, ahead of the delete confirmation's row (that row wraps its own buttons)
    if (wbutton("Cut at playhead")) {
        int f = (int)floor(pl->frame);
        if (sel >= 0 && sel < s->nshots && f >= s->start && f < s->end) {
            fc_doc_edit_begin();
            freecam_timeline_select_cut(fc_seq_blade(&fc_doc()->seq, f, sel));
            pl->edit_shot = 0;
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Ctrl+B over the timeline: a clip of the selected shot from the playhead\n"
                          "(splitting the clip there, or filling the gap up to the next one)");
    if (confirm_delete >= 0 && confirm_delete < s->nshots && s->nshots > 1) {
        warn_text("Delete \"%s\" and its cuts?", s->shots[confirm_delete].name);
        begin_wrap();
        if (wsmall("Delete##yes")) {
            fc_doc_edit_begin();
            fc_seq_delete_shot(&fc_doc()->seq, confirm_delete);
            pl->sel_shot = 0, confirm_delete = -1;
            freecam_timeline_select_cut(-1);   // its clips went with it: the indices moved
        }
        if (wsmall("Cancel##del")) confirm_delete = -1;
    } else {
        confirm_delete = -1;
    }
    section_cut();
}

static const char *const ch_label[FC_SHOT_CH] = {"Location X", "Location Y", "Location Z", "Rotation W", "Rotation X",
                                                 "Rotation Y", "Rotation Z", "Roll", "FOV", "Focus", "DoF", "Look-at", "Damping", "Point X", "Point Y", "Point Z"};

static void insert_buttons();
static bool g_kf_live;   // the Selected key's frame field is being edited: its move is previewed
extern "C" int freecam_ui_key_frame_live(void) { return g_kf_live; }
static void section_key() {
    insert_buttons();
    double sf;
    const FcShot *sh = fc_player_target(&sf);
    const FcKey *key = nullptr;
    int chn = -1;
    auto find = [&]() {   // the first selected key (again after a previewed move re-sorted the keys)
        key = nullptr;
        for (int c = 0; c < FC_SHOT_CH && !key; c++)
            for (int i = 0; i < sh->ch[c].n; i++)
                if (sh->ch[c].k[i].sel) { key = &sh->ch[c].k[i], chn = c; break; }
    };
    find();
    if (!key) {
        ImGui::TextDisabled("No key selected");
        return;
    }
    ImGui::TextWrapped("%s: %.3f", ch_label[chn], key->v);
    static const char *const interp[] = {"Constant", "Linear", "Bezier"};
    static const char *const ease[] = {"No easing", "Ease in", "Ease out", "Ease in-out"};
    static const char *const handles[] = {"Auto clamped", "Auto", "Vector", "Aligned", "Free"};
    if (!begin_table("##key", {"Interpolation", "Constant speed"})) return;
    // its frame (the shot's): a new frame moves every selected key by as much, shown live while dragged or typed
    // (fc_edit's preview, as the Graph Editor's G) and recorded as one undo step when the edit ends
    static int kf, kf_from;
    if (!g_kf_live) kf = (int)lround(key->f);
    row("Frame");
    ImGui::DragInt("##keyframe", &kf, 0.2f, -100000, 100000, "%d");
    if (ImGui::IsItemActivated() && !g_kf_live) fc_edit_snapshot(), kf_from = (int)lround(key->f), g_kf_live = true;
    if (g_kf_live) {
        fc_edit_restore();
        if (!ImGui::IsItemActive()) {   // ended: the move made once more, recorded
            if (kf != kf_from) fc_edit_move(kf - kf_from);
            g_kf_live = false;
        } else if (kf != kf_from) {
            fc_edit_preview(1);
            fc_edit_move(kf - kf_from);
            fc_edit_preview(0);
        }
        sh = fc_player_target(&sf);
        find();
        if (!key) {   // cannot happen while the move keeps the selection; the table still ends
            ImGui::EndTable();
            return;
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("G over the timeline");
    row_reset("rs_keyframe", false);
    int v = key->interp;
    row("Interpolation");
    if (ImGui::Combo("##interp", &v, interp, 3)) fc_edit_set_interp(v);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("T over the timeline");
    row_reset("rs_interp", false);
    v = key->ease;
    row("Easing");
    if (ImGui::Combo("##ease", &v, ease, 4)) fc_edit_set_ease(v);
    row_reset("rs_ease", false);
    v = key->htr;
    row("Handles");
    if (ImGui::Combo("##handles", &v, handles, 5)) fc_edit_set_handles(v);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("V over the timeline");
    row_reset("rs_handles", false);
    if (chn >= FC_LOC_X && chn <= FC_LOC_Z) {   // the location's segment after it at an even speed
        const FcCurve *x = &sh->ch[FC_LOC_X];
        bool cs = false;
        for (int i = 0; i < x->n; i++)
            if (x->k[i].f == key->f) cs = x->k[i].const_speed != 0;
        row("Constant speed");
        if (ImGui::Checkbox("##constspeed", &cs)) fc_edit_set_const_speed(cs);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The camera moves at an even speed to the next location key");
        row_reset("rs_constspeed", false);
    }
    ImGui::EndTable();
}

// Insert a key of one group at the playhead (I keys them all), as Blender's I menu offers.
static void insert_buttons() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Insert key:");
    begin_wrap();
    g_wrap_first = false;
    static const struct { const char *label; unsigned groups; } k[] = {
        {"All (I)##ik", FC_G_POSE}, {"Location##ik", FC_G_LOC}, {"Rotation##ik", FC_G_ROT}, {"Roll##ik", FC_G_ROLL},
        {"Lens##ik", FC_G_LENS}};
    for (const auto &b : k)
        if (wsmall(b.label)) fc_player_insert(b.groups);
}

static void section_markers() {
    FcSeq *s = &fc_doc()->seq;
    if (!s->nmarkers) ImGui::TextWrapped("No markers (M over the timeline adds one at the playhead)");
    for (int i = 0; i < s->nmarkers; i++) {
        char label[FC_NAME_MAX + 24];
        snprintf(label, sizeof label, "%5d  %s##m%d", s->markers[i].frame, s->markers[i].name, i);
        if (ImGui::Selectable(label)) fc_player_goto(s->markers[i].frame);
    }
}

// The interface: the UI scale (applied when the drag ends, so the panel does not resize under the mouse), docking,
// hiding during playback, the path and ghosts in the picture (ui/freecam_ghosts.cpp). Saved to xcx.ini.
static void section_interface() {
    if (!begin_table("##iface", {"Hide while playing", "Other shots' paths", "Marker interval"})) return;
    static double scale = -1;
    if (scale < 0 || !ImGui::IsAnyItemActive()) scale = user_scale();
    row("UI scale");
    drag("##uiscale", &scale, 0.005f, 0.2, 2.0, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        char v[16];
        snprintf(v, sizeof v, "%.2f", scale);
        cfg_set("XCX_FREECAM_UI_SCALE", v);
        cfg_save();
    }
    if (row_reset("rs_uiscale", differ(user_scale(), 1, 1e-3))) cfg_set("XCX_FREECAM_UI_SCALE", "1"), cfg_save();
    row("Docked");
    bool dk = docked();
    if (ImGui::Checkbox("##dock", &dk)) cfg_set("XCX_FREECAM_DOCK", dk ? "1" : "0"), cfg_save();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game picture moves to the top-left, the panels take the rest");
    row_reset("rs_dock", false);
    row("Hide while playing");
    bool hp = cfg_bool("XCX_FREECAM_HIDE_UI_PLAY") != 0;
    if (ImGui::Checkbox("##hideplay", &hp)) cfg_set("XCX_FREECAM_HIDE_UI_PLAY", hp ? "1" : "0"), cfg_save();
    row_reset("rs_hideplay", false);
    row("Path and ghosts");
    bool gh = cfg_bool("XCX_FREECAM_GHOSTS") != 0;
    if (ImGui::Checkbox("##ghosts", &gh)) cfg_set("XCX_FREECAM_GHOSTS", gh ? "1" : "0"), cfg_save();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The sequence's path and a camera at each key of the edited shot, while nothing plays");
    row_reset("rs_ghosts", false);
    row("Other shots' paths");
    bool go = cfg_bool("XCX_FREECAM_GHOSTS_OTHERS") != 0;
    if (ImGui::Checkbox("##ghostsothers", &go)) cfg_set("XCX_FREECAM_GHOSTS_OTHERS", go ? "1" : "0"), cfg_save();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The paths of the shots not being edited, dimmed");
    row_reset("rs_ghostsothers", false);
    row("Marker interval");
    static double mi = -1;
    if (mi < 0 || !ImGui::IsAnyItemActive()) mi = cfg_double("XCX_FREECAM_MARKER_INTERVAL");
    drag("##markerinterval", &mi, 0.01f, 0.1, 5, "%.2f s");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        char v[16];
        snprintf(v, sizeof v, "%.2f", mi);
        cfg_set("XCX_FREECAM_MARKER_INTERVAL", v);
        cfg_save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Seconds between the small cameras along the path, turned as playback aims there");
    if (row_reset("rs_markerinterval", differ(cfg_double("XCX_FREECAM_MARKER_INTERVAL"), 0.5, 1e-3)))
        cfg_set("XCX_FREECAM_MARKER_INTERVAL", "0.5"), cfg_save();
    ImGui::EndTable();
}

static void properties(int w, int h, float sc, float rw) {
    float pw = rw - 2 * pad(sc);
    ImGui::SetNextWindowPos(ImVec2(w - pw - pad(sc), pad(sc)), ImGuiCond_Always);
    // docked: the whole right column; else above the timeline so they do not overlap
    float ph = docked() ? h - 2 * pad(sc) : h - timeline_h(h, sc) - 3 * pad(sc);
    ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.85f);
    if (ImGui::Begin("Freecam", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoNav)) {
        ImGui::PushItemWidth(-FLT_MIN);
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) section_camera();
        if (ImGui::CollapsingHeader("Look at and orbit", ImGuiTreeNodeFlags_DefaultOpen)) section_aim();
        if (ImGui::CollapsingHeader("Depth of field", ImGuiTreeNodeFlags_DefaultOpen)) section_dof();
        if (ImGui::CollapsingHeader("Game", ImGuiTreeNodeFlags_DefaultOpen)) section_game();
        if (ImGui::CollapsingHeader("Sequence", ImGuiTreeNodeFlags_DefaultOpen)) section_file();
        if (ImGui::CollapsingHeader("Shots", ImGuiTreeNodeFlags_DefaultOpen)) section_shots();
        if (ImGui::CollapsingHeader("Selected key", ImGuiTreeNodeFlags_DefaultOpen)) section_key();
        if (ImGui::CollapsingHeader("Markers")) section_markers();
        if (ImGui::CollapsingHeader("Interface")) section_interface();
        ImGui::PopItemWidth();
        ImGui::TextWrapped("F4 hides the panels. Hold the right mouse button in the view to look.");
    }
    ImGui::End();
}

static void set_text_input(int on) {   // on for as long as the panels show: switching it as a field starts editing
                                       // flipped the window's focus on some input methods and ended the edit
    if (on == g_text_on) return;
    g_text_on = on;
    gfx_window_sdl_text_input(on);
}

// ---- layout checks (XCX_FREECAM_UI_CHECK=1, or the UI test): every item of the freecam's windows whose box reaches
// past its window's visible area, from ImGui's item hooks (ui/menu.cpp calls freecam_ui_item_*), logged once each.
struct Overflow { char label[96]; char window[32]; float by; int frames, last; bool logged; };
static const int k_over_frames = 3;
static std::unordered_map<ImGuiID, Overflow> g_over;
static bool g_check;
static int g_check_found;

static bool ours(const ImGuiWindow *w) {
    if (w && (w->Flags & ImGuiWindowFlags_Popup) && w->ParentWindow) w = w->ParentWindow;   // their pop-ups (V, T, Load)
    return w && (!strncmp(w->Name, "Freecam", 7) || !strncmp(w->Name, "Timeline", 8));
}

static bool g_itest_on;                                 // the input test: where each labelled item is
static std::unordered_map<ImGuiID, ImRect> g_id_rect;
static std::unordered_map<std::string, ImRect> g_label_rect;
static std::unordered_map<ImGuiID, std::string> g_id_label;

void freecam_ui_item_add(ImGuiContext *ctx, ImGuiID id, const ImRect &bb) {
    if (g_itest_on && id && ours(ctx->CurrentWindow)) g_id_rect[id] = bb;
    if (!g_check || !id) return;
    const ImGuiWindow *w = ctx->CurrentWindow;
    if (!ours(w) || bb.GetWidth() <= 0) return;
    ImRect clip = w->InnerClipRect;
    // an item that starts inside the visible area and runs past its edge; the window's own scrollbar and title bar lie
    // outside it and are no overflow
    if (bb.Min.x >= clip.Max.x - 1 || bb.Max.x <= clip.Min.x + 1) return;
    if (bb.Max.y <= clip.Min.y || bb.Min.y >= clip.Max.y) return;   // the title bar (above it) is the window's own
    // the window's own items (its move and focus area span the whole window, scrollbar included)
    if (id == w->ID || id == w->MoveId || (bb.Min.x <= w->Pos.x + 1 && bb.Max.x >= w->Pos.x + w->Size.x - 1)) return;
    float by = std::max(bb.Max.x - clip.Max.x, clip.Min.x - bb.Min.x);
    if (by <= 1.0f) return;
    Overflow &o = g_over[id];
    if (!o.window[0]) snprintf(o.window, sizeof o.window, "%.31s", w->Name);
    o.by = std::max(o.by, by);
    o.frames = o.last == ctx->FrameCount - 1 ? o.frames + 1 : 1;   // consecutive frames
    o.last = ctx->FrameCount;
}

void freecam_ui_item_info(ImGuiContext *, ImGuiID id, const char *label) {
    if (g_itest_on && label) {
        auto r = g_id_rect.find(id);
        if (r != g_id_rect.end()) g_label_rect[label] = r->second, g_id_label[id] = label;
    }
    if (!g_check || !label) return;
    auto it = g_over.find(id);
    if (it != g_over.end() && !it->second.label[0]) snprintf(it->second.label, sizeof it->second.label, "%s", label);
}

static void check_frame() {
    ImGuiContext &g = *GImGui;
#ifdef IMGUI_ENABLE_TEST_ENGINE
    g.TestEngineHookItems = true;
#endif
    if (!g_check) return;
    for (auto &kv : g_over) {
        Overflow &o = kv.second;
        if (o.logged || o.frames < k_over_frames) continue;
        o.logged = true;
        g_check_found++;
        rt_log("freecam ui: \"%s\" sticks out of %s by %.0f px (window %.0fx%.0f, UI scale %.2f)",
               o.label[0] ? o.label : "(unlabelled)", o.window, o.by, g.IO.DisplaySize.x, g.IO.DisplaySize.y,
               user_scale());
    }
}

// ---- the UI test (XCX_FREECAM_UI_TEST=<frame>[:<frames per shot>], XCX_FREECAM_UI_TEST_DIR): from that presented
// frame the panels show over whatever the game shows (the title screen will do) with a sample sequence, a screenshot
// is taken at each UI scale of k_test_scales, the overflow check runs, and then the game closes.
static const float k_test_scales[] = {0.2f, 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
static struct { bool parsed; uint64_t at, per; int step; } g_test;
static char g_test_shot[600];

static void test_sample_doc() {
    fc_doc_new(30, 0, 600);
    FcSeq *s = &fc_doc()->seq;
    for (int f = 0; f <= 180; f += 90) {
        FcPose p = {{(double)f, 20, 7000}, f * 0.5, -5, 0, 40 + f * 0.1};
        fc_shot_key(&s->shots[0], f, &p, FC_G_POSE);
    }
    fc_seq_add_shot(s, "A shot with a long name to wrap");
    s = &fc_doc()->seq;   // add_shot reallocated the shots
    FcPose q = {{0, 0, 0}, 0, 0, 0, 35};
    fc_shot_key(&s->shots[1], 0, &q, FC_G_POSE);
    fc_seq_cut_set(s, 0, 0, 300);
    fc_seq_add_cut(s, (FcCut){300, 600, 1, 0, ""});
    fc_curve_insert(&s->time, 0, 1000), fc_curve_insert(&s->time, 400, 1200);
    fc_seq_add_marker(s, 120, "reveal");
    fc_seq_touch(s);
    s->shots[0].ch[FC_LOC_X].k[1].sel = 1;
    fc_player_goto(137);
    FcAim a;   // look at a point: the Look-at section's longest form (Point X/Y/Z, Stick to surface)
    freecam_aim_get(&a);
    a.mode = FC_MODE_LOOKAT, a.target = FC_AIM_POINT, a.point[0] = 1, a.point[1] = 2, a.point[2] = 3;
    freecam_aim_set(&a);
    snprintf(g_status, sizeof g_status, "Could not load an example sequence: a deliberately long message to wrap");
    g_confirm = true, g_pending = PEND_NEW;   // the discard row, to check that it fits
}

static void test_frame(uint64_t frame) {
    if (!g_test.parsed) {
        g_test.parsed = true;
        const char *e = test_key("XCX_FREECAM_UI_TEST");
        if (e && *e) {
            g_test.at = strtoull(e, nullptr, 10);
            const char *c = strchr(e, ':');
            g_test.per = c ? strtoull(c + 1, nullptr, 10) : 45;
            if (g_test.per < 10) g_test.per = 10;
        }
    }
    g_test_shot[0] = 0;
    if (!g_test.at || frame < g_test.at) return;
    const int ns = (int)(sizeof k_test_scales / sizeof *k_test_scales), n = 2 * ns;   // dope sheet, then graph
    if (!g_test_force.load()) {
        g_test_force.store(1), g_check = true;
        test_sample_doc();
        rt_log("freecam ui test: from frame %llu, %d pictures, %llu frames each", (unsigned long long)frame, n,
               (unsigned long long)g_test.per);
    }
    if (g_test.step >= n) return;
    *freecam_timeline_graph() = g_test.step >= ns;
    float scale = k_test_scales[g_test.step % ns];
    char v[16];
    snprintf(v, sizeof v, "%.2f", scale);
    cfg_set("XCX_FREECAM_UI_SCALE", v);
    if (frame >= g_test.at + g_test.per * (uint64_t)(g_test.step + 1)) {
        const char *dir = test_key("XCX_FREECAM_UI_TEST_DIR");
        ImVec2 ds = ImGui::GetIO().DisplaySize;
        snprintf(g_test_shot, sizeof g_test_shot, "%s/freecam-ui-%.0fx%.0f-s%.2f%s.png", dir && *dir ? dir : ".", ds.x,
                 ds.y, scale, g_test.step >= ns ? "-graph" : "");
        if (++g_test.step == n) {
            rt_log("freecam ui test: done, %d overflowing item(s)", g_check_found);
            gfx_window_request_close();
        }
    }
}

extern "C" const char *freecam_ui_test_shot(void) { return g_test_shot[0] ? g_test_shot : nullptr; }

// ---- the input test (XCX_FREECAM_INPUT_TEST=<frame>, or "world": 20 s into the world with the freecam on, for a run
// that loads a save with tools/input/load_save_fast.txt): from that presented frame, SDL events pushed into the window's
// own queue (the path a real mouse and keyboard take: gfx_window_sdl.c, input_sdl.c, ui/menu_sdl.cpp) click, type into
// and play the panels, and each step checks what came of it: a field takes typing, keeps it across a window focus flip,
// and still takes it after playback hid and showed the panels. Logs "freecam input test: done, N failure(s)", quits.
struct IStep { int wait; char op; const char *s; double v; };
static const IStep k_isteps[] = {
    {30, 'S', nullptr, 0},                              // set up: the sample sequence, panels hidden while playing
    {60, 'O', nullptr, 0},                              // in the world: the freecam on
    // Pick actor and its Cancel, each by a click (world only)
    {2, '!', nullptr, FC_AIM_ACTOR}, {10, 'C', "Pick actor", 0}, {10, '?', nullptr, 1}, {10, 'C', "Cancel##pick", 0},
    {10, '?', nullptr, 0}, {2, '!', nullptr, FC_AIM_PLAYER},
    {10, 'D', "##speed", 0}, {10, 'A', "##speed", 1},   // double-click a drag field: it takes typing
    {2, 'F', nullptr, 0}, {10, 'A', "##speed", 1},      // a window focus flip (input methods) keeps the edit
    {2, 'T', "2", 0}, {2, 'K', nullptr, SDL_SCANCODE_RETURN}, {14, 'V', "speed", 2},
    {5, 'C', "Play##play", 0}, {30, 'H', nullptr, 0},   // play from the timeline: the panels hide
    {2, 'M', nullptr, 0}, {10, 'M', nullptr, 0},        // the mouse moves while they are hidden (the cursor captures)
    {5, 'K', nullptr, SDL_SCANCODE_SPACE}, {8, 'P', nullptr, 0},   // pause (the test stops the player itself: the
                                                        // freecam's own keys run only with the freecam on)
    {20, 'D', "##speed", 0}, {10, 'A', "##speed", 1},   // the same field again
    {2, 'T', "3", 0}, {2, 'K', nullptr, SDL_SCANCODE_RETURN}, {14, 'V', "speed", 3},
    {5, 'C', "##name", 0}, {10, 'A', "##name", 1},      // a text field
    {2, 'T', "xyz", 0}, {2, 'K', nullptr, SDL_SCANCODE_RETURN}, {14, 'N', "xyz", 0},
    {5, 'C', "Play##play", 0}, {20, 'K', nullptr, SDL_SCANCODE_SPACE}, {8, 'P', nullptr, 0},   // again, by Space
    {20, 'D', "##fov", 0}, {10, 'A', "##fov", 1}, {2, 'K', nullptr, SDL_SCANCODE_ESCAPE}, {14, 'A', "##fov", 0}, {2, 'G', nullptr, 0},
    // the Graph Editor: Tab over the timeline shows it; a lens key dragged up rises in value at its frame; T and a
    // click on Linear set its interpolation; Tab goes back to the dope sheet
    {2, 'x', nullptr, 0}, {10, 'W', "##frame", 0}, {2, 'K', nullptr, SDL_SCANCODE_TAB}, {14, 'y', nullptr, 1},
    {2, 's', nullptr, FC_FOV}, {20, 'q', nullptr, 1}, {4, 'm', nullptr, -30}, {4, 'm', nullptr, -60}, {4, 'e', nullptr, 0}, {10, 'f', nullptr, 1},
    {2, 'K', nullptr, SDL_SCANCODE_T}, {14, 'C', "Linear", 0}, {10, 'i', nullptr, 1},
    // with that key selected: S and a typed 2 doubles its handles' lengths (aligned handles may also turn into line); G, Y and a typed -3 lowers it by exactly 3 at the
    // same frame; G and a typed 5 moves it 5 frames later at the same value
    {6, 'k', nullptr, 1}, {6, 'j', nullptr, 1},
    {4, 'K', nullptr, SDL_SCANCODE_S}, {8, 'K', nullptr, SDL_SCANCODE_2}, {8, 'K', nullptr, SDL_SCANCODE_RETURN},
    {12, 'J', nullptr, 1},
    {4, 'K', nullptr, SDL_SCANCODE_G}, {8, 'K', nullptr, SDL_SCANCODE_Y}, {8, 'K', nullptr, SDL_SCANCODE_MINUS},
    {8, 'K', nullptr, SDL_SCANCODE_3}, {8, 'K', nullptr, SDL_SCANCODE_RETURN}, {12, 'L', nullptr, 1},
    // (Right during it leaves the playhead where it is: the global keys wait while a transform is live)
    {4, 'K', nullptr, SDL_SCANCODE_G}, {4, 'a', nullptr, 0}, {4, 'K', nullptr, SDL_SCANCODE_RIGHT}, {8, 'b', nullptr, 0},
    {2, 'K', nullptr, SDL_SCANCODE_5}, {8, 'K', nullptr, SDL_SCANCODE_RETURN},
    {12, 'B', nullptr, 1},
    // a box around lens key 2's right handle alone (its handles show while the key is selected): the handle is
    // selected, the key and its left handle not (one side of a key, for S)
    {4, 'c', nullptr, 2}, {10, 'h', nullptr, 2}, {14, 'l', nullptr, 2},
    {2, 's', nullptr, -1}, {2, 'W', "##frame", 0}, {4, 'K', nullptr, SDL_SCANCODE_TAB}, {14, 'y', nullptr, 0},
    // the cuts track (sample: Shot 1 [0, 300), the long-named shot [300, 600)): the first clip's end dragged left;
    // the second clip's start dragged far left stops at it; Ctrl+B at the playhead adds a cut; Delete removes it
    {2, 'x', nullptr, 0}, {10, 'u', "right", 0}, {4, 'w', nullptr, -60}, {4, 'w', nullptr, -80}, {4, 'v', nullptr, 0},
    {10, 'E', nullptr, 0},
    {4, 'u', "left", 1}, {4, 'w', nullptr, -150}, {4, 'w', nullptr, -300}, {4, 'v', nullptr, 0}, {10, 'R', nullptr, 0},
    {4, 'u', "body", 0}, {4, 'v', nullptr, 0}, {10, 'n', nullptr, 2},
    {4, '[', nullptr, SDL_SCANCODE_LCTRL}, {4, 'K', nullptr, SDL_SCANCODE_B}, {8, ']', nullptr, SDL_SCANCODE_LCTRL},
    {10, 'I', nullptr, 0}, {4, 'K', nullptr, SDL_SCANCODE_DELETE}, {12, 'n', nullptr, 2},
    // the playhead sticks to a clip's first frame and leaves it past a few pixels; nothing pulls it in
    {2, 'x', nullptr, 0}, {4, 'p', nullptr, 0},
    // I over the FOV field keys the lens alone at the playhead; Alt+I there deletes that key (world only: the
    // sequencer's keys run with the freecam on)
    {2, 'x', nullptr, 0}, {4, 'W', "##fov", 0}, {10, 'K', nullptr, SDL_SCANCODE_I}, {10, 'Y', nullptr, 1},
    {2, '[', nullptr, SDL_SCANCODE_LALT}, {4, 'K', nullptr, SDL_SCANCODE_I}, {8, ']', nullptr, SDL_SCANCODE_LALT},
    {6, 'Y', nullptr, 0},
    // the Shots section (Camera and Game folded to have it in view): clip 0 selected by a click on it, its length typed,
    // then its name
    {4, 'C', "Camera", 0}, {4, 'C', "Game", 0}, {10, 'u', "body", 0}, {4, 'v', nullptr, 0},
    {14, 'D', "##cutlen", 0}, {10, 'A', "##cutlen", 1}, {2, 'T', "50", 0}, {2, 'K', nullptr, SDL_SCANCODE_RETURN},
    {14, 'o', nullptr, 50},
    {4, 'C', "##cutname", 0}, {10, 'A', "##cutname", 1}, {2, 'T', "Wide", 0}, {2, 'K', nullptr, SDL_SCANCODE_RETURN},
    {14, 'r', "Wide", 0}, {4, 'C', "Camera", 0}, {4, 'C', "Game", 0}, {4, 'X', nullptr, 0},   // and the panel's top
    {2, 'U', nullptr, 1.5}, {20, 'W', "##gspeed", 0}, {60, 'Z', nullptr, 0},   // a tooltip takes the UI scale
    {2, 'U', nullptr, 1}, {10, 'Q', nullptr, 0},
};
static struct {
    bool parsed, world;
    uint64_t at, next, up_at;
    int step, fails, up;
    ImGuiID active;
    bool text;
    ImVec2 press;      // where 'q' pressed, window units
    double key_v0;     // the pressed key's value before the drag
    FcKey kept;        // 'j': lens key as it was
    float drag_x;      // 'w': how far the clip drag has gone, window units
    double frame;      // 'a': the playhead
} g_it;

static ImVec2 it_pos(const char *label, bool *ok) {
    auto r = g_label_rect.find(label);
    *ok = r != g_label_rect.end();
    double d = gfx_window_sdl_density();
    if (!*ok || d <= 0) return ImVec2(0, 0);
    ImVec2 c = r->second.GetCenter();
    return ImVec2((float)(c.x / d), (float)(c.y / d));
}

static void it_push(SDL_Event &e) {
    SDL_Window *w = gfx_window_sdl();
    e.common.timestamp = SDL_GetTicksNS();
    if (w) e.window.windowID = SDL_GetWindowID(w);   // every event kind keeps its window id at the same place
    SDL_PushEvent(&e);
}

static void it_click(ImVec2 p, int count) {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.x = p.x, e.motion.y = p.y;
    it_push(e);
    for (int i = 0; i < count; i++)
        for (int down = 1; down >= 0; down--) {
            SDL_zero(e);
            e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            e.button.button = SDL_BUTTON_LEFT, e.button.down = down, e.button.clicks = (Uint8)(i + 1);
            e.button.x = p.x, e.button.y = p.y;
            it_push(e);
        }
}

static void it_key(SDL_Scancode sc, bool down) {   // a press is held for a few frames, as a finger holds it
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = sc, e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false), e.key.down = down;
    it_push(e);
}

static void it_result(int i, bool ok, const char *what) {
    if (!ok) g_it.fails++;
    rt_log("freecam input test: step %d %c: %s%s", i, k_isteps[i].op, ok ? "ok" : "FAILED: ", ok ? "" : what);
}

// Each laid-out frame: which item has the keyboard, logged as it changes (what the steps check, and the evidence when
// a field drops its edit)
static void itest_watch() {
    ImGuiContext &g = *GImGui;
    bool text = g.IO.WantTextInput;
    if (g.ActiveId == g_it.active && text == g_it.text) return;
    auto l = g_id_label.find(g.ActiveId);
    rt_log("freecam input test: active %s%s (text %d, captured %d)", g.ActiveId ? "" : "none",
           g.ActiveId ? (l != g_id_label.end() ? l->second.c_str() : "(unlabelled)") : "", text, ikb_captured());
    g_it.active = g.ActiveId, g_it.text = text;
}

static void itest_frame(uint64_t frame) {
    if (!g_it.parsed) {
        g_it.parsed = true;
        const char *e = test_key("XCX_FREECAM_INPUT_TEST");
        if (e && !strcmp(e, "world")) g_it.world = true;
        else if (e && *e) g_it.at = strtoull(e, nullptr, 10);
    }
    if (g_it.world && !g_it.at && TEST_HOOKS_ON() && test_world_loaded()) g_it.at = frame + 20 * 60;
    if (!g_it.at || frame < g_it.at) return;
    if (g_it.up && frame >= g_it.up_at) it_key((SDL_Scancode)g_it.up, false), g_it.up = 0;
    const int n = (int)(sizeof k_isteps / sizeof *k_isteps);
    if (!g_itest_on) {
        g_itest_on = true;
        if (!g_it.world) g_test_force.store(1);
        g_it.next = frame + k_isteps[0].wait;
        rt_log("freecam input test: from frame %llu, %d steps", (unsigned long long)frame, n);
    }
    if (g_it.step >= n || frame < g_it.next) return;
    int i = g_it.step++;
    const IStep &s = k_isteps[i];
    if (g_it.step < n) g_it.next = frame + k_isteps[g_it.step].wait;
    ImGuiContext *g = GImGui;
    bool ok = true;
    char why[160] = "";
    switch (s.op) {
    case 'S':
        test_sample_doc();
        g_confirm = false, g_pending = 0, g_status[0] = 0;
        cfg_set("XCX_FREECAM_HIDE_UI_PLAY", "1");   // not saved: the person's setting stays in xcx.ini
        cfg_set("XCX_FREECAM_UI_SCALE", "1");       // not saved: the steps' coordinates assume scale 1, not the person's
        freecam_set_fly_speed(1);
        snprintf(g_name, sizeof g_name, "seq");
        break;
    case 'C': case 'D': {
        ImVec2 p = it_pos(s.s, &ok);
        if (ok) it_click(p, s.op == 'D' ? 2 : 1);
        else snprintf(why, sizeof why, "no item \"%s\" laid out", s.s);
        it_result(i, ok, why);
        return;
    }
    case 'A': {
        auto l = g && g->ActiveId ? g_id_label.find(g->ActiveId) : g_id_label.end();
        bool has = l != g_id_label.end() && l->second == s.s && g->IO.WantTextInput;
        ok = has == (s.v != 0);
        snprintf(why, sizeof why, "\"%s\" %s typing, active %s", s.s, has ? "takes" : "does not take",
                 l != g_id_label.end() ? l->second.c_str() : g && g->ActiveId ? "(unlabelled)" : "none");
        break;
    }
    case 'F': {
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        it_push(e);
        SDL_zero(e);
        e.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
        it_push(e);
        return;
    }
    case 'T': {
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_TEXT_INPUT;
        e.text.text = s.s;   // a literal: lives as long as the event
        it_push(e);
        return;
    }
    case 'K':
        it_key((SDL_Scancode)(int)s.v, true);
        g_it.up = (int)s.v, g_it.up_at = frame + 4;
        return;
    case 'V':
        ok = fabs(freecam_fly_speed() - s.v) < 1e-6;
        snprintf(why, sizeof why, "flight speed %.3f, wanted %.3f", freecam_fly_speed(), s.v);
        break;
    case 'N':
        ok = strstr(g_name, s.s) != nullptr;
        snprintf(why, sizeof why, "name \"%s\" lacks \"%s\"", g_name, s.s);
        break;
    case 'H':
        ok = fc_player_playing() && !freecam_ui_visible();
        snprintf(why, sizeof why, "playing %d, panels showing %d", fc_player_playing(), freecam_ui_visible());
        break;
    case 'P':   // in the world Space paused it (the freecam's keys); at the title the test stops the player
        if (g_it.world) {
            ok = !fc_player_playing();
            snprintf(why, sizeof why, "Space did not pause the playback");
            break;
        }
        fc_player()->playing = 0;
        return;
    case 'U': {   // the UI scale (not saved: test hooks hold the settings file)
        char v[16];
        snprintf(v, sizeof v, "%.2f", s.v);
        cfg_set("XCX_FREECAM_UI_SCALE", v);
        return;
    }
    case 'W': {   // the mouse rests on an item
        ImVec2 p = it_pos(s.s, &ok);
        if (ok) {
            SDL_Event e;
            SDL_zero(e);
            e.type = SDL_EVENT_MOUSE_MOTION;
            e.motion.x = p.x, e.motion.y = p.y;
            it_push(e);
        }
        snprintf(why, sizeof why, "no item \"%s\" laid out", s.s);
        break;
    }
    case 'Z': {   // the tooltip shows, in the panel's font size
        ImGuiWindow *tip = ImGui::FindWindowByName("##Tooltip_00"), *panel = ImGui::FindWindowByName("Freecam");
        ok = tip && panel && tip->WasActive && fabsf(tip->FontRefSize - panel->FontRefSize) < 0.5f;
        snprintf(why, sizeof why, "tooltip %s, font %.1f px, panel %.1f px; hovered window %s, item %s",
                 tip && tip->WasActive ? "shown" : "not shown", tip ? tip->FontRefSize : 0.0f,
                 panel ? panel->FontRefSize : 0.0f, g && g->HoveredWindow ? g->HoveredWindow->Name : "none",
                 g && g_id_label.count(g->HoveredId) ? g_id_label[g->HoveredId].c_str() : "(unlabelled)");
        break;
    }
    case 'a': g_it.frame = fc_player()->frame; return;
    case '!': {   // the look-at target (free again for the player, as the steps after expect)
        FcAim a;
        freecam_aim_get(&a);
        a.target = (int)s.v, a.mode = a.target == FC_AIM_ACTOR ? FC_MODE_LOOKAT : FC_MODE_FREE;
        freecam_aim_set(&a);
        return;
    }
    case '?':   // picking an actor or not
        if (!g_it.world) return;
        ok = freecam_pick_actor_state() == (int)s.v;
        snprintf(why, sizeof why, "pick state %d, wanted %.0f", freecam_pick_actor_state(), s.v);
        break;
    case 'Y': {   // a lens key at the playhead (s.v 1) or none; never a location key there
        if (!g_it.world) return;
        double sf;
        const FcShot *sh = fc_player_target(&sf);
        bool lens = false, loc = false;
        for (int i = 0; i < sh->ch[FC_FOV].n; i++) lens = lens || sh->ch[FC_FOV].k[i].f == lround(sf);
        for (int i = 0; i < sh->ch[FC_LOC_X].n; i++) loc = loc || sh->ch[FC_LOC_X].k[i].f == lround(sf);
        ok = lens == (s.v != 0) && !loc;
        snprintf(why, sizeof why, "at shot frame %.0f: lens key %d, location key %d", sf, lens, loc);
        break;
    }
    case 'b':
        ok = fc_player()->frame == g_it.frame;
        snprintf(why, sizeof why, "the playhead moved from %.0f to %.0f", g_it.frame, fc_player()->frame);
        break;
    case 'X':   // Properties scrolled back to its top (focusing a field lower down scrolled it)
        if (ImGuiWindow *w = ImGui::FindWindowByName("Freecam")) ImGui::SetScrollY(w, 0);
        return;
    case 's': freecam_graph_solo((int)s.v); return;   // the lens alone (Ctrl+click on its name), -1 all
    case 'x':   // the sample sequence again, nothing selected
        test_sample_doc();
        g_confirm = false, g_pending = 0, g_status[0] = 0;
        fc_edit_select_all(0);
        break;
    case 'y':
        ok = *freecam_timeline_graph() == (s.v != 0);
        snprintf(why, sizeof why, "the %s shows", *freecam_timeline_graph() ? "Graph Editor" : "dope sheet");
        break;
    case 'q': case 'm': case 'e': {   // press on lens key s.v, move up by s.v pixels from there, release
        SDL_Event e;
        SDL_zero(e);
        double d = gfx_window_sdl_density();
        if (s.op == 'q') {
            double sf;
            const FcShot *sh = fc_player_target(&sf);
            ImVec2 kp;
            ok = d > 0 && (int)s.v < sh->ch[FC_FOV].n && freecam_graph_key_pos(FC_FOV, (int)s.v, &kp);
            if (!ok) {
                snprintf(why, sizeof why, "lens key %d not drawn", (int)s.v);
                break;
            }
            g_it.press = ImVec2((float)(kp.x / d), (float)(kp.y / d)), g_it.key_v0 = sh->ch[FC_FOV].k[(int)s.v].v;
            it_click(g_it.press, 0);   // the mouse there first
            e.type = SDL_EVENT_MOUSE_BUTTON_DOWN, e.button.down = true;
        } else {
            e.type = s.op == 'm' ? SDL_EVENT_MOUSE_MOTION : SDL_EVENT_MOUSE_BUTTON_UP;
        }
        float y = g_it.press.y + (s.op == 'm' ? (float)(s.v / (d > 0 ? d : 1)) : 0);
        if (s.op == 'e') y = (float)(g_it.press.y - 60 / (d > 0 ? d : 1));
        if (e.type == SDL_EVENT_MOUSE_MOTION) e.motion.x = g_it.press.x, e.motion.y = y;
        else e.button.button = SDL_BUTTON_LEFT, e.button.clicks = 1, e.button.x = g_it.press.x, e.button.y = y;
        it_push(e);
        if (s.op == 'q') break;
        return;
    }
    case 'u': case 'w': case 'v': {   // press on clip s.v's s.s (body, left or right edge); move by s.v px; release
        SDL_Event e;
        SDL_zero(e);
        double d = gfx_window_sdl_density();
        if (s.op == 'u') {
            ImVec2 lo, hi;
            ok = d > 0 && freecam_timeline_cut_rect((int)s.v, &lo, &hi);
            if (!ok) {
                snprintf(why, sizeof why, "clip %d not drawn", (int)s.v);
                break;
            }
            float x = !strcmp(s.s, "left") ? lo.x + 1 : !strcmp(s.s, "right") ? hi.x - 1 : (lo.x + hi.x) / 2;
            g_it.press = ImVec2((float)(x / d), (float)((lo.y + hi.y) / 2 / d));
            it_click(g_it.press, 0);
            e.type = SDL_EVENT_MOUSE_BUTTON_DOWN, e.button.down = true;
        } else {
            e.type = s.op == 'w' ? SDL_EVENT_MOUSE_MOTION : SDL_EVENT_MOUSE_BUTTON_UP;
            if (s.op == 'w') g_it.drag_x = (float)(s.v / d);
        }
        float x = g_it.press.x + (s.op == 'u' ? 0 : g_it.drag_x);
        if (e.type == SDL_EVENT_MOUSE_MOTION) e.motion.x = x, e.motion.y = g_it.press.y;
        else e.button.button = SDL_BUTTON_LEFT, e.button.clicks = 1, e.button.x = x, e.button.y = g_it.press.y;
        it_push(e);
        if (s.op == 'u') {
            g_it.drag_x = 0;
            break;
        }
        return;
    }
    case 'c': case 'h': {   // click lens key s.v; or drag a box from below right of its right handle to above left
        double d = gfx_window_sdl_density();
        ImVec2 kp;
        if (s.op == 'c') {
            ok = d > 0 && freecam_graph_key_pos(FC_FOV, (int)s.v, &kp);
            if (ok) it_click(ImVec2((float)(kp.x / d), (float)(kp.y / d)), 1);
            snprintf(why, sizeof why, "lens key %d not drawn", (int)s.v);
            break;
        }
        ok = d > 0 && freecam_graph_handle_pos(FC_FOV, (int)s.v, 1, &kp);
        if (!ok) {
            snprintf(why, sizeof why, "the right handle of lens key %d not drawn", (int)s.v);
            break;
        }
        float off = 25 * std::max(ImGui::GetIO().DisplaySize.y, 720.0f) / 1080.0f;
        ImVec2 p0((float)((kp.x + off) / d), (float)((kp.y + off) / d)), p1((float)((kp.x - off) / d), (float)((kp.y - off) / d));
        SDL_Event e;
        it_click(p0, 0);
        SDL_zero(e);
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN, e.button.down = true, e.button.button = SDL_BUTTON_LEFT, e.button.clicks = 1;
        e.button.x = p0.x, e.button.y = p0.y;
        it_push(e);
        SDL_zero(e);
        e.type = SDL_EVENT_MOUSE_MOTION, e.motion.x = p1.x, e.motion.y = p1.y;
        it_push(e);
        SDL_zero(e);
        e.type = SDL_EVENT_MOUSE_BUTTON_UP, e.button.button = SDL_BUTTON_LEFT, e.button.clicks = 1;
        e.button.x = p1.x, e.button.y = p1.y;
        it_push(e);
        break;
    }
    case 'l': {
        double sf;
        const FcCurve *cv = &fc_player_target(&sf)->ch[FC_FOV];
        int k = (int)s.v;
        ok = k < cv->n && !cv->k[k].sel && cv->k[k].sel_hr && !cv->k[k].sel_hl;
        snprintf(why, sizeof why, "lens key %d: key %d, left handle %d, right handle %d", k, k < cv->n ? cv->k[k].sel : -1,
                 k < cv->n ? cv->k[k].sel_hl : -1, k < cv->n ? cv->k[k].sel_hr : -1);
        break;
    }
    case 'p': {   // the playhead's stickiness (freecam_timeline_scrub), at 2 pixels a frame
        const FcSeq *sq = &fc_doc()->seq;
        int c0 = sq->ncuts > 1 ? sq->cuts[1].start : 300;
        fc_player_goto(c0);
        double near = freecam_timeline_scrub(c0 + 2, 2), far = freecam_timeline_scrub(c0 + 30, 2);
        fc_player_goto(c0 - 7);
        double toward = freecam_timeline_scrub(c0 - 1, 2);
        ok = near == c0 && far == c0 + 30 && toward == c0 - 1;
        snprintf(why, sizeof why, "from %d: to %.0f (3 px off), %.0f (60 px off); from %d: %.0f", c0, near, far, c0 - 7, toward);
        break;
    }
    case 'o': case 'r': {   // the selected clip's length; its name
        const FcSeq *sq = &fc_doc()->seq;
        int c = freecam_timeline_sel_cut();
        if (c < 0 || c >= sq->ncuts) {
            ok = false;
            snprintf(why, sizeof why, "no clip selected");
        } else if (s.op == 'o') {
            ok = sq->cuts[c].end - sq->cuts[c].start == (int)s.v;
            snprintf(why, sizeof why, "clip %d: %d frames, wanted %d", c, sq->cuts[c].end - sq->cuts[c].start, (int)s.v);
        } else {
            ok = !strcmp(sq->cuts[c].name, s.s);
            snprintf(why, sizeof why, "clip %d named \"%s\", wanted \"%s\"", c, sq->cuts[c].name, s.s);
        }
        break;
    }
    case '[': case ']': it_key((SDL_Scancode)(int)s.v, s.op == '['); return;   // a key held down, then let go
    case 'E': case 'R': case 'n': case 'I': {   // the cuts: first end trimmed; second start at it; how many; Ctrl+B's
        const FcSeq *sq = &fc_doc()->seq;
        if (s.op == 'n') {
            ok = sq->ncuts == (int)s.v;
            snprintf(why, sizeof why, "%d cuts, wanted %d", sq->ncuts, (int)s.v);
        } else if (sq->ncuts < 2) {
            ok = false;
            snprintf(why, sizeof why, "%d cuts", sq->ncuts);
        } else if (s.op == 'E') {
            ok = sq->cuts[0].end < 300 && sq->cuts[0].end > 0 && sq->cuts[1].start == 300;
            snprintf(why, sizeof why, "cuts [%d, %d) [%d, %d)", sq->cuts[0].start, sq->cuts[0].end, sq->cuts[1].start,
                     sq->cuts[1].end);
        } else if (s.op == 'R') {
            ok = sq->cuts[1].start == sq->cuts[0].end && sq->cuts[1].offset == sq->cuts[1].start - 300;
            snprintf(why, sizeof why, "second clip starts at %d (first ends at %d), offset %d", sq->cuts[1].start,
                     sq->cuts[0].end, sq->cuts[1].offset);
        } else {
            int at = fc_seq_cut_at(sq, fc_player()->frame);
            ok = sq->ncuts == 3 && at >= 0 && sq->cuts[at].start == (int)floor(fc_player()->frame) &&
                 sq->cuts[at].shot == fc_player()->sel_shot;
            snprintf(why, sizeof why, "%d cuts; at the playhead %.0f: cut %d", sq->ncuts, fc_player()->frame, at);
        }
        break;
    }
    case 'k': {   // the mouse onto lens key s.v (keys over the graph are its)
        ImVec2 kp;
        double d = gfx_window_sdl_density();
        ok = d > 0 && freecam_graph_key_pos(FC_FOV, (int)s.v, &kp);
        if (ok) {
            SDL_Event e;
            SDL_zero(e);
            e.type = SDL_EVENT_MOUSE_MOTION;
            e.motion.x = (float)(kp.x / d), e.motion.y = (float)(kp.y / d);
            it_push(e);
        }
        snprintf(why, sizeof why, "lens key %d not drawn", (int)s.v);
        break;
    }
    case 'j': case 'J': case 'L': case 'B': {   // keep lens key s.v; then: handles twice as long, 3 lower, 5 frames later
        double sf;
        const FcShot *sh = fc_player_target(&sf);
        int k = (int)s.v;
        ok = k < sh->ch[FC_FOV].n;
        if (!ok) {
            snprintf(why, sizeof why, "no lens key %d", k);
            break;
        }
        const FcKey key = sh->ch[FC_FOV].k[k], &o = g_it.kept;
        if (s.op == 'j') {
            g_it.kept = key;
            ok = key.sel;
            snprintf(why, sizeof why, "the lens key is not selected");
            break;
        }
        if (s.op == 'J') {
            auto len = [](const FcKey &q, const FcVec2 &h) { return hypot(h.f - q.f, h.v - q.v); };
            ok = fabs(len(key, key.hr) - 2 * len(o, o.hr)) < 1e-6 && fabs(len(key, key.hl) - 2 * len(o, o.hl)) < 1e-6;
            snprintf(why, sizeof why, "handles %.3f and %.3f long, were %.3f and %.3f", len(key, key.hl), len(key, key.hr),
                     len(o, o.hl), len(o, o.hr));
        } else if (s.op == 'L') {
            ok = fabs(key.v - (o.v - 3)) < 1e-9 && key.f == o.f;
            snprintf(why, sizeof why, "lens key %.4f at frame %.0f, was %.4f at %.0f", key.v, key.f, o.v, o.f);
        } else {
            ok = fabs(key.v - (o.v - 3)) < 1e-9 && key.f == o.f + 5;
            snprintf(why, sizeof why, "lens key %.4f at frame %.0f", key.v, key.f);
        }
        break;
    }
    case 'f': case 'i': {   // the dragged lens key: higher at the same frame; then linear
        double sf;
        const FcShot *sh = fc_player_target(&sf);
        int k = (int)s.v;
        ok = k < sh->ch[FC_FOV].n;
        if (ok && s.op == 'f') {
            const FcKey &key = sh->ch[FC_FOV].k[k];
            ok = key.v > g_it.key_v0 + 1e-3 && fabs(key.f - 90) < 1e-9;
            snprintf(why, sizeof why, "lens key at frame %.0f, value %.3f (was %.3f)", key.f, key.v, g_it.key_v0);
        } else if (ok) {
            ok = sh->ch[FC_FOV].k[k].interp == FC_LINEAR;
            snprintf(why, sizeof why, "lens key interpolation %d", sh->ch[FC_FOV].k[k].interp);
        }
        break;
    }
    case 'G':   // Escape cancelled the edit and nothing else: the settings menu stays closed
        ok = !menu_is_open();
        snprintf(why, sizeof why, "Escape in a field opened the settings menu");
        break;
    case 'O':
        if (!g_it.world) return;
        if (!freecam_on()) freecam_toggle();
        return;
    case 'M': {
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_MOUSE_MOTION;
        e.motion.xrel = 40, e.motion.yrel = 10, e.motion.x = 300, e.motion.y = 300;
        it_push(e);
        return;
    }
    case 'Q':
        rt_log("freecam input test: done, %d failure(s)", g_it.fails);
        gfx_window_request_close();
        return;
    }
    it_result(i, ok, why);
}

extern "C" void freecam_ui_frame(uint64_t frame) {
    if (!TEST_HOOKS_ON()) return;   // both tests are test hooks (runtime/cfg_rows/test_hooks.inc)
    test_frame(frame);
    itest_frame(frame);
}


// Pick actor (freecam.h freecam_pick_actor_begin): while it waits, a left click on the game picture, not on a panel,
// picks the character nearest its ray from the shown picture's camera (fc_math.h fc_pick_nearest), Tab picks the
// next one near the camera (nearest first) and stays, Esc stops. The keys reach the panels meanwhile (g_wants_kb), so
// Esc does not open the settings menu and the flight keys rest.
static void pick_frame(int w, int h, int image_w, int image_h) {
    static int cycle = -1;
    if (!freecam_pick_actor_state()) {
        cycle = -1;
        return;
    }
    static FcActor a[FC_ACTORS_MAX];
    ImGuiIO &io = ImGui::GetIO();
    // no panel keeps the keyboard focus meanwhile: ImGui's own Tab would step through the fields (and start typing
    // into one) and Esc would cancel in one. Not while the mouse button is down or just up: taking the focus away
    // also drops the button being pressed, so a click on Cancel would never arrive.
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        ImGui::SetWindowFocus(nullptr);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        freecam_pick_actor_end();
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
        int n = freecam_actors(a, FC_ACTORS_MAX);
        if (n > 0) {
            cycle = (cycle + 1) % n;
            freecam_pick_actor(&a[cycle]);
            freecam_pick_actor_begin();   // Tab again goes on to the next one
        }
        return;
    }
    // io.WantCaptureMouse is the last frame's: whether the mouse was over a panel when it clicked
    double o[3], d[3];
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || io.WantCaptureMouse ||
        !freecam_pick_ray(w, h, image_w, image_h, io.MousePos.x, io.MousePos.y, o, d))
        return;
    int n = freecam_actors(a, FC_ACTORS_MAX), i = fc_pick_nearest(o, d, a, n);
    if (i >= 0) freecam_pick_actor(&a[i]);
    else rt_log("freecam: pick actor: no character in front of the camera there");
}

extern "C" void freecam_ui_layout(uint64_t, int w, int h, int image_w, int image_h, float) {
    if (!g_check) {   // a debug key (CFG_KEY, no row): read as text
        const char *e = cfg_get("XCX_FREECAM_UI_CHECK");
        g_check = e && !strcmp(e, "1");
    }
    static int r_was;
    int r = ikb_down(KEY_R);
    g_r_pressed = r && !r_was;
    r_was = r;
    if (g_capturing && !fc_capture_active()) {   // after the end, the status counts the pictures still being written
        snprintf(g_status, sizeof g_status, "%s", fc_capture_status());
        if (!fc_capture_writing()) g_capturing = false;
    }
    if (!freecam_ui_visible()) {
        g_hover.store(0), g_wants_kb.store(0), g_cursor.store(0), g_key_hover_pub.store(0);
        freecam_pick_actor_end();   // F4 or playback while picking: picking stops
        set_text_input(0);
        g_tod_typing = false;   // F4 while typing: the box would otherwise come back open
        freecam_timeline_cancel();   // a transform left live would stay previewed in the document
        if (g_kf_live) fc_edit_restore(), g_kf_live = false;
        return;
    }
    set_text_input(1);
    g_key_hover = 0;
    pick_frame(w, h, image_w, image_h);
    freecam_ghosts_draw(w, h, image_w, image_h);   // behind the panels (ImGui's background draw list)
    freecam_actor_overlay(w, h, image_w, image_h);
    float sc = ui_scale(h), rw = right_reserve(w, h, sc);
    freecam_gizmo_frame(w, h, image_w, image_h, sc);   // over the ghosts, behind the panels
    // The UI scale sizes the font of every window the panels open, their tooltips, drop-down lists and pop-ups too
    // (a window's own font scale stops at that window): ImGui takes the base size from FontGlobalScale when the font
    // is pushed, and the pop restores it for the settings menu and the overlays.
    ImGuiIO &fio = ImGui::GetIO();
    float global = fio.FontGlobalScale;
    fio.FontGlobalScale = global * user_scale();
    ImGui::PushFont(ImGui::GetFont());
    properties(w, h, sc, rw);
    freecam_timeline_layout(w, h, sc, rw, timeline_h(h, sc));
    fio.FontGlobalScale = global;
    ImGui::PopFont();
    if (g_check || g_itest_on) check_frame();
    if (g_itest_on) itest_watch();
    ImGuiIO &io = ImGui::GetIO();
    g_hover.store(io.WantCaptureMouse);
    // picking: Esc and Tab are the panels' (pick_frame); a gizmo drag: Esc puts the point back (freecam_gizmo_frame)
    g_wants_kb.store(io.WantTextInput || freecam_pick_actor_state() || freecam_gizmo_dragging(nullptr));
    g_cursor.store(io.WantCaptureMouse ? (int)ImGui::GetMouseCursor() : 0);
    g_key_hover_pub.store(g_key_hover);
}
