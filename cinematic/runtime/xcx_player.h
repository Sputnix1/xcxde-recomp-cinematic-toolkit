// The player's position in the world (cinematic/runtime/xcx_player.c), for the freecam's look-at and orbit and its distance
// readout, and for the dev warp (dev_warp.c). XCX DE 2.0.0 main only.
#pragma once
#include <stdint.h>

// The player's actor position in game units (metres), 0 when there is no player (the title screen, a load) or the game
// is another build. Game thread, where the position belongs to the update (freecam.c); every read is checked
// (plat_mem_read), so the dev warp's watcher thread also polls it, taking a position that may be a frame old.
// While the player pilots a Skell it is the Skell's.
int xcx_player_pos(double out[3]);
// The same, with the look height above it (xcx_actors.h): a person's face or a Skell's cockpit.
int xcx_player_look(double out[3], double *height);
// The player's own handle as party slot 0 holds it, 0 when there is none and while they pilot a Skell (so boarding is
// no new party). The party is made anew (new handles) at a load and a map change, which xcx_actors_epoch watches. Same
// threads as xcx_player_pos.
uint32_t xcx_player_handle(void);
