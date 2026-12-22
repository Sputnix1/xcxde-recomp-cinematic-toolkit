// Smooth capture mode (fc_capture.h; spec section 6).
//
// The game step: freecam_set_fixed_step gives the frame hook (freecam.c rt_freecam_frame, fc_step_scale) and the
// patch page's step (frame_rate.c frame_step_fixed) exactly 1/fps per frame, so a slow frame costs wall time, not
// motion. A cutscene starting ends the capture with a message (fc_capture_tick), as does a present that never reached
// the overlay (a minimised or resized window: the frames after it would carry the wrong numbers) or a picture of
// another size than the first.
//
// The camera: at the start the sequencer plays the whole range in capture mode (fc_player_tick, one frame per tick)
// into a table of poses, and from then on the game thread takes the next pose of the table at each frame update
// (fc_capture_update), which the camera hooks use in place of the freecam's (fc_capture_pose). The sequence's keyed
// time of day goes into the table beside each pose, and the same update writes it to the clock (fc_capture_time,
// freecam.c time_of_day), so each captured frame shows the time keyed for it. Two things in the table are not finished
// there: a frame with a look-at target has its yaw and pitch computed by the game thread at its update, from where the
// player or the picked actor is then, followed with the frame's damping one fixed step per frame (fc_capture_aim,
// freecam.c aim_capture), because they move in game time, which the pre-sampling cannot see; and each frame's depth
// of field is read by the replay of the frame that shows it (fc_capture_dof, vk_bokeh.c), which counts the frames the
// same way the present thread does below, because the renderer runs a varying number of frames behind the update that set the camera. The present
// thread cannot do it: a run with it advancing the sequence on each present showed repeated and skipped poses, as the guest
// render thread's present lands now just after the update that follows it and now just before it.
//
// The pictures: the game renders and presents each update once, in order (2026-12-03: captures whose frames alternate
// between looking down and level, "freecam capture <n> <fps> blink", alternated without a break), so from the present
// of the table's first update on, every present while not suspended is the next frame, up to the range's length.
// Which present that is cannot be counted: how many presents are in flight between the game thread and the present
// thread changes from run to run (a drain followed by a fixed skip started one capture on its first frame and the next
// one a frame early). So it is read from the pictures themselves: the first ARM updates hold the first pose raised by
// MARK units, and the replay (fc_capture_draw, on the draws of each frame) finds the camera each frame was rendered
// from in the scene camera block (freecam_probe.c, vk_upscale.c); the first present after the raised ones whose camera
// is the first pose's is the first frame. The present thread learns each present's frame number from the back end
// (vk_backend.c present_main, fc_capture_present_frame). Five captures in a row started on their first frame this
// way, and when the camera block is never read, the capture stops with a message after FIND_PRESENTS presents.
//
// gfx_present.c copies the swapchain image of each such present before the overlay is drawn (no panels, menu or overlay
// text in it), converts it to RGBA and hands it to fc_capture_frame, which queues it for the writer threads; the
// present waits while QUEUE frames are queued, so no frame is dropped, and the game with it. A writer encodes a PNG
// (RGB, Paeth rows, mod_zip.c mod_deflate; our own encoder so the capture needs no PNG library and reuses the deflate the mod zip
// code already has; one fixed-Huffman block is fast enough for the writers to keep up) and writes it; a failure stops the capture with the reason in the panel.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fc_capture.h"
#include "fc_depth.h"
#include "fc_doc.h"
#include "fc_player.h"
#include "freecam.h"
#include "host.h"
#include "mod_zip.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk.h"
#include "vk_exec.h"

#define ARM 4                   // updates that hold the first pose, raised, before the table rolls
#define MARK 1.0                // how far the held pose is raised: never in a saved picture
#define EYE_EPS2 0.04           // squared distance within which a rendered camera is a pose's (float matrices)
#define FIND_PRESENTS 60        // presents after the start within which the first frame must show
#define CAM_SIZE 0x300u         // the scene camera block, vertex stage c3 (freecam_probe.c, vk_upscale.c)
#define WRITERS 4               // PNG encoding takes longer than a frame: frames are encoded side by side
#define QUEUE (2 * WRITERS)     // frames waiting for a writer (about 15 MB each at 2560x1440)

