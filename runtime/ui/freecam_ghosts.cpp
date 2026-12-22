// The sequence in the picture (spec section 8): while the freecam's panels show and nothing plays, the path of every
// shot (the edited shot's bright, the others dimmed, FREECAM_GHOSTS_OTHERS), a camera ghost at each key of the edited
// shot with its number (the selected key's highlighted), and with lock camera to view off a ghost of the sequence
// camera at the playhead. Lines on ImGui's background draw list, projected with the view and projection the picture
// being presented was rendered with (fc_capture.c fc_capture_view, fc_math.h fc_view_proj_gl; the freecam's own pose
// until the replay has one) into the game picture's rectangle, behind the panels. Smooth capture copies its frames
// before the overlay and the panels hide while it runs, so none of it reaches a captured frame. Present thread
// (freecam_ui.cpp freecam_ui_layout).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

extern "C" {
#include "cfg.h"
#include "fc_capture.h"
#include "fc_depth.h"
#include "fc_doc.h"
#include "fc_math.h"
#include "fc_player.h"
#include "fc_seq.h"
#include "freecam.h"
#include "host.h"
#include "input_sdl.h"
#include "vk.h"
}
#include "ui/freecam_ui.h"

static const double k_near = 0.05;         // metres: nearer than this a line is cut (fc_clip_segment)
static const double k_ghost_size = 1.5;    // metres from a ghost's eye to its far rectangle
static const int k_max_samples = 4000;     // path points over the whole sequence; more frames are sampled sparser
static const ImU32 k_path = IM_COL32(255, 170, 40, 235), k_path_dim = IM_COL32(210, 210, 210, 150);
static const ImU32 k_ghost = IM_COL32(235, 235, 235, 210), k_ghost_sel = IM_COL32(255, 200, 40, 255);
static const double k_marker_size = 0.6;   // metres from a marker's eye to its far rectangle
static const int k_marker_budget = 2000;    // simulation frames per picture (fc_player_path_batch)
static const float k_marker_clear = 9;     // pixels: a marker this near a key ghost is not drawn
static const ImU32 k_marker = IM_COL32(235, 235, 235, 170), k_marker_dim = IM_COL32(210, 210, 210, 90);
static const ImU32 k_ghost_head = IM_COL32(90, 200, 255, 230);

// ---- the paths and the edited shot's keys, evaluated again only when the sequence changes. Evaluating every frame of
// a long sequence costs milliseconds (each Bezier key is solved by bisection), so a signature of everything they
// depend on is compared each present instead.
struct Run { int shot, first, n; };                        // a polyline of g_pts
// held: the key's last damped pose (fc_player_path_aim_key), drawn while its run is simulated again after an edit
struct GhostKey { double frame; FcEval e; bool have_held; FcPose held; };
// frames of a path the markers go along (own: Shot only) and the markers of its last complete simulation, drawn while
// a changed run's simulation is not finished (fc_player_path_batch's budget)
struct MRun { int shot, start, end; bool own; std::string name; std::vector<FcPose> held; };
static unsigned long g_mgen;                               // the document (fc_doc_generation) and shot count they were made in
static int g_mnshots;
static std::vector<double> g_pts;                          // x, y, z per point
static std::vector<Run> g_runs;
static std::vector<MRun> g_mruns;
static std::vector<GhostKey> g_keys;                       // the edited shot's key frames, in frame order
static uint64_t g_sig;
static bool g_have;

static void mix(uint64_t *h, const void *p, size_t n) {   // FNV-1a
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) *h = (*h ^ b[i]) * 0x100000001b3ull;
}

// What the paths and key ghosts depend on: the range, the cuts, the edited shot and Shot only, every key's frame,
// value, handles and interpolation (not its selection, which is read when drawing). A look-at key's orientation is
// computed when drawing too, toward where its target is now (fc_player.c fc_player_pose).
static uint64_t signature(const FcSeq *s, int edited, int edit_shot) {
    uint64_t h = 0xcbf29ce484222325ull;
    int head[6] = {s->start, s->end, s->nshots, s->ncuts, edited, edit_shot};
    mix(&h, head, sizeof head);
    for (int i = 0; i < s->ncuts; i++) {
        int c[4] = {s->cuts[i].start, s->cuts[i].end, s->cuts[i].shot, s->cuts[i].offset};
        mix(&h, c, sizeof c);
    }
    for (int i = 0; i < s->nshots; i++)
        for (int c = 0; c < FC_SHOT_CH; c++) {
            const FcCurve *cv = &s->shots[i].ch[c];
            mix(&h, &cv->n, sizeof cv->n);
            for (int k = 0; k < cv->n; k++) {
                const FcKey *key = &cv->k[k];
                double d[6] = {key->f, key->v, key->hl.f, key->hl.v, key->hr.f, key->hr.v};
                unsigned char b[2] = {key->interp, key->const_speed};
                mix(&h, d, sizeof d), mix(&h, b, sizeof b);
            }
        }
    return h;
}

