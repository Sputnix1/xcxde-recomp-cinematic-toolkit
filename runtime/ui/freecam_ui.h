// The freecam's panels (ui/freecam_ui.cpp, Dear ImGui): Properties now, the timeline later. F4 shows and hides them
// while the freecam is on. While they show, the cursor is free for them and the mouse looks only while the right
// button is held outside them (as in Blender's and Unreal's viewports); hidden, the cursor is captured as before.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int freecam_ui_visible(void);          // any thread
void freecam_ui_toggle(void);          // F4
int freecam_ui_wants_keyboard(void);   // a panel text field has the keyboard: no flying, keys and text go to it
int freecam_ui_cursor_free(void);      // input.c input_cursor_allowed: the cursor stays free for the panels
int freecam_ui_mouse_over(void);       // the mouse is over a panel: its keys (R resets a field) are the panel's
// The mouse cursor the panels ask for (an ImGuiMouseCursor, 0 the arrow): ui/menu_sdl.cpp shows it on each motion.
int freecam_ui_cursor(void);
// Window thread, each mouse button event (input_sdl.c): 1 when the right button starts or ends mouse look.
int freecam_ui_mouse_button(int right, int down);
// Present thread, between ImGui::NewFrame and ImGui::Render (ui/menu.cpp menu_overlay_frame); image_w x image_h is the
// game picture this present shows (its crop), w x h the window.
void freecam_ui_layout(uint64_t frame, int w, int h, int image_w, int image_h, float scale);
// ui/freecam_ghosts.cpp, from freecam_ui_layout before the panels: the sequence's paths and camera ghosts in the picture
void freecam_ghosts_draw(int w, int h, int image_w, int image_h);
// ui/freecam_ghosts.cpp: the picked actor's ring (and every candidate's while picking), as the ghosts never in captures
void freecam_actor_overlay(int w, int h, int image_w, int image_h);
// ui/freecam_ghosts.cpp: the world ray (origin, direction) under the window point (mx, my) of the game picture, from the
// shown picture's camera; 0 outside the picture
int freecam_pick_ray(int w, int h, int image_w, int image_h, float mx, float my, double origin[3], double dir[3]);
// ui/freecam_ghosts.cpp, from freecam_ui_layout: the look-at point's gizmo (drawn, hovered, dragged); sc the UI scale
void freecam_gizmo_frame(int w, int h, int image_w, int image_h, float sc);
// Stick to surface (the panel's toggle): set 0 or 1, or -1 to leave it; the setting after
int freecam_gizmo_stick(int set);
// 1 while the gizmo drags the point, with where it is now (point may be NULL); the point the camera looks at changes
// when the drag ends
int freecam_gizmo_dragging(double point[3]);
// The test plan's gizmo drag (freecam.c plan_point "freecam gizmo"): part 0..2 an arrow (X, Y, Z), 3 the ring; dx, dy
// the mouse's move in picture widths and heights; esc: Esc before letting go; part -1 stops it. Busy until it has
// logged the point.
void freecam_gizmo_test(int part, double dx, double dy, int esc);
int freecam_gizmo_test_busy(void);
// The UI test (XCX_FREECAM_UI_TEST): the screenshot path this frame wants, else NULL (ui/menu.cpp hands it on).
const char *freecam_ui_test_shot(void);
// Each present before the overlay decides whether to lay anything out (the UI test shows the panels from here).
void freecam_ui_frame(uint64_t frame);
// The present path (gfx_present.c), each present: while the panels show docked (FREECAM_DOCK), the rectangle {x, y, w, h}
// of a dw x dh swapchain image the cw x ch game picture goes into: its aspect ratio, as large as fits left of the
// Properties panel and above the timeline, in the top-left corner. 0 when not docked (the picture fills the window).
int freecam_ui_game_rect(int cw, int ch, int dw, int dh, int out[4]);
void freecam_ui_save(void);
void freecam_ui_capture(const char *name);   // the Record button (NULL: the sequence's name): smooth capture (fc_capture.h)
// I over a keyable panel field: its FC_G_* group (fc_seq.h), else 0 (any thread)
unsigned freecam_ui_key_hover(void);
// A key transform or clip drag in the timeline or Graph Editor is under way (present thread): global keys wait
int freecam_ui_busy(void);
void freecam_timeline_cancel(void);    // ends it (the panels hide)
int freecam_ui_key_frame_live(void);   // the Selected key's frame field previews a move (counts as busy)            // Ctrl+S: the open sequence under its name in <profile>/freecam
// ui/freecam_timeline.cpp: the timeline and dope sheet, docked at the bottom, left of the Properties panel
void freecam_timeline_layout(int w, int h, float scale, float right_reserve, float height);

#ifdef __cplusplus
}
// ImGui's item hooks (ui/menu.cpp, IMGUI_ENABLE_TEST_ENGINE): the layout check of the freecam's windows
// (C++ linkage whatever block includes this header: ui/menu.cpp includes it inside extern "C")
extern "C++" {
struct ImGuiContext;
struct ImRect;
void freecam_ui_item_add(ImGuiContext *ctx, unsigned int id, const ImRect &bb);
void freecam_ui_item_info(ImGuiContext *ctx, unsigned int id, const char *label);
}
#endif
