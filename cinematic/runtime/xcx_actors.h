// The characters in the world (cinematic/runtime/xcx_actors.c): party, NPCs, crowd, enemies, Tatsu and Skells, read from the
// game's actor table for the freecam's look-at targets (cinematic/docs/freecam-re.md "Actors"). XCX DE 2.0.0 main only. Game
// thread only: the table changes during the frame update, and the freecam reads it once per update (freecam.c).
#pragma once
#include <stdint.h>

// handle: the game's own (index and serial, cinematic/docs/freecam-re.md); pos: the actor's position at its feet, in game units
// (metres, the camera's world space), for an enemy the point at that level under the middle of its body; height: the look
// offset above pos (about the face of a person, the middle of an enemy's body).
typedef struct { uint32_t handle; float pos[3]; float height; } XcxActor;

// The live characters, at most max of them, in table order; returns the count (0 with no table or another build).
int xcx_actors_scan(XcxActor *out, int max);
// The actors' epoch: one more each time a save loads or the map changes (a new zone, or the party made anew). Handles
// in the low array (the party's) carry serials the caller picks, the same ones after each load or fast travel, so the
// same handle can name another party member later: a picked actor stores the epoch with its handle and counts as lost
// once the epoch differs (cinematic/docs/freecam-re.md "Actors"). Game thread, once per frame update (freecam.c publishes it for
// the present thread: freecam_actors_epoch).
uint32_t xcx_actors_epoch(void);
// 1 and the position when the handle still resolves to the same live character at a plausible position, else 0 (the
// slot was freed or holds another object: its serial differs).
int xcx_actor_get(uint32_t handle, float pos[3]);
int xcx_actor_look(uint32_t handle, float pos[3], float *height);   // the same, with its look height (XcxActor.height)