static volatile int active;          // written by the present thread
static volatile int fail_req;        // any thread: a failure stops the capture at the next tick
static PlatMutex lk = PLAT_MUTEX_INIT;   // the queue, err_raw
static PlatCond cv = PLAT_COND_INIT;     // a job queued or taken
static char err_raw[256];                // the first failure's reason, under lk

// The poses of the range's frames, written by the present thread before the capture starts and read by the game
// thread while it runs; kept between captures and grown only at a start, when no capture runs.
static FcPose *table;
static double *table_time;   // each frame's keyed time of day in minutes, NAN when the sequence keys none
// its depth of field, and its look-at (fc_player.h FcPlayAim, finished by the game thread: fc_capture_aim)
typedef struct {
    float focus, strength; uint8_t dof_on, aim, reset; float damping; uint32_t handle, epoch; double pt[3];
} Extra;
static Extra *table_extra;
static int table_dof_any;    // a frame has the depth of field on
static volatile unsigned cap_gen;   // present thread: one more per start (the replay's count starts again)
static int table_n, table_cap;
static unsigned updates;   // game thread (reset while inactive): updates since the start
static FcPose game_pose;   // game thread: this update's pose
static double game_time;   // game thread: this update's time of day, NAN none
static FcCapAim game_aim;  // game thread: this update's look-at
static unsigned game_k = ~0u, game_update;   // game thread: the table frame of the last update; updates ever
static int game_pose_on;

// Present thread only
static char err[256], status[PLAT_PATH_MAX + 128], dir[PLAT_PATH_MAX];
static int png, take, take_frame, finishing, frames, fps, start_frame;
static int found, held, looked;   // the first frame's present found; a raised one seen; presents looked at
static uint64_t present_frame, last_frame;   // the back end's number of the present being drawn; of the last frame
static int frames_w, frames_h;   // the size of the first picture saved
static FcPlayer saved;

typedef struct { uint8_t *rgba; int w, h; char path[PLAT_PATH_MAX + 16]; } Job;
static Job queue[QUEUE];
static int q_head, q_n, writers_started;
static int busy;       // frames a writer has taken and not finished (lk)
static int draining;   // the capture has ended and the status counts the frames still being written

static void fail(const char *fmt, const char *arg) {
    plat_mutex_lock(&lk);
    if (!err_raw[0]) snprintf(err_raw, sizeof err_raw, fmt, arg);
    plat_mutex_unlock(&lk);
    __atomic_store_n(&fail_req, 1, __ATOMIC_RELEASE);
}

int fc_capture_active(void) { return __atomic_load_n(&active, __ATOMIC_ACQUIRE); }
const char *fc_capture_error(void) { return err; }
static int writing(void) {
    plat_mutex_lock(&lk);
    int n = q_n + busy;
    plat_mutex_unlock(&lk);
    return n;
}

int fc_capture_writing(void) { return draining && writing() > 0; }

// After a finished capture the writers still hold pictures: the status counts them and says "Captured" only when the
// queue is empty, so nobody quits the game and truncates the last frames.
const char *fc_capture_status(void) {
    if (draining) {
        int n = writing();
        if (n) snprintf(status, sizeof status, "Writing the last %d pictures to %s, do not quit yet", n, dir);
        else snprintf(status, sizeof status, "Captured %d frames%s%s", frames, png ? " to " : "", png ? dir : ""), draining = 0;
    }
    return status;
}

// ---- PNG: 8-bit RGB, every row Paeth-filtered, one fixed-Huffman deflate block
static uint8_t paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (uint8_t)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

static void be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}

static size_t chunk(uint8_t *out, const char *type, const uint8_t *data, uint32_t n) {   // data may already sit at out + 8
    be32(out, n);
    memcpy(out + 4, type, 4);
    if (n && data != out + 8) memmove(out + 8, data, n);
    be32(out + 8 + n, mod_crc32(out + 4, n + 4));
    return 12 + (size_t)n;
}

