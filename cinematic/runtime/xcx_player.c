// The player's position (xcx_player.h): the party's slot 0 at [main+0x1d55110] names the character the player controls,
// on foot or a Skell, and xcx_actors.c resolves its handle in whichever of its two arrays (cinematic/docs/freecam-re.md).
#include <stdint.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "xcx_actors.h"
#include "xcx_player.h"

extern const char rt_game_name[];

#define MAIN 0x7000000000ull
#define PARTY_GOT 0x1d55110u

static int rd(uint64_t a, void *out, uint64_t n) { return a && a < RT_ADDRESS_LIMIT && plat_mem_read(a, out, n); }

static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    return rd(a, &v, 8) ? v : 0;
}

// Party slot 0's handles (0x14 bytes a slot): the pilot on foot at +0xc, their Skell at +0x10, and +0x16 set while the
// player is on foot. This is the game's own choice between them (main+0x174d14). 0 when there is none (not checked
// against the table).
static uint32_t slot_handle(int *on_foot) {
    uint64_t party = rd64(MAIN + PARTY_GOT);
    uint8_t foot = 0;
    uint32_t h = 0;
    if (strcmp(rt_game_name, "2.0.0")) return 0;   // the addresses are 2.0.0's
    if (!party || !rd(party + 0x16, &foot, 1) || !rd(party + (foot ? 0xc : 0x10), &h, 4)) return 0;
    *on_foot = foot != 0;
    return (h & 0x7ffff) ? h : 0;
}

uint32_t xcx_player_handle(void) {
    int foot = 0;
    uint32_t h = slot_handle(&foot);
    return foot ? h : 0;
}

int xcx_player_look(double out[3], double *height) {
    int foot;
    float p[3], h;
    if (!xcx_actor_look(slot_handle(&foot), p, &h)) return 0;
    for (int i = 0; i < 3; i++) out[i] = p[i];
    *height = h;
    return 1;
}

int xcx_player_pos(double out[3]) {
    double h;
    return xcx_player_look(out, &h);
}
