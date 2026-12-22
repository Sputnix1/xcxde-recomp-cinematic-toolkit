// Freecam reverse-engineering probe (XCX_FREECAM_PROBE=1, temporary, Linux): finds where the game keeps the camera.
// The replay hands every draw here (vk_exec_draw.c); the scene camera block is the vertex stage's c3 of 0x300 bytes
// whose row 6 is an OpenGL projection's (0, 0, -1, 0) (vk_upscale.c vk_upscale_draw). Rows 0-2 are the view, world to
// view, row i = (R_i0, R_i1, R_i2, t_i); the camera sits at -R^T t. Every 2 s a thread logs that position and the
// block's guest address; F9 scans the process's writable mappings below 2^39 (guest memory, host address = guest
// address) for three floats within PROBE_EPS of it and logs each hit, so two presses with the camera moved between
// them leave the fields that follow the camera.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "freecam_probe.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "vk.h"
#include "vk_exec.h"
#include "platform/platform.h"

#define CAM_SIZE 0x300u
#define PROBE_EPS 0.05f
#define PROBE_MAX_HITS 3000

int fc_probe_on;
static volatile uint64_t cam_addr, cam_seq;
static float view[12], proj11;

int ikb_down(int key);   // input_sdl.c
int ikb_foreground(void);

void fc_probe_draw(const VkExec *ex) {
    const p_bind_buf *b = &ex->ubo[0][0];
    if (b->size != CAM_SIZE || !b->addr) return;
    const float *f = (const float *)vk_usnap_bytes(b->addr, CAM_SIZE);
    VkMemSpan ms;
    if (!f && vk_mem_resolve(b->addr, CAM_SIZE, &ms)) f = (const float *)(uintptr_t)b->addr;
    if (!f || f[24] != 0 || f[25] != 0 || f[26] != -1.0f || f[27] != 0) return;
    memcpy(view, f, sizeof view);
    proj11 = f[4 * 4 + 1];
    cam_addr = b->addr;
    __atomic_add_fetch(&cam_seq, 1, __ATOMIC_RELEASE);
}

static int cam_pos(double p[3], uint64_t *addr) {
    float v[12];
    uint64_t s = __atomic_load_n(&cam_seq, __ATOMIC_ACQUIRE);
    if (!s) return 0;
    memcpy(v, view, sizeof v);
    *addr = cam_addr;
    for (int j = 0; j < 3; j++) p[j] = -(v[0 * 4 + j] * v[3] + v[1 * 4 + j] * v[7] + v[2 * 4 + j] * v[11]);
    return 1;
}

static void scan(const double p[3]) {
#ifndef __linux__
    (void)p;   // the scan walks /proc/self/maps; the probe's other readings work everywhere
    rt_log("freecam probe: the memory scan is Linux only");
    return;
#else
    FILE *m = fopen("/proc/self/maps", "r");
    if (!m) { rt_log("fc_probe: no /proc/self/maps"); return; }
    char line[512];
    int hits = 0, regions = 0;
    uint64_t bytes = 0, t0 = plat_now_ns();
    float x = (float)p[0], y = (float)p[1], z = (float)p[2];
    while (fgets(line, sizeof line, m) && hits < PROBE_MAX_HITS) {
        unsigned long long lo, hi;
        char perm[8];
        if (sscanf(line, "%llx-%llx %7s", &lo, &hi, perm) != 3 || perm[0] != 'r' || perm[1] != 'w') continue;
        if (hi > (1ull << 39) || hi - lo < 16) continue;
        bytes += hi - lo, regions++;
        for (const float *q = (const float *)(uintptr_t)lo, *e = (const float *)(uintptr_t)hi - 3; q < e; q++) {
            // written so that NaN fails: NaN compares false both ways
            if (!(fabsf(q[0] - x) <= PROBE_EPS && fabsf(q[1] - y) <= PROBE_EPS && fabsf(q[2] - z) <= PROBE_EPS)) continue;
            rt_log("fc_probe: hit 0x%llx = %.3f %.3f %.3f", (unsigned long long)(uintptr_t)q, q[0], q[1], q[2]);
            if (++hits >= PROBE_MAX_HITS) break;
        }
    }
    fclose(m);
    rt_log("fc_probe: scan done, %d hits in %d regions, %.0f MiB, %.0f ms", hits, regions, bytes / 1048576.0, (plat_now_ns() - t0) / 1e6);
#endif
}

static void probe_thread(void *arg) {
    (void)arg;
    int was = 0;
    uint64_t last_log = 0;
    for (;;) {
        plat_sleep_ns(50000000ull);
        double p[3];
        uint64_t a;
        int have = cam_pos(p, &a);
        uint64_t now = plat_now_ns();
        if (have && now - last_log > 1000000000ull) {
            rt_log("fc_probe: camera %.3f %.3f %.3f fov %.2f row0 %.2f %.2f %.2f row2 %.2f %.2f %.2f (c3 0x%llx)", p[0], p[1],
                   p[2], proj11 > 0 ? 2 * atan(1.0 / proj11) * 57.29578 : 0.0, view[0], view[1], view[2], view[8], view[9],
                   view[10], (unsigned long long)a);
            last_log = now;
        }
        int down = ikb_foreground() && ikb_down(KEY_F9);
        if (down && !was && have) {
            rt_log("fc_probe: F9 scan for camera %.3f %.3f %.3f", p[0], p[1], p[2]);
            scan(p);
        }
        was = down;
    }
}


// Camera hooks (freecam.c, while fc_probe_on): log the controller's set-look-at arguments once a second. The pokes that
// found the hook point are in the git history (Task 3).
static uint64_t lookat_log_ns;

void fc_probe_camera(Cpu *c) { (void)c; }

void fc_probe_lookat(Cpu *c) {
    uint64_t now = plat_now_ns();
    if (now - lookat_log_ns < 1000000000ull || !c->x[1] || !c->x[2]) return;
    lookat_log_ns = now;
    const float *eye = (const float *)(uintptr_t)c->x[1], *tgt = (const float *)(uintptr_t)c->x[2];
    float roll;
    memcpy(&roll, &c->v[0], 4);
    rt_log("fc_probe: lookat view 0x%llx eye %.2f %.2f %.2f target %.2f %.2f %.2f roll %.3f", (unsigned long long)c->x[0],
           eye[0], eye[1], eye[2], tgt[0], tgt[1], tgt[2], roll);
}

void fc_probe_init(void) {
    const char *e = cfg_get("XCX_FREECAM_PROBE");
    if (!e || strcmp(e, "1")) return;
    fc_probe_on = 1;
    if (!plat_thread_spawn(probe_thread, NULL, "fc_probe", 0)) { fc_probe_on = 0; rt_log("fc_probe: no thread"); return; }
    rt_log("fc_probe: on (logs the camera; F9 scans memory for its position)");
}
