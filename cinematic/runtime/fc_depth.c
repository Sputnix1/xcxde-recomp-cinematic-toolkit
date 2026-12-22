// The scene depth under the mouse (fc_depth.h).
//
// Which depth: the frame's G-buffer pass, the one fc_capture.c fc_capture_pass finds for the overlay's camera (five or
// more colour targets with the light target, and the D32 scene depth; the largest in the frame when there are more).
// As that pass ends, its depth holds every opaque surface of the scene, and the camera of its draws (fc_capture.c
// fc_capture_pass_cam) is the one that depth was rendered with, so the texels and the camera always belong together.
// Water, glass and the other transparent things drawn after it are not in it: the point lands on what is behind them.
//
// Where: u, v across the shown game picture are taken across the depth image itself, which is the render size (the
// scene size DLSS and the game's scaling pass scale up to the output), not the window's or the output's: the scene
// fills the picture, so the same fraction of each is the same place. The image's rows run from the top of the picture
// down (cinematic/docs/freecam-re.md "Depth under the mouse": below the centre the ground nearer the camera, above it farther).
//
// How: the replay records a copy of the 3x3 texels round that place, depth aspect only (4-byte floats), into one of
// RING regions of a host-visible buffer, and a barrier that makes the copy visible to the host. The region's slot is
// published with the frame's number and the submission's timeline value as the frame ends (fc_depth_frame); the present
// thread reads the newest slot of its ask whose value the GPU has reached (vk_sync_fence_done), so it never reads a
// region the GPU may still be writing: a region is unpublished before a copy into it is recorded. Of the nine texels
// the nearest is taken (the smallest depth): a thin edge under the mouse gives the object, not what is behind it.
// Nothing is recorded unless asked within the last half second.
#include <math.h>
#include <string.h>

#include "fc_capture.h"
#include "fc_depth.h"
#include "fc_math.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_exec.h"

#define RING 8              // published copies kept: the GPU runs a few frames behind the replay
#define SLOT_BYTES 64u      // one region: 9 floats, rounded up
#define ASK_NS 500000000ull // the replay copies for this long after the last ask

// The ask: the present thread writes, the replay reads. u and v go in one word, so a copy never takes one ask's u
// with another's v; ask_seq counts asks: one more at a new place, and at the same place asked again after a pause
// longer than ASK_NS (the copies stopped, so what they left is old: the resumed ask waits for a fresh one).
static volatile uint64_t ask_uv, ask_ns;
static volatile uint32_t ask_seq;
static double ask_u = -1, ask_v = -1;   // present thread: the last place asked
static uint64_t ask_last_ns;            // present thread: when it last asked

typedef struct {
    uint64_t frame, fence;   // 0: not published (none yet, or being written)
    uint32_t seq;            // the ask it answers
    float cam[28];           // the camera of the pass the texels come from
    uint32_t w, h, x0, y0;   // the depth image's size and the block's top left texel
} Slot;

static PlatMutex lk = PLAT_MUTEX_INIT;   // slots
static Slot slots[RING];
// Replay thread: the buffer and this frame's copy (the G-buffer pass may end and begin again: the last copy wins)
static VkBuffer buf;
static VmaAllocation buf_mem;
static const float *buf_ptr;
static int buf_failed;
static Slot cur;
static int cur_on;
static unsigned cur_region;
static uint64_t frames;

void fc_depth_ask(double u, double v) {
    if (!isfinite(u) || !isfinite(v)) return;
    u = u < 0 ? 0 : u > 1 ? 1 : u, v = v < 0 ? 0 : v > 1 ? 1 : v;
    uint64_t now = plat_now_ns();
    if (u != ask_u || v != ask_v || !ask_last_ns || now - ask_last_ns > ASK_NS) {
        float f[2] = {(float)u, (float)v};
        uint64_t w;
        memcpy(&w, f, sizeof w);
        __atomic_store_n(&ask_uv, w, __ATOMIC_RELEASE);   // the place before the count (fc_depth_copy reads them
        __atomic_add_fetch(&ask_seq, 1, __ATOMIC_ACQ_REL);   // the other way round)
        ask_u = u, ask_v = v;
    }
    ask_last_ns = now;
    __atomic_store_n(&ask_ns, now, __ATOMIC_RELEASE);
    fc_capture_view_want();   // the replay finds the G-buffer pass and its camera while asked
}

int fc_depth_result(double world[3]) {
    uint32_t seq = __atomic_load_n(&ask_seq, __ATOMIC_ACQUIRE);
    uint64_t done = vk_sync_fence_done();
    Slot s;
    float z[9];
    int best = -1;
    plat_mutex_lock(&lk);
    for (int i = 0; i < RING; i++)
        if (slots[i].frame && slots[i].seq == seq && slots[i].fence <= done &&
            (best < 0 || slots[i].frame > slots[best].frame))
            best = i;
    if (best >= 0) {
        s = slots[best];
        vmaInvalidateAllocation(vk_ctx()->vma, buf_mem, (VkDeviceSize)best * SLOT_BYTES, SLOT_BYTES);
        memcpy(z, buf_ptr + best * (SLOT_BYTES / 4), sizeof z);
    }
    plat_mutex_unlock(&lk);
    if (best < 0) return -1;
    int k = 0;
    for (int i = 1; i < 9; i++)
        if (z[i] < z[k]) k = i;
    if (!(z[k] < 1.0f)) return 0;   // all nine at the far end: the sky
    double x = s.x0 + k % 3 + 0.5, y = s.y0 + k / 3 + 0.5;   // the texel's centre
    return fc_unproject_gl(s.cam, x / s.w * 2 - 1, 1 - y / s.h * 2, z[k], world);
}

