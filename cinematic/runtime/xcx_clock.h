// The game's clock for the freecam's time of day (cinematic/runtime/xcx_clock.c): reading it, writing it back and driving it.
// Pinned 2.0.0 main only, the build runtime/day_length.c has the clock's address from. Game thread only (freecam.c
// rt_freecam_frame, once per frame update), but for xcx_clock_driven: the present thread only asks for a time and
// never writes game memory.
#pragma once
#include <stdint.h>

// The packed time (fc_math.h) and, when minutes is not NULL, the time of day from the clock's float in minutes (the
// part of a minute included). 0 when there is no clock to read: another build, no save loaded yet (the title, the first
// load), or a clock runtime/day_length.c found does not read as one.
int xcx_clock_read(uint32_t *packed, double *minutes);
// Writes the packed time and sets the float to its minute, as day_length.c's writes keep the two in step. 0 without a
// clock (as xcx_clock_read).
int xcx_clock_write(uint32_t packed);
// While the freecam drives the clock (fc_math.h fc_clock_drive): writes the packed time and the float (minutes, the
// part of a minute included) and holds the stamp the game's clock update counts real seconds from, so the update that
// follows on this thread adds no minute. 0 without a clock.
int xcx_clock_drive(uint32_t packed, double minutes);
// Any thread: whether the freecam drove the clock within the last 0.2 s. runtime/day_length.c, which moves the same
// stamp from the present thread, stands aside meanwhile; the freecam counts Day length's speed in its own rate.
int xcx_clock_driven(void);
