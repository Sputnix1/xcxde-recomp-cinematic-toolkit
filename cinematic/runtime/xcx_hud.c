// The game's HUD switch (xcx_hud.h, cinematic/docs/freecam-re.md "HUD"). The game records its whole UI (the field HUD, minimap,
// prompts, its own menus) in two render callbacks of the UI root, main+0xa1f1a0 and main+0xa1f218. Hidden, the callbacks
// still run, but the draws they record are left out of the command buffer (nvn_api_cmd.c), so the scene is untouched.
//
// The UI must go on rendering: its update queues text whose buffers come from small fixed pools (main+0x94f434; 2730
// blocks of 0x300 bytes), and only the render empties them. Clearing the root's own "layouts are drawn" flag (bit 1 at
// +0x68) stopped it (main+0xa1f120, which prepares the layouts), the pool filled over some minutes of play, and the
// game wrote a text's vertices at block -1 of it (the crash at main+0xa21280 writing 0x5457a1d00).
#include <stdint.h>

#include "cpu.h"
#include "host.h"
#include "xcx_hud.h"

int g_xcx_hud_hidden;
static _Thread_local const Cpu *ui_cpu;   // the context inside a callback on this thread, while hidden

void xcx_hud_hide(int hide) {
    hide = hide != 0;
    if (__atomic_exchange_n(&g_xcx_hud_hidden, hide, __ATOMIC_RELAXED) == hide) return;
    rt_log(hide ? "hud: hidden (the game's UI draws are left out)" : "hud: shown");
}

int xcx_hud_recording(const Cpu *c) { return ui_cpu == c; }

// Hook at each callback's entry (recomp/freecam.py), fn its address: 0 lets it run as it is; hidden, it runs the
// callback from here with the thread marked and returns 1, so the hooked call returns at once. The inner call comes back
// here and gets 0.
int rt_xcx_hud_draw(Cpu *c, uint64_t fn) {
    if (!__atomic_load_n(&g_xcx_hud_hidden, __ATOMIC_RELAXED) || ui_cpu) return 0;
    uint64_t pc = c->pc;
    ui_cpu = c;
    c->pc = fn;
    rt_dispatch(c);   // x30 is the caller's still: the callback saves and restores it
    c->pc = pc;
    ui_cpu = 0;
    return 1;
}