static int write_png(const char *path, const uint8_t *rgba, int w, int h) {
    size_t row = 1 + 3 * (size_t)w, n = row * (size_t)h, cap = n + n / 8 + 1024;
    uint8_t *raw = malloc(n), *out = malloc(8 + 25 + 12 + 6 + cap + 12);
    if (!raw || !out) {
        free(raw), free(out);
        return 0;
    }
    for (int y = 0; y < h; y++) {
        uint8_t *o = raw + row * (size_t)y;
        const uint8_t *p = rgba + 4 * (size_t)w * (size_t)y, *u = y ? p - 4 * (size_t)w : p;
        o[0] = 4;   // Paeth
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) {
                int a = x ? p[4 * x - 4 + c] : 0, b = y ? u[4 * x + c] : 0, d = x && y ? u[4 * x - 4 + c] : 0;
                o[1 + 3 * x + c] = (uint8_t)(p[4 * x + c] - paeth(a, b, d));
            }
    }
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    memcpy(out, sig, 8);
    size_t at = 8;
    uint8_t ihdr[13] = {0, 0, 0, 0, 0, 0, 0, 0, 8, 2, 0, 0, 0};   // 8-bit RGB
    be32(ihdr, (uint32_t)w), be32(ihdr + 4, (uint32_t)h);
    at += chunk(out + at, "IHDR", ihdr, 13);
    uint8_t *z = out + at + 8;   // the IDAT's data, built in place: zlib header, raw deflate, Adler-32
    z[0] = 0x78, z[1] = 0x01;
    size_t zn = mod_deflate(raw, n, z + 2, cap);
    int ok = zn > 0;
    if (ok) {
        uint64_t a = 1, b = 0;   // Adler-32, reduced every 4096 bytes (b stays far below 2^64)
        for (size_t i = 0; i < n; i++) {
            a += raw[i], b += a;
            if ((i & 4095) == 4095) a %= 65521, b %= 65521;
        }
        be32(z + 2 + zn, (uint32_t)((b % 65521) << 16 | a % 65521));
        at += chunk(out + at, "IDAT", z, (uint32_t)(zn + 6));
        at += chunk(out + at, "IEND", NULL, 0);
        ok = plat_file_write(path, out, at);
    }
    free(raw), free(out);
    return ok;
}

static void writer_main(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    for (;;) {
        plat_mutex_lock(&lk);
        while (!q_n) plat_cond_wait(&cv, &lk);
        Job j = queue[q_head];
        q_head = (q_head + 1) % QUEUE, q_n--, busy++;
        plat_cond_broadcast(&cv);
        plat_mutex_unlock(&lk);
        // after a failure the rest is dropped: the disk that refused one frame refuses the next
        if (!__atomic_load_n(&fail_req, __ATOMIC_ACQUIRE) && !write_png(j.path, j.rgba, j.w, j.h))
            fail("Could not write %s (disk full or no permission?)", j.path);
        free(j.rgba);
        plat_mutex_lock(&lk);
        busy--;
        plat_mutex_unlock(&lk);
    }
}

// ---- the camera each present was rendered from (fc_capture.c's comment at the top)
volatile int fc_capture_watch;
static float eye_first[3], eye_held[3];   // written before fc_capture_watch is set
static int frame_seen;                    // replay: this frame's draws: 1 the held camera, 2 the first frame's
static struct { volatile uint64_t frame; volatile int seen; } ring[16];

// ---- the camera each presented picture was rendered with, for the overlay (fc_capture_view). While asked for, each
// pass begin (vk_exec.c vk_exec_pass_begin) looks for the frame's G-buffer pass (five or more colour targets with the
// light target, and the D32 scene depth: the test vk_bokeh.c vk_bokeh_pass and vk_upscale.c vk_upscale_pass make, the
// largest in the frame when there are more), and the first of that pass's draws with the scene camera block in the
// submit's snapshot gives the camera (fc_capture_draw), published with the frame's present number as the frame ends
// (fc_capture_rendered).
volatile int fc_view_watch;                // replay thread: the overlay asked within the last half second
static uint64_t view_asked_ns;             // present thread writes, replay thread reads
static VkImage view_depth;                 // replay: this frame's scene depth, VK_NULL_HANDLE none yet
static uint32_t view_depth_w;
static int view_taken;                     // replay: the camera of view_depth's pass was read
static int view_in_pass;                   // replay: the pass open now is that G-buffer pass
static float view_cam[28];
static struct { volatile uint64_t frame; float cam[28]; } vring[16];
static PlatMutex vlk = PLAT_MUTEX_INIT;    // vring: the replay writes it as a frame ends, the present thread reads

