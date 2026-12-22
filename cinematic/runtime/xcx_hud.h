// The game's HUD switch (cinematic/runtime/xcx_hud.c): leaves out the draws of every layout the game draws (the field HUD,
// minimap, prompts, the game's own menus), for the freecam and the XCX_HIDE_UI test hook (cinematic/docs/freecam-re.md, "HUD").
// Pinned 2.0.0 main only: the hook it needs exists on no other build.
#pragma once
#include "cpu.h"

#ifdef __cplusplus
extern "C" {
#endif
void xcx_hud_hide(int hide);                      // any thread; from the next frame the game records on
extern int g_xcx_hud_hidden;                      // 1 while hidden (atomic, relaxed)
int xcx_hud_recording(const Cpu *c);              // c is recording the UI and the HUD is hidden

// nvn_api_cmd.c, at every draw the game records: leave it out?
static inline int xcx_hud_skips(const Cpu *c) {
    return __builtin_expect(__atomic_load_n(&g_xcx_hud_hidden, __ATOMIC_RELAXED), 0) && xcx_hud_recording(c);
}
#ifdef __cplusplus
}
#endif
