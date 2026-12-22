// The characters in the world (xcx_actors.h), read from the actor table at [main+0x1d55130] without calling the game
// (cinematic/docs/freecam-re.md "Actors"). The table holds two arrays of 4096 entries of 0x18 bytes (the object, its deleter,
// the serial): handles with bit 31 clear index the one at +0x10, handles with bit 31 set the one at +0x1a038; index =
// (handle >> 19) & 0xfff, serial = handle & 0x7ffff, and a freed entry is zeroed (main+0x1f63bc). Every object is
// the same 0x2d0-byte base (main+0x1ecc54, made by main+0x1f2150): position at +0x50, kind byte at +0xb4 (which
// factory made it), its own handle at +0x130. An entry counts when its serial matches, the object's own handle is the
// handle, the kind is a character's and the position is finite and inside the world. Every read is checked
// (plat_mem_read), so a stale or half-built entry is skipped, never a crash.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "romfs_mods.h"
#include "xcx_actors.h"
#include "xcx_player.h"

extern const char rt_game_name[];

#define MAIN 0x7000000000ull
#define ACTORS_GOT 0x1d55130u
#define ZONE_GOT 0x1d55148u    // the zone at +0xac of [[main+0x1d55148]] (getZone main+0x3ed2d0, as dev_warp.c)
#define TABLE_SLOTS 4096
#define ENTRY 0x18u
#define TABLE_LOW 0x10u        // handles with bit 31 clear
#define TABLE_HIGH 0x1a038u    // handles with bit 31 set
#define SERIAL_MASK 0x7ffffu
#define WORLD_XZ 20000.0f      // Mira and the interiors lie within about +-10 km; anything past this is not a position
#define WORLD_Y 5000.0f

// The kinds that are characters (+0xb4, the second argument of the factories main+0x106db0 .. main+0x10a3b4) and the
// look height above their feet. Seen in runs: 2 party, 3 NPC, 5 enemy, 6 crowd, 0x10 Tatsu; from the factories alone
// (their component sets match a character's): 4 and 0x15 Skell, 0x14 a party member's second form, 0x16 an enemy's.
static float kind_height(uint8_t kind) {
    switch (kind) {
    case 0x02: case 0x03: case 0x06: case 0x14: return 1.6f;   // people: about the face
    case 0x05: case 0x16: return 1.0f;                           // enemies: without body points (body_centre)
    case 0x10: return 0.8f;                                      // Tatsu
    case 0x04: case 0x15: return 5.0f;                           // Skells: about the cockpit
    default: return 0.0f;                                        // not a character
    }
}

static int rd(uint64_t a, void *out, uint64_t n) { return a && a < RT_ADDRESS_LIMIT && plat_mem_read(a, out, n); }

// The object obj of the entry handle h names, a character: its position and look height; 0 when it is not a live one.
// One read covers the fields from the position (+0x50) to the body points component (+0x200): a process_vm_readv each
// costs more than the bytes it copies, and the scan takes every live entry of the table (props and weapons too).
#define OBJ_FIRST 0x50u
#define OBJ_BYTES (0x208u - OBJ_FIRST)
#define POINTS_COMP 0x200u    // component slot 5: the character's body points, in the world, moving with its animation
#define POINTS_TOP 0x30u      // the top of the head (59.7 m above a Millesaur's feet, 1.9 m above a person's)
#define POINTS_CENTRE 0x50u   // the middle of the body (32.7 m, 1.0 m)

// Enemies run from knee-high to sixty metres, and a large one's body can be far to the side of its position (17 m for a
// Millesaur), so they are looked at in the middle of the body: pos moves level to the point under it, height is how far
// above it is. Nothing changes when the points are not plausible (not filled in yet).
static void body_centre(uint64_t comp, float pos[3], float *height) {
    float p[(POINTS_CENTRE - POINTS_TOP) / 4 + 3];
    if (!comp || !rd(comp + POINTS_TOP, p, sizeof p)) return;
    const float *c = p + (POINTS_CENTRE - POINTS_TOP) / 4;
    float top = p[1] - pos[1], dx = c[0] - pos[0], dz = c[2] - pos[2], h = c[1] - pos[1];
    if (!(top > 0.2f && top < 300.0f) || !(hypotf(dx, dz) <= top) || !(fabsf(h) <= top * 1.5f)) return;
    pos[0] = c[0], pos[2] = c[2];
    *height = h > 0.3f ? h : 0.3f;   // half buried: not under the ground
}