void fc_capture_pass(const VkExec *ex) {
    const VkExecTarget *z = &ex->depth;
    view_in_pass = 0;   // any other pass, the same depth image's later ones included, cannot give the camera
    if (!fc_view_watch || ex->pass_ncolor < 5 || !z->image || z->samples > 1 || z->width < 320 ||
        z->width < view_depth_w || (z->format != VK_FORMAT_D32_SFLOAT && z->format != VK_FORMAT_D32_SFLOAT_S8_UINT))
        return;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (t->image && t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && t->width == z->width &&
            t->height == z->height && !t->is3d && t->samples <= 1) {
            if (z->image == view_depth) view_in_pass = 1;   // the G-buffer pass begun again
            else if (z->width > view_depth_w)
                view_depth = z->image, view_depth_w = z->width, view_taken = 0, view_in_pass = 1;
            return;
        }
    }
}

void fc_capture_view_want(void) { __atomic_store_n(&view_asked_ns, plat_now_ns(), __ATOMIC_RELEASE); }

int fc_capture_pass_cam(const VkExec *ex, float cam[28]) {
    if (!view_in_pass || !view_taken || ex->depth.image != view_depth) return 0;
    memcpy(cam, view_cam, sizeof view_cam);
    return 1;
}

int fc_capture_view(float cam[28]) {
    uint64_t f = present_frame;
    fc_capture_view_want();
    plat_mutex_lock(&vlk);
    unsigned i = (unsigned)(f % 16);
    int ok = f && vring[i].frame == f;
    if (ok) memcpy(cam, vring[i].cam, sizeof vring[i].cam);
    plat_mutex_unlock(&vlk);
    return ok;
}

void fc_capture_draw(const VkExec *ex) {
    const p_bind_buf *b = &ex->ubo[0][0];
    if (b->size != CAM_SIZE || !b->addr) return;
    int view = fc_view_watch && !view_taken && view_in_pass && ex->depth.image == view_depth;
    if (!fc_capture_watch && !view) return;
    const float *f = (const float *)vk_usnap_bytes(b->addr, CAM_SIZE);
    // the overlay's camera from the submit's snapshot only: guest memory may already hold the next frame's camera,
    // and without one the overlay keeps the freecam's pose
    if (view && f && f[24] == 0 && f[25] == 0 && f[26] == -1.0f && f[27] == 0)
        memcpy(view_cam, f, sizeof view_cam), view_taken = 1;
    if (!fc_capture_watch) return;
    VkMemSpan ms;
    if (!f && vk_mem_resolve(b->addr, CAM_SIZE, &ms)) f = (const float *)(uintptr_t)b->addr;
    if (!f || f[24] != 0 || f[25] != 0 || f[26] != -1.0f || f[27] != 0) return;   // a perspective projection's row
    double dh = 0, d1 = 0;
    for (int j = 0; j < 3; j++) {   // rows 0-2: the view (world to view); the camera sits at -R^T t
        double e = -((double)f[j] * f[3] + (double)f[4 + j] * f[7] + (double)f[8 + j] * f[11]);
        dh += (e - eye_held[j]) * (e - eye_held[j]), d1 += (e - eye_first[j]) * (e - eye_first[j]);
    }
    if (dh < EYE_EPS2 && dh < d1) frame_seen |= 1;
    else if (d1 < EYE_EPS2) frame_seen |= 2;
}

// The replay's own count of the frames (fc_capture_dof): the same test as fc_capture_tick's on what the frame's draws
// showed, made as each frame ends; from the first frame on, the back end's present numbers run one a frame (a gap stops
// the capture), so the frame being replayed is its number less the first's.
static unsigned rp_gen;           // the capture counted for
static int rp_held;               // a raised frame was replayed
static uint64_t rp_first, rp_last;   // the first frame's present number (0 not yet); the last frame replayed

static void replay_count(uint64_t frame, int seen) {
    unsigned g = __atomic_load_n(&cap_gen, __ATOMIC_ACQUIRE);
    if (g != rp_gen) rp_gen = g, rp_held = 0, rp_first = 0;
    if (!fc_capture_active()) return;
    if (!rp_first) {
        if (seen & 1) rp_held = 1;
        else if (rp_held && (seen & 2)) rp_first = frame;
    }
    rp_last = frame;
}

int fc_capture_dof_any(void) { return fc_capture_active() ? table_dof_any : -1; }

int fc_capture_dof(int *on, float *focus, float *strength) {
    if (!fc_capture_active() || rp_gen != __atomic_load_n(&cap_gen, __ATOMIC_ACQUIRE) || !table_n) return 0;
    // before the first frame (the raised ones, and the first itself while its draws run) the first frame's look
    int64_t k = rp_first ? (int64_t)(rp_last + 1 - rp_first) : 0;
    k = k < 0 ? 0 : k >= table_n ? table_n - 1 : k;
    const Extra *e = &table_extra[k];
    *on = e->dof_on, *focus = e->focus, *strength = e->strength;
    return 1;
}