// Frames [a, b] of shot sh (its own frames) as a polyline, every `step` frames and the last one. The location curves are evaluated
// at the frames themselves: a constant-speed segment (fc_seq.c loc_frame) passes the same points at other frames, so
// the line is the same.
static void add_run(const FcShot *sh, int shot, double a, double b, int step) {
    Run r = {shot, (int)(g_pts.size() / 3), 0};
    for (double f = a;; f += step) {
        if (f > b) f = b;
        for (int i = 0; i < 3; i++) g_pts.push_back(fc_curve_eval(&sh->ch[FC_LOC_X + i], f));
        r.n++;
        if (f >= b) break;
    }
    if (r.n > 1) g_runs.push_back(r);
    else g_pts.resize((size_t)r.first * 3);
}

static void rebuild(const FcSeq *s, int edited, int edit_shot) {
    g_pts.clear(), g_runs.clear();
    std::vector<MRun> old_mruns;
    std::vector<GhostKey> old_keys;
    old_mruns.swap(g_mruns), old_keys.swap(g_keys);
    // the edited shot on its own frames over the range in Shot only, or when no clip shows it (as fc_player_target
    // puts its keys); every shot over the clips that show it otherwise
    bool own = edit_shot;
    if (!own) {
        own = true;
        for (int i = 0; i < s->ncuts; i++) own = own && s->cuts[i].shot != edited;
    }
    long total = own ? s->end - s->start : 0;
    for (int i = 0; i < s->ncuts; i++)
        if (!(own && s->cuts[i].shot == edited)) total += s->cuts[i].end - s->cuts[i].start;
    int step = (int)std::max(1L, (total + k_max_samples - 1) / k_max_samples);
    for (int i = 0; i < s->ncuts; i++) {
        const FcCut &c = s->cuts[i];
        if (c.shot < 0 || c.shot >= s->nshots || (own && c.shot == edited) || !s->shots[c.shot].ch[FC_LOC_X].n)
            continue;
        add_run(&s->shots[c.shot], c.shot, c.offset, c.offset + (c.end - 1 - c.start), step);
        g_mruns.push_back({c.shot, c.start, c.end, false, s->shots[c.shot].name, {}});
    }
    const FcShot *sh = &s->shots[edited];
    if (own && sh->ch[FC_LOC_X].n) {
        add_run(sh, edited, s->start, s->end - 1, step);
        g_mruns.push_back({edited, s->start, s->end, true, sh->name, {}});
    }
    // The markers shown while a changed run is simulated again come from the same run before the change: the same
    // document (not a new, loaded or undone one) with the same shots, and a shot of the same name at the same place. A
    // key edit changes the shot's keys, so the keys cannot be part of the match, they are what the markers hold across.
    unsigned long gen = fc_doc_generation();
    bool same_doc = gen == g_mgen && s->nshots == g_mnshots;
    if (same_doc)
        for (MRun &m : g_mruns)
            for (MRun &o : old_mruns)
                if (o.shot == m.shot && o.start == m.start && o.end == m.end && o.own == m.own && o.name == m.name)
                    m.held.swap(o.held);
    g_mgen = gen, g_mnshots = s->nshots;
    // the frames the edited shot has keys on, in any channel
    std::vector<double> frames;
    for (int c = 0; c < FC_SHOT_CH; c++)
        for (int k = 0; k < sh->ch[c].n; k++) frames.push_back(sh->ch[c].k[k].f);
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    for (double f : frames) {
        GhostKey g = {f, {}, false, {}};
        fc_shot_eval(sh, f, &g.e);
        g.e.shot = edited;
        for (const GhostKey &o : old_keys)   // a key of the same shot on the same frame keeps its damped pose
            if (same_doc && o.have_held && o.e.shot == edited && o.frame == f) g.have_held = true, g.held = o.held;
        g_keys.push_back(g);
    }
}

// ---- drawing
struct View { double m[16]; ImVec2 o; double w, h; ImRect clip; ImDrawList *dl; float thick; };

// a-b (pixels) cut to the rectangle r (Liang-Barsky): a line that reaches far outside the picture keeps coordinates
// the rasteriser handles. false when nothing of it is inside.
static bool clip2d(double a[2], double b[2], const ImRect &r) {
    double t0 = 0, t1 = 1, d[2] = {b[0] - a[0], b[1] - a[1]};
    const double lo[2] = {r.Min.x, r.Min.y}, hi[2] = {r.Max.x, r.Max.y};
    for (int k = 0; k < 2; k++) {
        double p[2] = {-d[k], d[k]}, q[2] = {a[k] - lo[k], hi[k] - a[k]};
        for (int j = 0; j < 2; j++) {
            if (p[j] == 0) {
                if (q[j] < 0) return false;
                continue;
            }
            double t = q[j] / p[j];
            if (p[j] < 0) t0 = std::max(t0, t);
            else t1 = std::min(t1, t);
        }
    }
    if (t0 > t1) return false;
    double a0[2] = {a[0], a[1]};
    for (int k = 0; k < 2; k++) a[k] = a0[k] + d[k] * t0, b[k] = a0[k] + d[k] * t1;
    return true;
}

