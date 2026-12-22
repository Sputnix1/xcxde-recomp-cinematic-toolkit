// Win32 adapter of the in-game menu: window messages to menu events (menu.h). The only Win32 code of the menu; the SDL3
// window has its own (ui/menu_sdl.cpp). Window thread.
//
// F1 opens and closes the menu, Esc opens it (with the menu open, Esc goes to the menu, which closes). Esc also releases
// the cursor (input_window_msg runs first; closing the menu gives the capture back). While the menu is open, its keys,
// the mouse and focus changes go to it; the game polls the keyboard on its own (input_win.c) and gets nothing while the
// menu is open (input_menu).
#include <windows.h>
#include <windowsx.h>

#include "imgui.h"

extern "C" {
#include "input.h"
#include "input_win.h"
#include "ui/menu.h"
// cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
#include "fc_win.h"
#include "ui/freecam_ui.h"
}

static ImGuiKey key_of(WPARAM vk) {
    switch (vk) {
    case VK_UP: return ImGuiKey_UpArrow;
    case VK_DOWN: return ImGuiKey_DownArrow;
    case VK_LEFT: return ImGuiKey_LeftArrow;
    case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_RETURN: return ImGuiKey_Enter;
    case VK_SPACE: return ImGuiKey_Space;
    case VK_ESCAPE: return ImGuiKey_Escape;
    case VK_TAB: return ImGuiKey_Tab;
    case VK_BACK: return ImGuiKey_Backspace;
    case VK_DELETE: return ImGuiKey_Delete;   // clears a cell of the remapping rows
    case VK_HOME: return ImGuiKey_Home;
    case VK_END: return ImGuiKey_End;
    case VK_PRIOR: return ImGuiKey_PageUp;
    case VK_NEXT: return ImGuiKey_PageDown;
    case VK_SHIFT: return ImGuiKey_LeftShift;
    case VK_CONTROL: return ImGuiKey_LeftCtrl;
    // cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
    case VK_MENU: return ImGuiKey_LeftAlt;   // with Ctrl it is AltGr, whose characters ImGui types only when it sees Alt
    case 'Q': return ImGuiKey_Q;   // previous tab
    case 'E': return ImGuiKey_E;   // next tab
    default: return ImGuiKey_None;
    }
}

// cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
// The cursor shape the freecam's panels ask for (a resize arrow over a clip's edge), for WM_SETCURSOR. The system's
// shared cursors need no freeing.
static HCURSOR fc_cursor(void) {
    LPCTSTR id = IDC_ARROW;
    switch (freecam_ui_cursor()) {
    case ImGuiMouseCursor_TextInput: id = IDC_IBEAM; break;
    case ImGuiMouseCursor_ResizeAll: id = IDC_SIZEALL; break;
    case ImGuiMouseCursor_ResizeNS: id = IDC_SIZENS; break;
    case ImGuiMouseCursor_ResizeEW: id = IDC_SIZEWE; break;
    case ImGuiMouseCursor_Hand: id = IDC_HAND; break;
    case ImGuiMouseCursor_NotAllowed: id = IDC_NO; break;
    default: break;
    }
    return LoadCursor(NULL, id);
}

// cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
// The freecam's panels, before the menu's own rules and in the order ui/menu_sdl.cpp has them. Returns 1 when the
// message went to the panels alone.
static int fc_panels_msg(UINT m, WPARAM w, LPARAM l, LRESULT *res) {
    static uint32_t high;   // the first half of a surrogate pair from WM_CHAR
    int key = m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_KEYUP || m == WM_SYSKEYUP;
    int down = m == WM_KEYDOWN || m == WM_SYSKEYDOWN;
    if (freecam_ui_wants_keyboard()) {   // a panel field is typed into: the keys and text are its own,
        if (m == WM_CHAR) {                // Esc included (it cancels the edit, not open the menu)
            char utf8[5];
            if (fc_win_text(&high, (uint16_t)w, utf8)) menu_event_text(utf8);
            *res = 0;
            return 1;
        }
        if (key && w != VK_F1) {
            if (ImGuiKey k = key_of(w)) menu_event_key(k, down);
            *res = 0;
            return 1;
        }
    }
    // Every release goes to the panels while they show, typing or not: the Enter that ends an edit comes up after the
    // field let go of the keyboard, and a release ImGui never saw leaves the key held there, repeating
    if (m == WM_KEYUP || m == WM_SYSKEYUP)
        if (ImGuiKey k = key_of(w)) menu_event_key(k, 0);
    // Ctrl and Shift held go to them too (Ctrl+click types into a drag field, Shift+click adds to a selection); the
    // game reads the keyboard through input_win.c either way. Bit 30: auto-repeat.
    if (down && !(l & (1 << 30)) && (w == VK_CONTROL || w == VK_SHIFT || w == VK_MENU)) menu_event_key(key_of(w), 1);
    switch (m) {
    case WM_MOUSEMOVE:
        menu_event_mouse_pos((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l));
        return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: {
        int b = m == WM_LBUTTONDOWN || m == WM_LBUTTONUP ? 0 : m == WM_RBUTTONDOWN || m == WM_RBUTTONUP ? 1 : 2;
        menu_event_mouse_pos((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l));
        menu_event_mouse_button(b, m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN);
        return 0;
    }
    case WM_MOUSEWHEEL:
        menu_event_wheel(0, (float)GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA);
        return 0;
    case WM_KILLFOCUS:   // the window's focus costs the panels nothing, but their key-ups now go elsewhere
        menu_event_release_keys();
        return 0;
    case WM_SETCURSOR:   // the cursor is free over the panels (input_win.c hides it while it is captured)
        if (LOWORD(l) == HTCLIENT && freecam_ui_cursor_free()) {
            SetCursor(fc_cursor());
            *res = TRUE;
            return 1;
        }
        return 0;
    }
    return 0;
}

extern "C" int menu_window_msg(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *res) {
    (void)h;
    // cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
    if (!menu_is_open() && !menu_text_active() && freecam_ui_visible()) {
        if (fc_panels_msg(m, w, l, res)) return 1;
        if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) return 0;   // the panels had the mouse; the menu is closed
    }
    switch (m) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        // bit 30: auto-repeat
        // Esc with the menu open (opened by F1 too) is not a toggle here: it goes to the menu, which closes itself
        if (!(l & (1 << 30)) && !menu_keys_off() && (w == VK_F1 || (w == VK_ESCAPE && !menu_is_open()))) {
            menu_toggle();
            *res = 0;
            return 1;
        }
        // F10, and F2 while no button is bound to it; F10 also kept from opening the window menu
        if (!menu_keys_off() && (w == VK_F10 || (w == VK_F2 && input_overlay_f2()))) {
            if (!(l & (1 << 30))) menu_perf_cycle();
            *res = 0;
            return 1;
        }
        [[fallthrough]];
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (!menu_is_open()) return 0;
        if (ImGuiKey k = key_of(w)) menu_event_key(k, m == WM_KEYDOWN || m == WM_SYSKEYDOWN);
        return 0;   // F11 and the system keys keep working
    case WM_MOUSEMOVE:
        if (menu_is_open()) menu_event_mouse_pos((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l));
        return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: {
        if (!menu_is_open()) return 0;
        int b = m == WM_LBUTTONDOWN || m == WM_LBUTTONUP ? 0 : m == WM_RBUTTONDOWN || m == WM_RBUTTONUP ? 1 : 2;
        int down = m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN;
        menu_event_mouse_pos((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l));
        menu_event_mouse_button(b, down);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (menu_is_open()) menu_event_wheel(0, (float)GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA);
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        menu_event_focus(m == WM_SETFOCUS);
        return 0;
    }
    return 0;
}