void fc_capture_rendered(uint64_t frame) {
    int s = frame_seen;
    frame_seen = 0;
    fc_depth_frame(frame);   // the depth under the mouse read in this frame's G-buffer pass (fc_depth.c)
    if (view_taken) {
        plat_mutex_lock(&vlk);
        unsigned i = (unsigned)(frame % 16);
        memcpy(vring[i].cam, view_cam, sizeof view_cam);
        vring[i].frame = frame;
        plat_mutex_unlock(&vlk);
    }
    view_depth = VK_NULL_HANDLE, view_depth_w = 0, view_taken = view_in_pass = 0;
    uint64_t asked = __atomic_load_n(&view_asked_ns, __ATOMIC_ACQUIRE);
    fc_view_watch = asked && plat_now_ns() - asked < 500000000ull;
    replay_count(frame, s);
    if (!__atomic_load_n(&fc_capture_watch, __ATOMIC_ACQUIRE)) return;
    unsigned i = (unsigned)(frame % 16);
    ring[i].frame = 0;   // never read half written: the frame number goes in last
    __atomic_store_n(&ring[i].seen, s, __ATOMIC_RELEASE);
    __atomic_store_n(&ring[i].frame, frame, __ATOMIC_RELEASE);
}

void fc_capture_present_frame(uint64_t frame) { present_frame = frame; }

static int rendered(uint64_t frame) {   // present thread: what fc_capture_rendered noted for that present, else 0
    unsigned i = (unsigned)(frame % 16);
    if (!frame || __atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) != frame) return 0;
    int s = __atomic_load_n(&ring[i].seen, __ATOMIC_ACQUIRE);
    return __atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) == frame ? s : 0;
}

// ---- start and stop (present thread)
static void stop(void) {
    if (!fc_capture_active()) return;
    __atomic_store_n(&active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&fc_capture_watch, 0, __ATOMIC_RELEASE);
    take = 0;
    freecam_set_fixed_step(0);
    FcPlayer *pl = fc_player();
    pl->capture = 0, pl->playing = 0;
    pl->loop = saved.loop, pl->dir = saved.dir, pl->view_from_freecam = saved.view_from_freecam;
    fc_player_goto(saved.frame);   // the playhead back where it was
    if (frames) freecam_set(&table[frames - 1]);   // the view stays on the last pose saved
    rt_log("freecam: capture %s after %d frames%s%s", finishing ? "done" : "stopped", frames, err[0] ? ": " : "", err);
}

static int refuse(const char *fmt, const char *arg) {
    snprintf(err, sizeof err, fmt, arg);
    snprintf(status, sizeof status, "%s", err);
    rt_log("freecam: capture: %s", err);
    return 0;
}