static void line(const View &v, const double *wa, const double *wb, ImU32 col, float thick) {
    double a[3] = {wa[0], wa[1], wa[2]}, b[3] = {wb[0], wb[1], wb[2]}, sa[2], sb[2];
    if (!fc_clip_segment(v.m, a, b) || !fc_project(v.m, a, v.w, v.h, sa) || !fc_project(v.m, b, v.w, v.h, sb)) return;
    sa[0] += v.o.x, sa[1] += v.o.y, sb[0] += v.o.x, sb[1] += v.o.y;
    if (!clip2d(sa, sb, v.clip)) return;
    v.dl->AddLine(ImVec2((float)sa[0], (float)sa[1]), ImVec2((float)sb[0], (float)sb[1]), col, thick);
}

static void ghost(const View &v, const FcPose &p, double aspect, ImU32 col, float thick, const char *label,
                  double size = k_ghost_size) {
    double l[32][2][3];
    int n = fc_ghost_lines(&p, size, aspect, l, 32);
    for (int i = 0; i < n; i++) line(v, l[i][0], l[i][1], col, thick);
    if (!label || !n) return;
    double r[3], u[3], f[3], at[3], s[2];   // the number beside the body, above its back
    fc_cam_basis(&p, r, u, f);
    for (int i = 0; i < 3; i++) at[i] = p.pos[i] + (u[i] * 0.3 - f[i] * 0.6) * k_ghost_size;
    if (!fc_project(v.m, at, v.w, v.h, s)) return;
    ImVec2 q((float)(s[0] + v.o.x), (float)(s[1] + v.o.y));
    if (!v.clip.Contains(q)) return;
    ImVec2 ts = ImGui::CalcTextSize(label);
    q.x -= ts.x / 2, q.y -= ts.y;
    v.dl->AddRectFilled(ImVec2(q.x - 3, q.y - 1), ImVec2(q.x + ts.x + 3, q.y + ts.y + 1), IM_COL32(0, 0, 0, 140), 3);
    v.dl->AddText(q, col, label);
}

// The view the overlay projects with: the game picture's rectangle in the window (gfx_present.c) and the camera the
// shown picture was rendered with. The freecam's newest pose runs a frame or more ahead of the picture, and lines
// projected with it slid over the world while the camera moved; its own pose until the replay has one (the first
// frames after the panels open). false when nothing can be drawn.
static bool make_view(int w, int h, int image_w, int image_h, View &v, double &aspect) {
    FcPose cam;
    freecam_get(&cam);
    if (!fc_pose_valid(&cam) || image_w <= 0 || image_h <= 0) return false;
    int rect[4];
    gfx_fit_rect(image_w, image_h, w, h, rect);
    freecam_ui_game_rect(image_w, image_h, w, h, rect);
    aspect = (double)image_w / image_h;
    float rc[28];
    if (!fc_capture_view(rc) || !fc_view_proj_gl(rc, k_near, v.m)) fc_view_proj(&cam, aspect, k_near, v.m);
    v.o = ImVec2((float)rect[0], (float)rect[1]), v.w = rect[2], v.h = rect[3];
    v.clip = ImRect(v.o, ImVec2(v.o.x + rect[2], v.o.y + rect[3]));
    v.dl = ImGui::GetBackgroundDrawList();
    v.thick = std::max(1.0f, 1.5f * h / 1080.0f);
    return true;
}

