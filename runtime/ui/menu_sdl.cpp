// SDL3 adapter of the in-game menu: the window's events to menu events (menu.h), as ui/menu_win.cpp does for Win32.
// Window thread (gfx_window_sdl.c's event loop, after input_sdl_event).
//
// F1 opens and closes the menu, Esc opens it (with the menu open, Esc goes to the menu, which closes). Esc also releases
// the cursor (input_sdl.c sees the event first; closing the menu gives the capture back). While the menu is open, its
// keys, the mouse and focus changes go to it; the game reads the keyboard through input_sdl.c and gets nothing while
// the menu is open (input_menu). Mouse positions come in window units and go to the menu in pixels.
#include <SDL3/SDL.h>

#include "imgui.h"

extern "C" {
#include "input.h"
#include "input_sdl.h"
#include "ui/menu.h"
// cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
#include "ui/freecam_ui.h"
}

static ImGuiKey key_of(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_UP: return ImGuiKey_UpArrow;
    case SDL_SCANCODE_DOWN: return ImGuiKey_DownArrow;
    case SDL_SCANCODE_LEFT: return ImGuiKey_LeftArrow;
    case SDL_SCANCODE_RIGHT: return ImGuiKey_RightArrow;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return ImGuiKey_Enter;
    case SDL_SCANCODE_SPACE: return ImGuiKey_Space;
    case SDL_SCANCODE_ESCAPE: return ImGuiKey_Escape;
    case SDL_SCANCODE_TAB: return ImGuiKey_Tab;
    case SDL_SCANCODE_BACKSPACE: return ImGuiKey_Backspace;
    case SDL_SCANCODE_DELETE: return ImGuiKey_Delete;   // clears a cell of the remapping rows
    case SDL_SCANCODE_HOME: return ImGuiKey_Home;
    case SDL_SCANCODE_END: return ImGuiKey_End;
    case SDL_SCANCODE_PAGEUP: return ImGuiKey_PageUp;
    case SDL_SCANCODE_PAGEDOWN: return ImGuiKey_PageDown;
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return ImGuiKey_LeftShift;
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return ImGuiKey_LeftCtrl;
    case SDL_SCANCODE_Q: return ImGuiKey_Q;   // previous tab
    case SDL_SCANCODE_E: return ImGuiKey_E;   // next tab
    default: return ImGuiKey_None;
    }
}

// cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
// The cursor shape the freecam's panels ask for (a resize arrow over a clip's edge): set on each mouse motion, the
// shape lags the layout by a frame at most. SDL keeps the system cursors for the process's lifetime.
static void fc_cursor(void) {
    static int shown = 0;
    int want = freecam_ui_cursor();
    if (want == shown) return;
    SDL_SystemCursor sys = SDL_SYSTEM_CURSOR_DEFAULT;
    switch (want) {
    case ImGuiMouseCursor_TextInput: sys = SDL_SYSTEM_CURSOR_TEXT; break;
    case ImGuiMouseCursor_ResizeAll: sys = SDL_SYSTEM_CURSOR_MOVE; break;
    case ImGuiMouseCursor_ResizeNS: sys = SDL_SYSTEM_CURSOR_NS_RESIZE; break;
    case ImGuiMouseCursor_ResizeEW: sys = SDL_SYSTEM_CURSOR_EW_RESIZE; break;
    case ImGuiMouseCursor_Hand: sys = SDL_SYSTEM_CURSOR_POINTER; break;
    case ImGuiMouseCursor_NotAllowed: sys = SDL_SYSTEM_CURSOR_NOT_ALLOWED; break;
    default: break;
    }
    static SDL_Cursor *made[SDL_SYSTEM_CURSOR_COUNT];
    if (!made[sys]) made[sys] = SDL_CreateSystemCursor(sys);
    if (made[sys] && SDL_SetCursor(made[sys])) shown = want;
}