static int make_buffer(void) {
    if (buf) return 1;
    if (buf_failed) return 0;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = RING * SLOT_BYTES,
                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &buf, &buf_mem, &info) != VK_SUCCESS || !info.pMappedData) {
        if (buf) vmaDestroyBuffer(vk_ctx()->vma, buf, buf_mem);
        buf = VK_NULL_HANDLE, buf_failed = 1;
        rt_log("freecam: the depth under the mouse has no readback buffer: Stick to surface finds nothing");
        return 0;
    }
    buf_ptr = info.pMappedData;
    return 1;
}

void fc_depth_copy(VkExec *ex) {
    uint64_t asked = __atomic_load_n(&ask_ns, __ATOMIC_ACQUIRE);
    if (!asked || plat_now_ns() - asked > ASK_NS) return;
    float cam[28];
    if (!fc_capture_pass_cam(ex, cam)) return;   // not the frame's G-buffer pass, or its camera unknown
    const VkExecTarget *z = &ex->depth;
    // the depth is read as OpenGL clip depth (fc_unproject_gl), what the game sets: any other mode would give wrong
    // points, so none. The copy's texels are read as 4-byte floats (fc_depth_result): a 32-bit float depth only (its
    // depth aspect copies as floats with or without stencil); a D24 or D16 one would read as wrong floats, so none.
    int d32 = z->format == VK_FORMAT_D32_SFLOAT || z->format == VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (z->width < 3 || z->height < 3 || !(z->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) || !d32 || !nvn_depth_minus_w()) {
        static VkFormat told_fmt;
        if (!d32 && z->format != told_fmt)
            told_fmt = z->format, rt_log("freecam: the scene depth is VkFormat %d, not a 32-bit float one: Stick to "
                                         "surface finds nothing", (int)z->format);
        return;
    }
    if (!make_buffer()) return;
    static uint32_t told_w, told_h;
    if (z->width != told_w || z->height != told_h)
        told_w = z->width, told_h = z->height,
        rt_log("freecam: depth under the mouse read from the %ux%u scene depth", z->width, z->height);
    // the count before the place: the asker writes the place first, so a place read after a count is that ask's or a
    // newer one's, and a slot is never labelled with an ask newer than its texels (a newer place under an older count
    // is never taken: fc_depth_result wants the newest count)
    uint32_t seq = __atomic_load_n(&ask_seq, __ATOMIC_ACQUIRE);
    uint64_t w = __atomic_load_n(&ask_uv, __ATOMIC_ACQUIRE);
    float uv[2];
    memcpy(uv, &w, sizeof uv);
    uint32_t tx = (uint32_t)(uv[0] * (float)z->width), ty = (uint32_t)(uv[1] * (float)z->height);
    uint32_t x0 = tx < 1 ? 0 : tx - 1 > z->width - 3 ? z->width - 3 : tx - 1;
    uint32_t y0 = ty < 1 ? 0 : ty - 1 > z->height - 3 ? z->height - 3 : ty - 1;
    if (!cur_on) {   // the frame's first copy takes the next region, unpublished until the frame ends
        cur_region = (unsigned)(frames++ % RING);
        plat_mutex_lock(&lk);
        slots[cur_region].frame = 0;
        plat_mutex_unlock(&lk);
    }
    vk_exec_barrier(ex);   // the pass's depth writes are done; feedback-layout targets back to GENERAL
    VkBufferImageCopy r = {.bufferOffset = (VkDeviceSize)cur_region * SLOT_BYTES, .bufferRowLength = 3,
                           .bufferImageHeight = 3,
                           .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, z->level, z->base_layer, 1},
                           .imageOffset = {(int32_t)x0, (int32_t)y0, 0}, .imageExtent = {3, 3, 1}};
    vkCmdCopyImageToBuffer(ex->cb, z->image, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &r);
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                           .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded += 2;   // the next barrier orders the copy before what writes the depth next
    cur.seq = seq;
    memcpy(cur.cam, cam, sizeof cam);
    cur.w = z->width, cur.h = z->height, cur.x0 = x0, cur.y0 = y0;
    // the submission's value: its last part signals it, after this copy (vk_sync_split)
    cur.fence = ex->fence;
    cur_on = 1;
}

void fc_depth_frame(uint64_t frame) {
    if (!cur_on) return;
    cur_on = 0;
    cur.frame = frame ? frame : 1;
    plat_mutex_lock(&lk);
    slots[cur_region] = cur;
    plat_mutex_unlock(&lk);
}