extern "C" void freecam_ghosts_draw(int w, int h, int image_w, int image_h) {
    FcPlayer *pl = fc_player();
    if (!cfg_bool("XCX_FREECAM_GHOSTS") || pl->playing || fc_capture_active() || freecam_suspended()) return;
    View v;
    double aspect;
    if (!make_view(w, h, image_w, image_h, v, aspect)) return;

    const FcSeq *s = &fc_doc()->seq;
    double sf;
    const FcShot *target = fc_player_target(&sf);
    int edited = (int)(target - s->shots);
    uint64_t sig = signature(s, edited, pl->edit_shot);
    if (!g_have || sig != g_sig) rebuild(s, edited, pl->edit_shot);
    g_have = true, g_sig = sig;

    v.dl->PushClipRect(v.clip.Min, v.clip.Max, true);
    bool others = cfg_bool("XCX_FREECAM_GHOSTS_OTHERS") != 0;
    for (int pass = 0; pass < 2; pass++)   // the dimmed paths first, the edited shot's over them
        for (const Run &r : g_runs) {
            bool mine = r.shot == edited;
            if (mine != (pass == 1) || (!mine && !others)) continue;
            for (int i = r.first + 1; i < r.first + r.n; i++)
                line(v, &g_pts[(size_t)(i - 1) * 3], &g_pts[(size_t)i * 3], mine ? k_path : k_path_dim, v.thick);
        }
    // a ghost per key frame, numbered from 1; a frame is selected when any of its keys is (dope sheet, Graph Editor),
    // and those ghosts go last, over the others. Keys of a shot without location would all sit on the freecam itself:
    // not drawn.
    std::vector<double> selected;
    for (int c = 0; c < FC_SHOT_CH; c++)
        for (int k = 0; k < target->ch[c].n; k++)
            if (target->ch[c].k[k].sel) selected.push_back(target->ch[c].k[k].f);
    std::sort(selected.begin(), selected.end());
    FcEval e;
    FcPose p;
    char num[16];
    // A key ghost of a damped shot shows the damped aim as playback has it there (fc_player_path_aim_key), out of the
    // same simulation and budget as the path markers below; until its run is simulated, its pose before the edit (else
    // the undamped one). An undamped shot's ghost aims straight at its target (fc_player_pose).
    fc_player_path_batch(k_marker_budget);
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 1) {   // the playhead's camera, between the keys and the selected ones
            if (!pl->lock_view && fc_player_eval(&e, &p) && (e.groups & FC_G_LOC))
                ghost(v, p, aspect, k_ghost_head, v.thick, nullptr);
            continue;
        }
        for (size_t i = 0; i < g_keys.size(); i++) {
            bool on = std::binary_search(selected.begin(), selected.end(), g_keys[i].frame);
            GhostKey &g = g_keys[i];
            if (on != (pass == 2) || !(g.e.groups & FC_G_LOC)) continue;
            int rc = fc_player_path_aim_key(s, edited, pl->edit_shot, g.frame, &p);
            if (rc > 0) g.have_held = true, g.held = p;
            else if (rc < 0 && g.have_held) p = g.held;
            else if (!fc_player_pose(&g.e, &p)) continue;
            snprintf(num, sizeof num, "%d", (int)i + 1);
            ghost(v, p, aspect, on ? k_ghost_sel : k_ghost, on ? v.thick * 1.8f : v.thick, num);
        }
    }
    // path markers: the camera as playback aims it (damped) every FREECAM_MARKER_INTERVAL seconds along each path,
    // small and light, not where a key ghost is already
    double interval = cfg_double("XCX_FREECAM_MARKER_INTERVAL");
    interval = std::isfinite(interval) ? std::max(0.1, std::min(5.0, interval)) : 0.5;
    int every = std::max(1, (int)std::lround(interval * (s->fps > 0 ? s->fps : 30)));
    std::vector<ImVec2> keyed;
    for (const GhostKey &k : g_keys) {
        double sp[2];
        if ((k.e.groups & FC_G_LOC) && fc_project(v.m, k.e.pose.pos, v.w, v.h, sp))
            keyed.push_back(ImVec2((float)(sp[0] + v.o.x), (float)(sp[1] + v.o.y)));
    }
    for (MRun &r : g_mruns) {
        bool mine = r.shot == edited;
        if (!mine && !others) continue;
        std::vector<FcPose> now;
        bool pending = false;
        for (int f = r.start; f < r.end && !pending; f += every) {
            int rc = r.own ? fc_player_path_aim_shot(s, r.shot, f, &p) : fc_player_path_aim(s, f, &p);
            if (rc < 0) pending = true;
            else if (rc > 0) now.push_back(p);
        }
        if (!pending) r.held.swap(now);   // else the previous markers stay until the simulation catches up
        for (const FcPose &m : r.held) {
            double sp[2];
            if (!fc_project(v.m, m.pos, v.w, v.h, sp)) continue;
            ImVec2 q((float)(sp[0] + v.o.x), (float)(sp[1] + v.o.y));
            bool near_key = false;
            for (const ImVec2 &k : keyed)
                near_key = near_key || (fabsf(k.x - q.x) < k_marker_clear && fabsf(k.y - q.y) < k_marker_clear);
            if (!near_key) ghost(v, m, aspect, mine ? k_marker : k_marker_dim, v.thick, nullptr, k_marker_size);
        }
    }
    fc_player_path_batch(0);
    v.dl->PopClipRect();
}

// ---- the picked actor (the design's call 8): a ring at its feet and a line up to its look height, the point the
// camera aims at; a lost one's last known look point as a grey cross. The live freecam's actor and the actor of the
// shot at the playhead (when it has actor keys); while picking, a dim ring on every character near the camera.
static const ImU32 k_actor = IM_COL32(80, 230, 120, 235), k_actor_dim = IM_COL32(200, 200, 200, 120);
static const ImU32 k_actor_lost = IM_COL32(170, 170, 170, 200);

static void ring(const View &v, const double feet[3], double height, double r, ImU32 col, float thick) {
    const int n = 24;
    double a[3], b[3];
    for (int i = 0; i < n; i++) {
        double t0 = 2 * M_PI * i / n, t1 = 2 * M_PI * (i + 1) / n;
        a[0] = feet[0] + r * cos(t0), a[1] = feet[1], a[2] = feet[2] + r * sin(t0);
        b[0] = feet[0] + r * cos(t1), b[1] = feet[1], b[2] = feet[2] + r * sin(t1);
        line(v, a, b, col, thick);
    }
    if (height <= 0) return;
    double top[3] = {feet[0], feet[1] + height, feet[2]};
    line(v, feet, top, col, thick);
}

static void actor_mark(const View &v, const FcActorRef &r) {
    if (!r.handle) return;
    double feet[3], h;
    if (r.live && freecam_actor_pos(r.handle, feet, &h) > 0) {
        ring(v, feet, h, 0.6, k_actor, v.thick * 1.6f);
        return;
    }
    if (!std::isfinite(r.last[0]) || !std::isfinite(r.last[1]) || !std::isfinite(r.last[2])) return;
    const double s = 0.4;   // a cross at the last known look point
    for (int k = 0; k < 3; k++) {
        double a[3] = {r.last[0], r.last[1], r.last[2]}, b[3] = {r.last[0], r.last[1], r.last[2]};
        a[k] -= s, b[k] += s;
        line(v, a, b, k_actor_lost, v.thick);
    }
}

