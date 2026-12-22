// The game's clock for the freecam (xcx_clock.h). The clock object (2.0.0) sits in main's data at main + 0x1FEFC38
// (runtime/day_length.c, which documents it): +0x18 the real-time stamp its update counts from, +0x2C the packed game
// time (fc_math.h), +0x30 the float time of day, hour * 1800 + minute * 30. Its update (main+0x1e7640) runs inside the
// frame update, right after the freecam's frame hook (freecam.c rt_freecam_frame) on the same thread
// (cinematic/docs/freecam-re.md, "Clock"). It stores the time now as the stamp and counts whole real seconds from the stamp it
// replaced: one or more, it adds that many minutes and sets the float to the new minute; less, it moves the float on
// by the milliseconds between the two. Either way it then sets the time period (morning, night) from the packed time.
// xcx_clock_drive writes the time and the float and holds the stamp (day_length.h dl_stamp_held) just before that
// update, so it adds no minute and only moves the float on by a frame; xcx_clock_write (the restore when the freecam
// turns off) leaves the stamp, and the game keeps adding its minute each real second from the time written.
#include <math.h>
#include <string.h>

#include "day_length.h"
#include "fc_math.h"
#include "host.h"
#include "platform/platform.h"
#include "xcx_clock.h"

#define GAMEDATA_PTR 0x1DC1408ull   // the game data object's pointer, set once a save has loaded (day_length.c)
#define CLOCK 0x1FEFC38ull
#define C_STAMP 0x18
#define C_TIME 0x2C
#define C_FLOAT 0x30

static uint64_t clock_at(void) {   // the clock object's address, or 0
    if (rt_day_length_state() != 1) return 0;   // another build, or a clock day_length.c found does not read as one
    const RtLoaded *m = ldr_module(0);
    uint64_t p = 0;
    if (!m || !m->base || !plat_mem_read(m->base + GAMEDATA_PTR, &p, sizeof p) || !p || p >= RT_ADDRESS_LIMIT) return 0;
    return m->base + CLOCK;
}

int xcx_clock_read(uint32_t *packed, double *minutes) {
    uint64_t c = clock_at();
    if (!c) return 0;
    *packed = __atomic_load_n((uint32_t *)(uintptr_t)(c + C_TIME), __ATOMIC_ACQUIRE);
    if (minutes) {
        uint32_t fw = __atomic_load_n((uint32_t *)(uintptr_t)(c + C_FLOAT), __ATOMIC_ACQUIRE);
        float f;
        memcpy(&f, &fw, 4);
        // the float, unless it is not one the clock keeps (then the packed minute)
        *minutes = isfinite(f) && f >= 0 && f < 43200.0f ? f / 30.0 : fc_clock_minutes(*packed);
    }
    return 1;
}

static int write_both(uint64_t c, uint32_t packed, double minutes) {
    float f = (float)fc_clock_float(minutes);
    uint32_t fw;
    memcpy(&fw, &f, 4);
    __atomic_store_n((uint32_t *)(uintptr_t)(c + C_TIME), packed, __ATOMIC_RELEASE);
    __atomic_store_n((uint32_t *)(uintptr_t)(c + C_FLOAT), fw, __ATOMIC_RELEASE);
    return 1;
}

int xcx_clock_write(uint32_t packed) {
    uint64_t c = clock_at();
    return c && write_both(c, packed, fc_clock_minutes(packed));
}

static uint64_t driven_ns;   // game thread writes, any thread reads: the last xcx_clock_drive

int xcx_clock_drive(uint32_t packed, double minutes) {
    uint64_t c = clock_at();
    if (!c || !isfinite(minutes)) return 0;
    uint64_t *sp = (uint64_t *)(uintptr_t)(c + C_STAMP);
    __atomic_store_n(sp, dl_stamp_held(__atomic_load_n(sp, __ATOMIC_ACQUIRE)), __ATOMIC_RELEASE);
    __atomic_store_n(&driven_ns, plat_now_ns(), __ATOMIC_RELEASE);
    return write_both(c, packed, minutes);
}

int xcx_clock_driven(void) {
    uint64_t t = __atomic_load_n(&driven_ns, __ATOMIC_ACQUIRE);
    return t && plat_now_ns() - t < 200000000ull;
}
