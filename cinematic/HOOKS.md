# Changes to XCX Recomp's own files

The toolkit's code lives in `cinematic/`. XCX Recomp's files keep only what has to be there: calls into the toolkit
(`hook`, each block marked with a `cinematic:` comment), and changes meant as pull requests to XCX Recomp (`pr`, left
unmarked). `cinematic/tests/hooks_listed_test.py` checks this table against the upstream commit below: a changed file
missing here, a listed file that no longer differs, or a listed line that a merge dropped fails it.

Upstream: 9f267d9d635d3702a289502f039c442d5333d48e

When moving to a newer upstream: merge, fix the conflicts, change the line above, and run the test.

| file | kind | call | why |
|---|---|---|---|
| `recomp/freecam.py` | hook | `HUD_A: 'if (rt_xcx_hud_draw(c, 0x7000a1f1a0ull)) return;'` | The freecam's entry hooks in the game code. It stays in `recomp/`, where the lifter and the cheat tools import hook files by name. |
| `recomp/gen.py` | hook | `if self.freecam and (hook := freecam.entry(mod, entry)):` | The lifter puts the freecam's hooks in the generated code. |
| `recomp/hook_checks.py` | hook | `MODULES = (avatar_hair, load_menu, dev_warp, freecam,` | A cheat on a freecam hook site is left out like on any other hook. |
| `runtime/boot.c` | hook | `fc_probe_init();` | The camera research probe (off unless `XCX_FREECAM_PROBE=1`). |
| `runtime/cfg_rows/freecam.inc` | hook | `CFG_ROW("FREECAM_SPEED", "freecam"` | The freecam's settings, where the settings table reads its rows. |
| `runtime/cfg_rows/test_hooks.inc` | hook | `CFG_KEY("FREECAM_INPUT_TEST")` | The panels' test keys. |
| `runtime/cpu.h` | hook | `void rt_freecam_frame(Cpu *c);` | The hook functions the generated code calls. |
| `runtime/day_length.c` | hook | `if (xcx_clock_driven()) {` | Day length steps aside while the freecam drives the clock. |
| `runtime/frame_rate.c` | hook | `void frame_step_fixed(double seconds)` | Smooth capture's fixed game step. |
| `runtime/gfx_present.c` | hook | `int fcap = fc_capture_take();` | The picture before the overlay for smooth capture, and the docked game view beside the panels. |
| `runtime/host.h` | hook | `uint32_t rt_load_menu_loads(void);` | Declarations the toolkit uses: the fixed step, save loads, the clock speed. |
| `runtime/input.c` | hook | `fc_kb_gate(&kb_latched, fc_keyboard_owned(freecam_on(), freecam_suspended()), any)` | The keyboard flies the freecam while the gamepad drives the player. |
| `runtime/input_sdl.c` | hook | `void ikb_freecam_mouse_take(int32_t *dx, int32_t *dy, double *wheel)` | Mouse look, the wheel and the panels' right button on Linux. |
| `runtime/input_win.c` | hook | `if (freecam_ui_mouse_button(1, m == WM_RBUTTONDOWN)) {` | Mouse look, the wheel and the panels' right button on Windows. |
| `runtime/ui/menu_win.cpp` | hook | `static int fc_panels_msg(UINT m, WPARAM w, LPARAM l, LRESULT *res)` | The panels' keys, typed text and cursor shapes on Windows. |
| `runtime/ui/menu_win.cpp` | hook | `if (fc_panels_msg(m, w, l, res)) return 1;` | Where the panels get the window's messages first. |
| `runtime/input_win.c` | hook | `InterlockedAdd(&fc_wheel, fc_win_wheel(&fc_wheel_rest, GET_WHEEL_DELTA_WPARAM(w)));` | The freecam's flight speed from the wheel. |
| `runtime/input_win.c` | hook | `InterlockedAdd(&fc_dx, ri.data.mouse.lLastX);` | The freecam's mouse look from raw motion. |
| `runtime/input_sdl.c` | hook | `plat_add32(&fc_wheel,` | The same wheel on Linux. |
| `runtime/input_wsys.h` | hook | `void ikb_freecam_mouse_take(int32_t *dx, int32_t *dy, double *wheel);` | Its declaration. |
| `runtime/load_menu.c` | hook | `uint32_t rt_load_menu_loads(void)` | Counts loads from the menu, so actor handles from before a load count as lost. |
| `runtime/main.c` | hook | `freecam_test_init();` | The test plans' freecam lines. |
| `runtime/nvn_api_cmd.c` | hook | `if (xcx_hud_skips(c)) return;` | Hide HUD leaves out the draws the game's UI records. |
| `runtime/ui/menu.cpp` | hook | `freecam_ui_layout(frame, (int)t->width, (int)t->height, t->image_w, t->image_h, scale);` | The panels draw on the menu's overlay and get its input. |
| `runtime/ui/menu.cpp` | pr | `static const char *upscaler_note(void)` | The Upscaler row says when the chosen upscaler could not run. |
| `runtime/ui/menu.h` | hook | `void menu_event_release_keys(void);` | Releases the panels' keys when the window loses the focus. |
| `runtime/ui/menu_sdl.cpp` | hook | `static void fc_cursor(void)` | The panels' keys, text and cursor shapes on Linux. |
| `runtime/ui_text.c` | pr | `[UI_MENU_UPSCALER_DLSS_OFF] = "not running (library missing?)",` | The Upscaler note's text. |
| `runtime/ui_text.h` | pr | `UI_MENU_UPSCALER_DLSS_OFF,` | Its id. |
| `runtime/vk.h` | hook | `void vk_bokeh_override(int on, float focus_m, float strength);` | The freecam's depth of field. |
| `runtime/vk_backend.c` | hook | `fc_capture_rendered(frame);` | Which frame each present shows, for smooth capture. |
| `runtime/vk_bokeh.c` | hook | `void vk_bokeh_override(int on, float focus_m, float strength)` | The freecam's focus and strength in place of the preset. |
| `runtime/vk_exec.c` | hook | `fc_depth_copy(ex);` | The scene camera and the depth under the mouse. |
| `runtime/vk_exec_draw.c` | hook | `fc_capture_draw(ex);` | The camera each frame was drawn with, for the path preview. |
| `runtime/vk_upscale.c` | pr | `int vk_upscale_unusable(void)` | The Upscaler note: whether the upscaler chosen at start runs. |
| `runtime/vk_upscale.h` | pr | `int vk_upscale_unusable(void);` | Its declaration. |
| `tests/hook_sites_test.py` | hook | `self.check(freecam)` | The freecam's hook sites are checked like the others. |
| `tests/test_hooks_gate_test.py` | hook | `(ROOT / 'cinematic' / 'runtime').glob('*.c')` | The test-hook gate covers the toolkit's files too. |
| `tools/build_game.py` | hook | `CINEMATIC = ROOT / 'cinematic'` | The build compiles `cinematic/` with the runtime. |
| `tools/ci_tests.py` | hook | `cinematic/tests/hooks_listed_test.py` | The toolkit's tests run with the others. |
| `docs/architecture.md` | pr | - | Where the Linux DLSS library comes from. |
| `docs/day-and-night.md` | hook | - | How Day length and the freecam's clock share the clock. |
| `docs/effects.md` | hook | - | The freecam's depth of field always blurs the sky. |
| `docs/testing.md` | hook | - | The test plans' freecam lines. |
| `xcx.ini.example` | hook | - | The `[freecam]` settings. |
| `README.md` | hook | - | A note on top that this is the toolkit, an unofficial fork. |