extern "C" void freecam_actor_overlay(int w, int h, int image_w, int image_h) {
    if (fc_player()->playing || fc_capture_active() || freecam_suspended()) return;
    View v;
    double aspect;
    if (!make_view(w, h, image_w, image_h, v, aspect)) return;
    v.dl->PushClipRect(v.clip.Min, v.clip.Max, true);
    if (freecam_pick_actor_state()) {
        static FcActor a[FC_ACTORS_MAX];
        int n = freecam_actors(a, FC_ACTORS_MAX);
        for (int i = 0; i < n; i++) ring(v, a[i].pos, a[i].height, 0.5, k_actor_dim, v.thick);
    }
    FcAim aim;
    freecam_aim_get(&aim);
    if (aim.target == FC_AIM_ACTOR) actor_mark(v, aim.actor);
    double sf;
    const FcShot *sh = fc_player_target(&sf);
    if (fc_shot_has_actor(sh) && sh->actor != aim.actor.handle)
        actor_mark(v, FcActorRef{sh->actor, {sh->actor_last[0], sh->actor_last[1], sh->actor_last[2]}, sh->actor_live,
                                 sh->actor_epoch});
    v.dl->PopClipRect();
}

// The world ray under the window point (mx, my): the place of the game picture it is on, then freecam_view_ray.
extern "C" int freecam_pick_ray(int w, int h, int image_w, int image_h, float mx, float my, double origin[3],
                                double dir[3]) {
    if (image_w <= 0 || image_h <= 0) return 0;
    int rect[4];
    gfx_fit_rect(image_w, image_h, w, h, rect);
    freecam_ui_game_rect(image_w, image_h, w, h, rect);
    double nx = (mx - rect[0]) / rect[2] * 2 - 1, ny = 1 - (my - rect[1]) / rect[3] * 2;
    if (!(fabs(nx) <= 1 && fabs(ny) <= 1)) return 0;
    return freecam_view_ray(nx, ny, (double)image_w / image_h, origin, dir);
}

// ---- the look-at point's gizmo (spec "Point gizmo and Stick to surface"): while the live freecam's target is a point,
// the point as a ring and three arrows along world X (red), Y (green) and Z (blue) as Blender's move gizmo, a constant
// size on the picture, brighter under the mouse. Dragging an arrow moves the point along that axis by the mouse's move
// along the arrow's picture direction (fc_math.h fc_axis_drag, with the camera of the picture the drag started on).
// Dragging the ring moves it to the surface under the mouse with Stick to surface on (fc_depth.h: the scene depth
// read back and unprojected; the sky or nothing read leaves it where it is), else in the plane through it facing the
// camera. The point the camera looks at changes when the mouse is let go, not during the drag: the camera turning
// toward it would move the picture under the mouse while it drags (with Stick to surface the point would run away
// from the cursor). Esc during a drag puts it back. Only with the cursor free (the panels show, no mouse look) and not
// while picking an actor; the click does not start mouse look (only the right button does: freecam_ui.cpp
// freecam_ui_mouse_button). As the ghosts, never during playback or capture.
enum { GZ_NONE = -1, GZ_X, GZ_Y, GZ_Z, GZ_RING };
struct GizmoDrag {
    int part = GZ_NONE;   // GZ_NONE when no drag
    double start[3], pt[3];
    ImVec2 m0;            // the mouse where it started
    float cam[28];        // the camera the drag measures with
    double aspect;
};
static GizmoDrag g_gz;
static bool g_stick;
static const ImU32 k_axis[3] = {IM_COL32(225, 60, 70, 235), IM_COL32(120, 205, 50, 235), IM_COL32(60, 125, 245, 235)};
static const ImU32 k_axis_hot[3] = {IM_COL32(255, 150, 150, 255), IM_COL32(195, 255, 150, 255),
                                    IM_COL32(150, 195, 255, 255)};

extern "C" int freecam_gizmo_stick(int set) {
    if (set >= 0) g_stick = set != 0;
    return g_stick;
}
extern "C" int freecam_gizmo_dragging(double point[3]) {
    if (g_gz.part == GZ_NONE) return 0;
    if (point) memcpy(point, g_gz.pt, sizeof g_gz.pt);
    return 1;
}

