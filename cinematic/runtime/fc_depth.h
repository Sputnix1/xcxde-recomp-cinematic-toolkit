// The scene depth under the mouse as a world point (fc_depth.c), for the look-at point's Stick to surface option
// (spec "Point gizmo and Stick to surface"). The present thread asks for a place on the game picture; the replay copies the
// scene depth there from the frame's G-buffer pass with the camera of that pass's draws; the present thread turns the
// pair into a world point (fc_math.h fc_unproject_gl) once the GPU has written it.
#pragma once
#include <stdint.h>

struct VkExec;
// Present thread (one asker at a time): asks for the depth at u, v, 0..1 across the game picture from its top left:
// the rectangle the picture is shown in (ui/freecam_ghosts.cpp: gfx_fit_rect, then freecam_ui_game_rect), which is
// not the whole window when the panels are docked or the picture is letterboxed; the caller turns the mouse into it.
// The replay copies it each frame for half a second after the last ask; asking again at the same place keeps it going.
void fc_depth_ask(double u, double v);
// Present thread: 1 with the world point the last ask's place shows (unprojected with the same frame's camera, the
// newest frame the GPU finished), 0 for the sky (or a point not in front of the camera), -1 still pending; it stays
// -1 while nothing can be read (no G-buffer pass with a known camera, a depth mode other than the game's, a depth
// format other than D32_SFLOAT or D32_SFLOAT_S8_UINT).
int fc_depth_result(double world[3]);
// Replay thread, as each pass ends (vk_exec.c vk_exec_pass_end): after the frame's G-buffer pass, while asked, copies
// the 3x3 texels round the asked place, and that pass's camera, for the present thread.
void fc_depth_copy(struct VkExec *ex);
// Replay thread, as each frame ends (fc_capture.c fc_capture_rendered): what this frame copied becomes readable once
// its submission is done.
void fc_depth_frame(uint64_t frame);