## Marks

How many `cinematic:` marks each file above carries. A merge that loses a marked block fails the test even when
the row's own call survives; after adding or removing a block, change its count here.

| file | marks |
|---|---|
| `recomp/freecam.py` | 1 |
| `recomp/gen.py` | 5 |
| `recomp/hook_checks.py` | 2 |
| `runtime/boot.c` | 2 |
| `runtime/cfg_rows/freecam.inc` | 1 |
| `runtime/cfg_rows/test_hooks.inc` | 1 |
| `runtime/cpu.h` | 1 |
| `runtime/day_length.c` | 6 |
| `runtime/frame_rate.c` | 4 |
| `runtime/gfx_present.c` | 15 |
| `runtime/host.h` | 3 |
| `runtime/input.c` | 4 |
| `runtime/input_sdl.c` | 10 |
| `runtime/input_win.c` | 8 |
| `runtime/input_wsys.h` | 1 |
| `runtime/load_menu.c` | 2 |
| `runtime/main.c` | 2 |
| `runtime/nvn_api_cmd.c` | 7 |
| `runtime/ui/menu.cpp` | 15 |
| `runtime/ui/menu.h` | 1 |
| `runtime/ui/menu_sdl.cpp` | 5 |
| `runtime/ui/menu_win.cpp` | 5 |
| `runtime/vk.h` | 1 |
| `runtime/vk_backend.c` | 3 |
| `runtime/vk_bokeh.c` | 16 |
| `runtime/vk_exec.c` | 3 |
| `runtime/vk_exec_draw.c` | 2 |
| `tests/hook_sites_test.py` | 2 |
| `tests/test_hooks_gate_test.py` | 2 |
| `tools/build_game.py` | 5 |
| `tools/ci_tests.py` | 1 |