// The shown picture's camera block (fc_capture_view), else one built from the freecam's pose as fc_view_proj_gl reads
// it (OpenGL: x right, y up, looking down -z; the near plane's row does not matter to fc_axis_drag). A drag measures
// with the camera of the frame it starts on, so a block whose eye is more than a metre from the freecam's (not this
// view's camera: the camera does not move while the panels take the mouse) is not used.
static int g_cam_shown;   // the last gizmo_cam: 1 the shown picture's block, 0 built from the pose
static bool gizmo_cam(double aspect, float cam[28]) {
    double m[16];
    FcPose p;
    freecam_get(&p);
    if (fc_capture_view(cam) && fc_view_proj_gl(cam, 0, m)) {
        double eye[3], d = 0;   // the view's rows are a rotation R and t: the eye is -R^T t
        for (int i = 0; i < 3; i++)
            eye[i] = -(cam[i] * (double)cam[3] + cam[4 + i] * (double)cam[7] + cam[8 + i] * (double)cam[11]);
        for (int i = 0; i < 3; i++) d += (eye[i] - p.pos[i]) * (eye[i] - p.pos[i]);
        if (!fc_pose_valid(&p) || d <= 1.0) return g_cam_shown = 1, true;
        rt_log("freecam: gizmo: the shown picture's camera is %.2f m from the freecam's; using the freecam's", sqrt(d));
    }
    if (!fc_pose_valid(&p)) return false;
    g_cam_shown = 0;
    double r[3], u[3], f[3], t = tan(p.fov * FC_DEG / 2);
    fc_cam_basis(&p, r, u, f);
    const double *axis[3] = {r, u, f};
    for (int row = 0; row < 3; row++) {
        double sgn = row == 2 ? -1 : 1, d = 0;
        for (int i = 0; i < 3; i++) cam[row * 4 + i] = (float)(sgn * axis[row][i]), d += sgn * axis[row][i] * p.pos[i];
        cam[row * 4 + 3] = (float)-d;
    }
    const float proj[16] = {(float)(1 / (t * aspect)), 0, 0, 0, 0, (float)(1 / t), 0, 0, 0, 0, -1, -0.1f, 0, 0, -1, 0};
    memcpy(cam + 12, proj, sizeof proj);
    return true;
}

static float seg_dist(ImVec2 p, ImVec2 a, ImVec2 b) {
    ImVec2 d(b.x - a.x, b.y - a.y);
    float l2 = d.x * d.x + d.y * d.y, t = l2 > 0 ? ((p.x - a.x) * d.x + (p.y - a.y) * d.y) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float x = a.x + d.x * t - p.x, y = a.y + d.y * t - p.y;
    return sqrtf(x * x + y * y);
}

// One drag step: the point for the mouse at mp.
static void gizmo_drag(const View &v, int w, int h, int image_w, int image_h, ImVec2 mp) {
    GizmoDrag &g = g_gz;
    if (g.part <= GZ_Z) {
        memcpy(g.pt, g.start, sizeof g.pt);
        g.pt[g.part] += fc_axis_drag(g.cam, g.start, g.part, (mp.x - g.m0.x) / v.w, (mp.y - g.m0.y) / v.h, g.aspect);
        return;
    }
    if (g_stick) {   // the surface under the mouse; until the depth there is read (-1) or on the sky (0) it stays
        double u = (mp.x - v.o.x) / v.w, vv = (mp.y - v.o.y) / v.h, p[3];
        if (!(u >= 0 && u <= 1 && vv >= 0 && vv <= 1)) return;
        fc_depth_ask(u, vv);
        if (fc_depth_result(p) == 1) memcpy(g.pt, p, sizeof p);
        return;
    }
    double o[3], d[3], co[3], f[3];   // the plane through the start facing the camera (normal: the view's centre ray)
    if (!freecam_pick_ray(w, h, image_w, image_h, mp.x, mp.y, o, d) || !freecam_view_ray(0, 0, g.aspect, co, f)) return;
    double dn = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
    double t = ((g.start[0] - o[0]) * f[0] + (g.start[1] - o[1]) * f[1] + (g.start[2] - o[2]) * f[2]) / dn;
    if (!(fabs(dn) > 1e-6) || !(t > 0) || !std::isfinite(t)) return;
    for (int i = 0; i < 3; i++) g.pt[i] = o[i] + d[i] * t;
}

// The test plan's drag ("freecam gizmo <part> <dx> <dy> [esc]", freecam.c plan_point): real mouse events through SDL,
// as a hand gives them: the mouse onto the part (the ring, or 70% along an arrow), the left button down, and once the
// gizmo holds the drag (ImGui sees an event a frame or more after it is pushed), the mouse moved by (dx, dy) of the
// picture's width and height in eight steps, one every other frame, held there (Stick to surface reads the depth
// meanwhile), Esc pressed and released when asked, the button let go; once the drag ended the point is logged.
enum { GZT_MOVE, GZT_DOWN, GZT_GRAB, GZT_DRAG, GZT_HOLD, GZT_UP };
struct GzTest { int part = GZ_NONE, phase, n; double dx, dy; bool esc; ImVec2 at; };
static GzTest g_gzt;

extern "C" void freecam_gizmo_test(int part, double dx, double dy, int esc) {
    g_gzt = GzTest{part, GZT_MOVE, 0, dx, dy, esc != 0, ImVec2(0, 0)};
}
extern "C" int freecam_gizmo_test_busy(void) { return g_gzt.part != GZ_NONE; }