int fc_capture_start(const char *seq_name) {
    if (fc_capture_active()) return 1;
    err[0] = status[0] = 0, draining = 0;
    plat_mutex_lock(&lk);
    err_raw[0] = 0;
    plat_mutex_unlock(&lk);
    __atomic_store_n(&fail_req, 0, __ATOMIC_RELEASE);
    const FcSeq *s = &fc_doc()->seq;
    if (!freecam_on()) return refuse("%s", "Turn the freecam on to capture");
    if (!seq_name[0] || seq_name[0] == '.' || strpbrk(seq_name, "/\\")) return refuse("%s", "Name the sequence to capture");
    // an actor reference lives for one play session (a loaded file's, a lost one's): its shot must be picked again
    int lost = fc_player_lost_shot();
    if (lost) {
        char m[64];
        snprintf(m, sizeof m, "Pick the actor again for shot %d", lost);
        return refuse("%s", m);
    }
    int n = s->end - s->start;
    if (n > table_cap) {
        FcPose *t = realloc(table, sizeof *t * (size_t)n);
        if (t) table = t;
        double *tt = realloc(table_time, sizeof *tt * (size_t)n);
        if (tt) table_time = tt;
        Extra *te = realloc(table_extra, sizeof *te * (size_t)n);
        if (te) table_extra = te;
        if (!t || !tt || !te) return refuse("%s", "No memory for the capture");
        table_cap = n;
    }
    png = cfg_bool("XCX_FREECAM_CAPTURE_PNG");
    if (png) {
        const char *d = cfg_get("XCX_FREECAM_CAPTURE_DIR");
        char base[PLAT_PATH_MAX];
        if (d && *d) {
            snprintf(base, sizeof base, "%s", d);
        } else if (plat_exe_path(base, sizeof base) && plat_last_sep(base)) {   // <game>/captures, beside the exe
            *plat_last_sep(base) = 0;
            size_t len = strlen(base);
            snprintf(base + len, sizeof base - len, "/captures");
        } else {
            snprintf(base, sizeof base, "captures");
        }
        snprintf(dir, sizeof dir, "%s/%s", base, seq_name);
        plat_file_mkdir_p(dir);
        if (!plat_dir_exists(dir)) return refuse("Could not create the capture folder %s", dir);
        for (; writers_started < WRITERS; writers_started++)
            if (!plat_thread_spawn(writer_main, NULL, "freecam capture", 0)) break;
        if (!writers_started) return refuse("%s", "Could not start the capture's writer thread");
    }
    // the table: the sequencer in capture mode plays each frame of the range onto the freecam once
    FcPlayer *pl = fc_player();
    saved = *pl;
    fps = s->fps > 0 ? s->fps : 30;
    pl->dir = 1, pl->loop = 0, pl->view_from_freecam = 0, pl->playing = 1, pl->capture = 1;
    pl->frame = s->start - 1;   // one frame before the range: the first tick plays its first frame
    table_dof_any = 0;
    for (int i = 0; i < n; i++) {
        fc_player_tick(0), freecam_get(&table[i]), table_time[i] = freecam_time_playing();
        FcDof d;
        freecam_dof_get(&d);
        FcPlayAim a;
        fc_player_aim(&a);
        table_extra[i] = (Extra){(float)d.focus, (float)d.strength, (uint8_t)d.on, (uint8_t)a.target,
                                 (uint8_t)(a.reset || i == 0), (float)a.damping, a.handle, a.epoch,
                                 {a.point[0], a.point[1], a.point[2]}};
        table_dof_any |= d.on;
    }
    freecam_set(&table[0]);
    pl->playing = 0;
    table_n = n, start_frame = s->start;
    take = finishing = frames = 0;
    __atomic_add_fetch(&cap_gen, 1, __ATOMIC_ACQ_REL);
    updates = 0, found = held = looked = 0, frames_w = frames_h = 0;
    for (int i = 0; i < 3; i++) eye_first[i] = (float)table[0].pos[i], eye_held[i] = eye_first[i] + (i == 1 ? MARK : 0);
    __atomic_store_n(&fc_capture_watch, 1, __ATOMIC_RELEASE);
    freecam_set_fixed_step(1.0 / fps);
    __atomic_store_n(&active, 1, __ATOMIC_RELEASE);
    snprintf(status, sizeof status, "Capturing");
    rt_log("freecam: capture of %s, frames %d..%d at %d fps%s%s", seq_name, s->start, s->end - 1, fps,
           png ? ", PNGs to " : ", no PNGs (FREECAM_CAPTURE_PNG=0)", png ? dir : "");
    return 1;
}

void fc_capture_stop(void) {
    if (!fc_capture_active()) return;
    stop();
    snprintf(status, sizeof status, "Capture stopped after %d frames%s%s", frames, png ? " in " : "", png ? dir : "");
}

// ---- each frame
void fc_capture_update(void) {
    game_pose_on = 0;
    if (!fc_capture_active() || freecam_suspended()) return;   // a cutscene: the table waits
    unsigned u = updates++, k = u < ARM ? 0 : u - ARM;
    k = k < (unsigned)table_n ? k : (unsigned)table_n - 1;   // the last pose holds
    if (!u) game_k = ~0u;
    const Extra *x = &table_extra[k];
    // the first frame resets on each of its updates (the raised ones too), so an update the camera hook missed
    // cannot leave the aim of anything before it
    game_aim = (FcCapAim){x->aim, {x->pt[0], x->pt[1], x->pt[2]}, x->handle, x->epoch, x->damping, 1.0 / fps,
                          k == 0 || (x->reset && k != game_k), k != game_k, ++game_update,
                          __atomic_load_n(&cap_gen, __ATOMIC_ACQUIRE), (unsigned)start_frame + k};
    game_k = k;
    game_pose = table[k], game_time = table_time[k], game_pose_on = 1;
    if (u < ARM) game_pose.pos[1] += MARK;
}