extern "C" void menu_sdl_event(const SDL_Event *e) {
    float d = (float)gfx_window_sdl_density();
    bool text = menu_text_active(), ui = text || menu_is_open();   // ui: the mouse goes to the menu or the entry
    // cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
    bool fc = !ui && freecam_ui_visible();   // the freecam's panels: the mouse, and the keys while they type
    if (fc && freecam_ui_wants_keyboard()) {   // a panel field is typed into: the keys and text are its own,
        if (e->type == SDL_EVENT_TEXT_INPUT) {  // Esc included (it cancels the edit, not open the menu)
            menu_event_text(e->text.text);
            return;
        }
        if ((e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP) && e->key.scancode != SDL_SCANCODE_F1) {
            if (ImGuiKey k = key_of(e->key.scancode)) menu_event_key(k, e->type == SDL_EVENT_KEY_DOWN);
            return;
        }
    }
    // Every release goes to the panels while they show, typing or not: the Enter that ends an edit comes up after
    // the field let go of the keyboard, and a release ImGui never saw leaves the key held there, repeating
    if (fc && e->type == SDL_EVENT_KEY_UP)
        if (ImGuiKey k = key_of(e->key.scancode)) menu_event_key(k, 0);
    // Ctrl and Shift held go to them too (Ctrl+click types into a drag field, Shift+click adds to a selection); the
    // game reads the keyboard through input_sdl.c either way
    if (fc && e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat &&
        (e->key.scancode == SDL_SCANCODE_LCTRL || e->key.scancode == SDL_SCANCODE_RCTRL ||
         e->key.scancode == SDL_SCANCODE_LSHIFT || e->key.scancode == SDL_SCANCODE_RSHIFT))
        menu_event_key(key_of(e->key.scancode), 1);
    ui = ui || fc;
    if (text) {   // a text entry (swkbd_sdl.c): every key and the typed text go to it, nothing toggles
        if (e->type == SDL_EVENT_TEXT_INPUT) {
            menu_event_text(e->text.text);
            return;
        }
        if (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP) {
            if (ImGuiKey k = key_of(e->key.scancode)) menu_event_key(k, e->type == SDL_EVENT_KEY_DOWN);
            return;
        }
    }
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        // Esc with the menu open (opened by F1 too) is not a toggle here: it goes to the menu, which closes itself
        if (!e->key.repeat && !menu_keys_off() && (e->key.scancode == SDL_SCANCODE_F1 ||
                               (e->key.scancode == SDL_SCANCODE_ESCAPE && !menu_is_open()))) {
            menu_toggle();
            return;
        }
        if (!menu_keys_off() &&
            (e->key.scancode == SDL_SCANCODE_F10 || (e->key.scancode == SDL_SCANCODE_F2 && input_overlay_f2()))) {
            if (!e->key.repeat) menu_perf_cycle();
            return;
        }
        [[fallthrough]];
    case SDL_EVENT_KEY_UP:
        if (!menu_is_open()) return;
        if (ImGuiKey k = key_of(e->key.scancode)) menu_event_key(k, e->type == SDL_EVENT_KEY_DOWN);
        return;
    case SDL_EVENT_MOUSE_MOTION:
        // cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
        fc_cursor();
        if (ui) menu_event_mouse_pos(e->motion.x * d, e->motion.y * d);
        return;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (!ui) return;
        int b = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_RIGHT ? 1
              : e->button.button == SDL_BUTTON_MIDDLE ? 2 : -1;
        if (b < 0) return;
        menu_event_mouse_pos(e->button.x * d, e->button.y * d);
        menu_event_mouse_button(b, e->type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        return;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        if (ui) menu_event_wheel(e->wheel.x, e->wheel.y);
        return;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        // cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
        // Not for the freecam's panels: a focus flip while a field starts editing (text input on X11 input methods)
        // would end the edit, and losing the window's focus costs them nothing.
        if (!menu_is_open() && !text) {
            if (fc && e->type == SDL_EVENT_WINDOW_FOCUS_LOST) menu_event_release_keys();   // their key-ups go elsewhere
            return;
        }
        menu_event_focus(e->type == SDL_EVENT_WINDOW_FOCUS_GAINED);
        return;
    }
}