static void gzt_push(SDL_Event &e) {
    SDL_Window *w = gfx_window_sdl();
    e.common.timestamp = SDL_GetTicksNS();
    if (w) e.window.windowID = SDL_GetWindowID(w);
    SDL_PushEvent(&e);
}
static void gzt_mouse(ImVec2 p, int button) {   // button: -1 motion only, 1 down, 0 up (p in window pixels)
    double d = gfx_window_sdl_density();
    if (d <= 0) d = 1;
    SDL_Event e;
    SDL_zero(e);
    if (button < 0) {
        e.type = SDL_EVENT_MOUSE_MOTION;
        e.motion.x = (float)(p.x / d), e.motion.y = (float)(p.y / d);
    } else {
        e.type = button ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        e.button.button = SDL_BUTTON_LEFT, e.button.down = button != 0, e.button.clicks = 1;
        e.button.x = (float)(p.x / d), e.button.y = (float)(p.y / d);
    }
    gzt_push(e);
}
static void gzt_key(SDL_Scancode sc, bool down) {
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = sc, e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false), e.key.down = down;
    gzt_push(e);
}

static void gzt_frame(const View &v, ImVec2 cs, const ImVec2 tip[3], const bool have[3], const FcAim &a) {
    GzTest &t = g_gzt;
    if (t.part == GZ_NONE) return;
    static const char *const names[] = {"x", "y", "z", "ring"};
    ImVec2 end(t.at.x + (float)(t.dx * v.w), t.at.y + (float)(t.dy * v.h));
    int n = t.n++;
    auto next = [&](int phase) { t.phase = phase, t.n = 0; };
    switch (t.phase) {
    case GZT_MOVE:
        if (n == 0) {
            if (t.part != GZ_RING && !have[t.part]) {
                rt_log("freecam: gizmo test %s: that arrow is not shown (end on)", names[t.part]);
                t.part = GZ_NONE;
                return;
            }
            t.at = t.part == GZ_RING
                       ? cs : ImVec2(cs.x + (tip[t.part].x - cs.x) * 0.7f, cs.y + (tip[t.part].y - cs.y) * 0.7f);
            gzt_mouse(t.at, -1);
        } else if (n == 2) {
            next(GZT_DOWN);
        }
        return;
    case GZT_DOWN:
        gzt_mouse(t.at, 1);
        next(GZT_GRAB);
        return;
    case GZT_GRAB:
        if (g_gz.part != GZ_NONE) {
            if (g_gz.part != t.part)
                rt_log("freecam: gizmo test %s: grabbed another part (%d)", names[t.part], g_gz.part);
            next(GZT_DRAG);
        } else if (n >= 30) {
            rt_log("freecam: gizmo test %s: the click did not grab it", names[t.part]);
            gzt_mouse(t.at, 0);
            t.part = GZ_NONE;
        }
        return;
    case GZT_DRAG:
        if (n & 1) return;
        if (n / 2 < 8) {
            float k = (n / 2 + 1) / 8.0f;
            gzt_mouse(ImVec2(t.at.x + (end.x - t.at.x) * k, t.at.y + (end.y - t.at.y) * k), -1);
        } else {
            next(GZT_HOLD);
        }
        return;
    case GZT_HOLD:
        if (n == 36 && t.esc) gzt_key(SDL_SCANCODE_ESCAPE, true);
        if (n == 38 && t.esc) gzt_key(SDL_SCANCODE_ESCAPE, false);
        if (n == 40) gzt_mouse(end, 0), next(GZT_UP);
        return;
    case GZT_UP:
        if (g_gz.part == GZ_NONE || n >= 30) {
            if (g_gz.part != GZ_NONE) rt_log("freecam: gizmo test %s: the drag did not end", names[t.part]);
            rt_log("freecam: gizmo test %s%s: point %.3f %.3f %.3f", names[t.part], t.esc ? " (Esc)" : "", a.point[0],
                   a.point[1], a.point[2]);
            t.part = GZ_NONE;
        }
        return;
    }
}

