// Smooth capture mode (fc_capture.c; spec section 6): the timeline's Record button plays the sequence's range once at
// a fixed step. Each frame the game updates is one frame of the sequence and 1/fps s of game time, however long it
// took, and with FREECAM_CAPTURE_PNG each is saved as <FREECAM_CAPTURE_DIR>/<sequence>/f<frame>.png (frame: the
// sequence's, six digits) by background threads. The freecam's panels and the menu overlay are never in the pictures.
#pragma once
#include <stdint.h>

#include "freecam.h"

// Present thread: starts capturing the open sequence under that name; 1 when it started, else 0 and fc_capture_error
// says why.
int fc_capture_start(const char *seq_name);
void fc_capture_stop(void);           // present thread: ends it early; the frames already taken are still written
int fc_capture_active(void);          // any thread: from fc_capture_start until the capture ends
const char *fc_capture_error(void);   // present thread: why the last capture failed or did not start, "" when it did not
int fc_capture_writing(void);         // present thread: 1 while a finished capture still has pictures being written
const char *fc_capture_status(void);  // present thread: the last capture's outcome for the panel, "" before the first

// Each frame (fc_capture.c says how the threads keep step):
void fc_capture_update(void);      // game thread, each frame update while the freecam is on (freecam.c rt_freecam_frame)
int fc_capture_pose(FcPose *out);  // game thread, the camera hooks: 1 with this update's pose while capturing
int fc_capture_time(double *minutes);   // game thread (freecam.c time_of_day): 1 with this update's keyed time of day
// Game thread, the camera hook (freecam.c aim_capture): 1 while capturing, with this update's look-at: the frame's target
// (FC_AIM_*), the point the table holds for it (a point target's; an actor's last known look point, its handle while
// live, else 0, and the actors' epoch it was picked in), its damping and the fixed step, reset on every update of the
// capture's first frame and on the first of a cut's, advance when this update moved to the next frame of the table,
// update (one more each update), gen (one more each capture: the aim starts again with nothing of the last one) and
// the frame number.
typedef struct { int target; double point[3]; uint32_t handle, epoch; double damping, dt; int reset, advance;
                 unsigned update, gen, frame; } FcCapAim;
int fc_capture_aim(FcCapAim *out);
// Replay thread (vk_bokeh.c): -1 while no capture runs, else 1 when any of its frames has the depth of field on
int fc_capture_dof_any(void);
// Replay thread, during a frame: 1 while capturing, with the depth of field of the sequence frame being replayed
int fc_capture_dof(int *on, float *focus, float *strength);
void fc_capture_tick(void);        // present thread, each present while active, instead of flight (freecam.c freecam_tick)
// Finding the first frame's picture (fc_capture.c): while fc_capture_watch, the replay hands each draw to
// fc_capture_draw (vk_exec_draw.c) and each present, after its frame's draws, to fc_capture_rendered (vk_backend.c
// present_image, with the back end's present number), and the present thread names the present it draws
// (vk_backend.c present_main).
struct VkExec;
extern volatile int fc_capture_watch;
void fc_capture_draw(const struct VkExec *ex);
void fc_capture_rendered(uint64_t frame);
void fc_capture_present_frame(uint64_t frame);
// The camera the picture being presented was rendered with, for the path preview and the camera ghosts
// (ui/freecam_ghosts.cpp, fc_math.h fc_view_proj_gl). Present thread: 1 with the first 28 floats of that frame's
// scene camera block (the view and the projection), 0 when it is not known (the first frames after asking: each call
// asks for the frames to come, for half a second). The replay finds it while asked: fc_view_watch, fc_capture_pass at
// each pass begin (vk_exec.c), fc_capture_draw and fc_capture_rendered as above.
int fc_capture_view(float cam[28]);
extern volatile int fc_view_watch;
void fc_capture_pass(const struct VkExec *ex);
// Any thread: keeps the replay finding that camera for the next half second, as fc_capture_view does (fc_depth.c).
void fc_capture_view_want(void);
// Replay thread, as a pass ends (fc_depth.c fc_depth_copy): 1 with the camera of that pass's draws when it is the
// frame's G-buffer pass (fc_capture_pass's) and its camera was read, else 0.
int fc_capture_pass_cam(const struct VkExec *ex, float cam[28]);
// The present path (gfx_present.c), after fc_capture_tick in the same present: 1 when this present is a captured
// frame to save, which it copies before drawing the overlay and hands to fc_capture_frame.
int fc_capture_take(void);
// Present thread: the RGBA picture of the frame fc_capture_take asked for (malloc'd, w x h; the writer frees it), or
// NULL when it could not be read back, which stops the capture. Waits while the writers' queue is full.
void fc_capture_frame(uint8_t *rgba, int w, int h);