static int resolve_obj(uint64_t obj, uint32_t h, float pos[3], float *height) {
    uint8_t b[OBJ_BYTES];
    uint32_t own;
    float p[3];
    if (!obj || !rd(obj + OBJ_FIRST, b, sizeof b)) return 0;
    memcpy(&own, b + (0x130 - OBJ_FIRST), 4);
    float ht = kind_height(b[0xb4 - OBJ_FIRST]);
    if (own != h || !(ht > 0)) return 0;
    memcpy(p, b, sizeof p);   // +0x50
    for (int i = 0; i < 3; i++)
        if (!isfinite(p[i]) || fabsf(p[i]) > (i == 1 ? WORLD_Y : WORLD_XZ)) return 0;
    uint8_t kind = b[0xb4 - OBJ_FIRST];
    if (kind == 0x05 || kind == 0x16) {
        uint64_t comp;
        memcpy(&comp, b + (POINTS_COMP - OBJ_FIRST), 8);
        body_centre(comp, p, &ht);
    }
    memcpy(pos, p, sizeof p);
    *height = ht;
    return 1;
}

// The character the handle names: its position and look height; 0 when the handle does not resolve to a live one. The
// entry (object, deleter, serial) in one read, then the object's.
static int resolve(uint64_t table, uint32_t h, float pos[3], float *height) {
    uint32_t serial = h & SERIAL_MASK;
    if (!serial) return 0;
    uint64_t e = table + ((h & 0x80000000u) ? TABLE_HIGH : TABLE_LOW) + (uint64_t)((h >> 19) & 0xfff) * ENTRY;
    uint8_t ent[ENTRY];
    uint64_t obj;
    uint32_t es;
    if (!rd(e, ent, sizeof ent)) return 0;
    memcpy(&obj, ent, 8), memcpy(&es, ent + 0x10, 4);
    return es == serial && resolve_obj(obj, h, pos, height);
}

static uint64_t table(void) {
    if (strcmp(rt_game_name, "2.0.0")) return 0;   // the addresses are 2.0.0's
    uint64_t t = 0;
    return rd(MAIN + ACTORS_GOT, &t, 8) ? t : 0;
}

int xcx_actors_scan(XcxActor *out, int max) {
    uint64_t t = table();
    if (!t) return 0;
    int n = 0;
    for (int hi = 0; hi < 2 && n < max; hi++) {
        // one read per array: the serials and objects of all 4096 entries (96 KiB), then one read per live object (the
        // entry's serial and object pointer come from this copy, not read again)
        static uint8_t ents[TABLE_SLOTS * ENTRY];
        if (!rd(t + (hi ? TABLE_HIGH : TABLE_LOW), ents, sizeof ents)) continue;
        for (uint32_t i = 0; i < TABLE_SLOTS && n < max; i++) {
            uint32_t serial;
            uint64_t obj;
            memcpy(&serial, ents + i * ENTRY + 0x10, 4);
            if (!(serial & SERIAL_MASK) || serial > SERIAL_MASK) continue;
            memcpy(&obj, ents + i * ENTRY, 8);
            uint32_t h = serial | i << 19 | (hi ? 0x80000000u : 0);
            if (resolve_obj(obj, h, out[n].pos, &out[n].height)) out[n++].handle = h;
        }
    }
    return n;
}

// One more each time a save loads (the title's or the menu's, as freecam.c's time of day counts them), the zone
// changes, or the party slot names a new player handle (the party is made anew: a fast travel inside one zone does
// this). Readings of 0 (a load, the title) are not changes: the next real value is compared with the last one.
uint32_t xcx_actors_epoch(void) {
    static uint32_t epoch, loads, zone, player;
    uint32_t l = romfs_mods_world_loads() + rt_load_menu_loads(), z = 0, p = xcx_player_handle();
    uint64_t zo = 0;
    if (!strcmp(rt_game_name, "2.0.0") && rd(MAIN + ZONE_GOT, &zo, 8) && rd(zo, &zo, 8) && zo) rd(zo + 0xac, &z, 4);
    int load = l != loads, new_zone = z && zone && z != zone, new_party = p && player && p != player;
    if (load || new_zone || new_party)
        rt_log("xcx_actors: epoch %u:%s%s%s (zone %u, player %08x)", epoch + 1, load ? " a save loaded" : "",
               new_zone ? " a new zone" : "", new_party ? " a new party" : "", z, p);
    loads = l;
    if (z) zone = z;
    if (p) player = p;
    return epoch += load || new_zone || new_party;
}

int xcx_actor_look(uint32_t handle, float pos[3], float *height) {
    uint64_t t = table();
    return t && resolve(t, handle, pos, height);
}

int xcx_actor_get(uint32_t handle, float pos[3]) {
    float ht;
    return xcx_actor_look(handle, pos, &ht);
}