extern "C" void freecam_gizmo_frame(int w, int h, int image_w, int image_h, float sc) {
    FcAim a;
    freecam_aim_get(&a);
    View v;
    double aspect;
    bool shown = !fc_player()->playing && !fc_capture_active() && !freecam_suspended() && a.target == FC_AIM_POINT &&
                 std::isfinite(a.point[0]) && std::isfinite(a.point[1]) && std::isfinite(a.point[2]) &&
                 make_view(w, h, image_w, image_h, v, aspect);
    GizmoDrag &g = g_gz;
    if (!shown) {   // playback, the target changed: a drag in progress is dropped, as Esc
        g.part = GZ_NONE;
        if (g_gzt.part != GZ_NONE) rt_log("freecam: gizmo test: no gizmo (the target is not a point)");
        g_gzt.part = GZ_NONE;
        return;
    }
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 mp = io.MousePos;
    if (g.part != GZ_NONE) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            g.part = GZ_NONE;   // nothing was applied yet: the point is where it was
        } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            int part = g.part;
            g.part = GZ_NONE;
            if (memcmp(g.pt, g.start, sizeof g.pt)) {
                memcpy(a.point, g.pt, sizeof a.point);
                freecam_aim_set(&a);
                fc_player_point_changed();
                static const char *const what[] = {"X arrow", "Y arrow", "Z arrow"};
                rt_log("freecam: point moved by the gizmo (%s, mouse %+.0f %+.0f px%s) to %.2f %.2f %.2f",
                       part == GZ_RING ? (g_stick ? "stick to surface" : "facing plane") : what[part], mp.x - g.m0.x,
                       mp.y - g.m0.y, part == GZ_RING ? "" : g_cam_shown ? ", shown camera" : ", freecam pose",
                       a.point[0], a.point[1], a.point[2]);
            }
        } else {
            gizmo_drag(v, w, h, image_w, image_h, mp);
        }
    }
    const double *o = g.part != GZ_NONE ? g.pt : a.point;
    double c[2];
    if (!fc_project(v.m, o, v.w, v.h, c)) {   // behind the camera: nothing to draw or grab
        if (g_gzt.part != GZ_NONE) rt_log("freecam: gizmo test: the point is behind the camera");
        g_gzt.part = GZ_NONE;
        return;
    }
    ImVec2 cs((float)(c[0] + v.o.x), (float)(c[1] + v.o.y));
    // the arrows' world length: L pixels for an arrow across the view at the point's distance (row 1 of the
    // view-projection is the view's up axis times 1 / tan(fov / 2))
    const float L = std::max(75 * sc, 60.0f);   // floors: grabbable at a small UI scale
    double depth = fc_mrow(v.m, 3, o), sy = sqrt(v.m[4] * v.m[4] + v.m[5] * v.m[5] + v.m[6] * v.m[6]);
    double k = L * depth / (0.5 * v.h * sy);
    ImVec2 tip[3];
    bool have[3] = {};
    for (int i = 0; i < 3 && std::isfinite(k) && k > 0; i++) {
        double e[3] = {o[0], o[1], o[2]}, s[2];
        e[i] += k;
        if (!fc_project(v.m, e, v.w, v.h, s)) continue;
        tip[i] = ImVec2((float)(s[0] + v.o.x), (float)(s[1] + v.o.y));
        float dx = tip[i].x - cs.x, dy = tip[i].y - cs.y;
        have[i] = sqrtf(dx * dx + dy * dy) > 0.12f * L;   // nearly end on: neither drawn nor grabbed
    }
    gzt_frame(v, cs, tip, have, a);
    // what the mouse is over (not over a panel, the cursor free, not picking an actor)
    int hover = GZ_NONE;
    bool can = g.part == GZ_NONE && !io.WantCaptureMouse && freecam_ui_cursor_free() && !freecam_pick_actor_state() &&
               v.clip.Contains(mp);
    if (can) {
        float dx = mp.x - cs.x, dy = mp.y - cs.y, best = std::max(7 * sc, 8.0f);
        if (sqrtf(dx * dx + dy * dy) <= std::max(9 * sc, 8.0f)) hover = GZ_RING;
        else
            for (int i = 0; i < 3; i++) {
                float dd = have[i] ? seg_dist(mp, cs, tip[i]) : 1e9f;
                if (dd <= best) best = dd, hover = i;
            }
    }
    if (hover != GZ_NONE && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        (hover == GZ_RING || gizmo_cam(aspect, g.cam))) {
        g.part = hover, g.m0 = mp, g.aspect = aspect;
        memcpy(g.start, a.point, sizeof g.start), memcpy(g.pt, a.point, sizeof g.pt);
        ImGui::SetWindowFocus(nullptr);   // Esc is the drag's, not a field's
    }
    int hot = g.part != GZ_NONE ? g.part : hover;
    float thick = std::max(1.5f, 2.5f * sc);
    v.dl->PushClipRect(v.clip.Min, v.clip.Max, true);
    if (g.part >= GZ_X && g.part <= GZ_Z) {   // the axis it slides on, through where it started
        double p0[3] = {g.start[0], g.start[1], g.start[2]}, p1[3] = {g.start[0], g.start[1], g.start[2]};
        p0[g.part] -= 1000, p1[g.part] += 1000;
        line(v, p0, p1, k_axis[g.part] & 0x80ffffffu, v.thick);
    }
    for (int i = 0; i < 3; i++) {
        if (!have[i]) continue;
        ImU32 col = hot == i ? k_axis_hot[i] : k_axis[i];
        float dx = tip[i].x - cs.x, dy = tip[i].y - cs.y, n = sqrtf(dx * dx + dy * dy);
        float ux = dx / n, uy = dy / n, hl = 12 * sc, hw = 5 * sc;   // the head: a triangle ending at the tip
        ImVec2 base(tip[i].x - ux * hl, tip[i].y - uy * hl);
        v.dl->AddLine(cs, base, col, hot == i ? thick * 1.5f : thick);
        v.dl->AddTriangleFilled(tip[i], ImVec2(base.x - uy * hw, base.y + ux * hw),
                                ImVec2(base.x + uy * hw, base.y - ux * hw), col);
    }
    ImU32 ring_col = hot == GZ_RING ? IM_COL32(255, 230, 120, 255) : IM_COL32(240, 240, 240, 230);
    v.dl->AddCircle(cs, 7 * sc, IM_COL32(0, 0, 0, 160), 20, thick + 2);
    v.dl->AddCircle(cs, 7 * sc, ring_col, 20, thick);
    v.dl->AddCircleFilled(cs, 2.5f * sc, ring_col, 12);
    if (g.part == GZ_RING && g_stick) {   // what the drag does, beside the point
        const char *t = "Stick to surface";
        v.dl->AddText(ImVec2(cs.x + 12 * sc, cs.y + 8 * sc), ring_col, t);
    }
    v.dl->PopClipRect();
}