// The pose flag is only cleared by fc_capture_update, which runs while the freecam is on; a capture stopped with F3
// would leave it set, so each reader also asks whether a capture is running and the flag cannot leak into the next
// time the freecam turns on (freecam.c rt_freecam_frame).
int fc_capture_pose(FcPose *out) {
    if (!game_pose_on || !fc_capture_active()) return 0;
    *out = game_pose;
    return 1;
}

int fc_capture_aim(FcCapAim *out) {
    if (!game_pose_on || !fc_capture_active()) return 0;
    *out = game_aim;
    return 1;
}

int fc_capture_time(double *minutes) {
    if (!game_pose_on || !fc_capture_active() || !isfinite(game_time)) return 0;
    *minutes = game_time;
    return 1;
}

static void stop_failed(void) {
    plat_mutex_lock(&lk);
    snprintf(err, sizeof err, "%s", err_raw);
    plat_mutex_unlock(&lk);
    stop();
    snprintf(status, sizeof status, "Capture stopped after %d frames: %s", frames, err);
}

void fc_capture_tick(void) {
    if (!fc_capture_active()) return;
    if (__atomic_load_n(&fail_req, __ATOMIC_ACQUIRE)) {
        stop_failed();
        return;
    }
    if (finishing) {
        stop();
        draining = 1;   // fc_capture_status words the outcome once the writers are done
        return;
    }
    if (menu_is_open()) {   // Esc or F1: the settings menu would be in the frames and the game may pause under it
        fc_capture_stop();
        return;
    }
    // A cutscene's camera drives the view from the update that saw it on (freecam.c rt_freecam_camera, before this
    // present), and the game and present threads would see the time-based suspension at different moments: the
    // capture ends here rather than save a cutscene picture or count frames the table did not take.
    if (freecam_suspended()) {
        fail("%s", "A cutscene started");
        stop_failed();
        return;
    }
    if (!found) {   // the first frame's present: the first after a raised one with the first pose's camera
        int seen = rendered(present_frame);
        if (seen & 1) held = 1;
        else if (held && (seen & 2)) found = 1, __atomic_store_n(&fc_capture_watch, 0, __ATOMIC_RELEASE);
        if (!found && ++looked == FIND_PRESENTS)
            fail("%s", "The first frame was not found in the pictures (the scene camera was not read)");
        if (!found) return;
    } else if (present_frame == last_frame) {   // the same picture again (the text entry repeats it): not a frame
        return;
    } else if (present_frame != last_frame + 1) {
        // the back end numbers every present the game makes, so a gap is one that never reached the overlay
        // (gfx_present.c present_image: minimised, the swapchain rebuilt, acquire failed; vk_backend.c: no colour
        // image) while the game thread took its pose: every later picture would carry the wrong frame number
        fail("%s", "A frame was not shown (the window was minimised or resized?)");
        stop_failed();
        return;
    }
    last_frame = present_frame;
    take_frame = start_frame + frames, take = png;   // this present shows the next frame
    if (++frames == table_n) finishing = 1;          // the last: the capture ends at the next present
}

int fc_capture_take(void) {
    int t = take;
    take = 0;
    return t && fc_capture_active();
}

void fc_capture_frame(uint8_t *rgba, int w, int h) {
    if (!rgba) {
        fail("%s", "No memory to read a captured frame back");
        return;
    }
    if (!frames_w) frames_w = w, frames_h = h;
    if (w != frames_w || h != frames_h) {   // a sequence of pictures of one size (ffmpeg's image input needs it)
        free(rgba);
        fail("%s", "The window changed size during the capture");
        return;
    }
    Job j = {rgba, w, h, ""};
    snprintf(j.path, sizeof j.path, "%s/f%06d.png", dir, take_frame);
    plat_mutex_lock(&lk);
    while (q_n == QUEUE && !__atomic_load_n(&fail_req, __ATOMIC_ACQUIRE)) plat_cond_wait(&cv, &lk);
    if (q_n == QUEUE) {   // a writer failed and the capture stops: nothing more is written
        plat_mutex_unlock(&lk);
        free(rgba);
        return;
    }
    queue[(q_head + q_n) % QUEUE] = j;
    q_n++;
    plat_cond_broadcast(&cv);
    plat_mutex_unlock(&lk);
}
