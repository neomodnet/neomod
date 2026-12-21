// Copyright (c) 2016, PG, All rights reserved.
#include "KeyBindings.h"
#include <SDL3/SDL_keyboard.h>

// clang-format off
#if defined(_WIN32)
#include "WinDebloatDefs.h"
#include <windows.h>
#elif defined __linux__
#define XK_MISCELLANY
#define XK_LATIN1
#include <X11/keysymdef.h>
#endif

namespace KeyBindings {
i32 old_keycode_to_sdl_scancode(i32 key) {
    switch(key) {
#if defined(_WIN32)
        case 0x41: return MC_SCANCODE_A;
        case 0x42: return MC_SCANCODE_B;
        case 0x43: return MC_SCANCODE_C;
        case 0x44: return MC_SCANCODE_D;
        case 0x45: return MC_SCANCODE_E;
        case 0x46: return MC_SCANCODE_F;
        case 0x47: return MC_SCANCODE_G;
        case 0x48: return MC_SCANCODE_H;
        case 0x49: return MC_SCANCODE_I;
        case 0x4A: return MC_SCANCODE_J;
        case 0x4B: return MC_SCANCODE_K;
        case 0x4C: return MC_SCANCODE_L;
        case 0x4D: return MC_SCANCODE_M;
        case 0x4E: return MC_SCANCODE_N;
        case 0x4F: return MC_SCANCODE_O;
        case 0x50: return MC_SCANCODE_P;
        case 0x51: return MC_SCANCODE_Q;
        case 0x52: return MC_SCANCODE_R;
        case 0x53: return MC_SCANCODE_S;
        case 0x54: return MC_SCANCODE_T;
        case 0x55: return MC_SCANCODE_U;
        case 0x56: return MC_SCANCODE_V;
        case 0x57: return MC_SCANCODE_W;
        case 0x58: return MC_SCANCODE_X;
        case 0x59: return MC_SCANCODE_Y;
        case 0x5A: return MC_SCANCODE_Z;
        case 0x30: return MC_SCANCODE_0;
        case 0x31: return MC_SCANCODE_1;
        case 0x32: return MC_SCANCODE_2;
        case 0x33: return MC_SCANCODE_3;
        case 0x34: return MC_SCANCODE_4;
        case 0x35: return MC_SCANCODE_5;
        case 0x36: return MC_SCANCODE_6;
        case 0x37: return MC_SCANCODE_7;
        case 0x38: return MC_SCANCODE_8;
        case 0x39: return MC_SCANCODE_9;
        case VK_NUMPAD0: return MC_SCANCODE_KP_0;
        case VK_NUMPAD1: return MC_SCANCODE_KP_1;
        case VK_NUMPAD2: return MC_SCANCODE_KP_2;
        case VK_NUMPAD3: return MC_SCANCODE_KP_3;
        case VK_NUMPAD4: return MC_SCANCODE_KP_4;
        case VK_NUMPAD5: return MC_SCANCODE_KP_5;
        case VK_NUMPAD6: return MC_SCANCODE_KP_6;
        case VK_NUMPAD7: return MC_SCANCODE_KP_7;
        case VK_NUMPAD8: return MC_SCANCODE_KP_8;
        case VK_NUMPAD9: return MC_SCANCODE_KP_9;
        case VK_MULTIPLY: return MC_SCANCODE_KP_MULTIPLY;
        case VK_ADD: return MC_SCANCODE_KP_PLUS;
        case VK_SEPARATOR: return MC_SCANCODE_KP_EQUALS;
        case VK_SUBTRACT: return MC_SCANCODE_KP_MINUS;
        case VK_DECIMAL: return MC_SCANCODE_KP_DECIMAL;
        case VK_DIVIDE: return MC_SCANCODE_KP_DIVIDE;
        case VK_F1: return MC_SCANCODE_F1;
        case VK_F2: return MC_SCANCODE_F2;
        case VK_F3: return MC_SCANCODE_F3;
        case VK_F4: return MC_SCANCODE_F4;
        case VK_F5: return MC_SCANCODE_F5;
        case VK_F6: return MC_SCANCODE_F6;
        case VK_F7: return MC_SCANCODE_F7;
        case VK_F8: return MC_SCANCODE_F8;
        case VK_F9: return MC_SCANCODE_F9;
        case VK_F10: return MC_SCANCODE_F10;
        case VK_F11: return MC_SCANCODE_F11;
        case VK_F12: return MC_SCANCODE_F12;
        case VK_LEFT: return MC_SCANCODE_LEFT;
        case VK_UP: return MC_SCANCODE_UP;
        case VK_RIGHT: return MC_SCANCODE_RIGHT;
        case VK_DOWN: return MC_SCANCODE_DOWN;
        case VK_TAB: return MC_SCANCODE_TAB;
        case VK_RETURN: return MC_SCANCODE_RETURN;
        case VK_LSHIFT: return MC_SCANCODE_LSHIFT;
        case VK_RSHIFT: return MC_SCANCODE_RSHIFT;
        case VK_LCONTROL: return MC_SCANCODE_LCTRL;
        case VK_RCONTROL: return MC_SCANCODE_RCTRL;
        case VK_LMENU: return MC_SCANCODE_LALT;
        case VK_RMENU: return MC_SCANCODE_RALT;
        case VK_LWIN: return MC_SCANCODE_LGUI;
        case VK_RWIN: return MC_SCANCODE_RGUI;
        case VK_ESCAPE: return MC_SCANCODE_ESCAPE;
        case VK_SPACE: return MC_SCANCODE_SPACE;
        case VK_BACK: return MC_SCANCODE_BACKSPACE;
        case VK_END: return MC_SCANCODE_END;
        case VK_INSERT: return MC_SCANCODE_INSERT;
        case VK_DELETE: return MC_SCANCODE_DELETE;
        case VK_HELP: return MC_SCANCODE_HELP;
        case VK_HOME: return MC_SCANCODE_HOME;
        case VK_PRIOR: return MC_SCANCODE_PAGEUP;
        case VK_NEXT: return MC_SCANCODE_PAGEDOWN;
#elif defined __linux__
        case XK_A: return MC_SCANCODE_A;
        case XK_B: return MC_SCANCODE_B;
        case XK_C: return MC_SCANCODE_C;
        case XK_D: return MC_SCANCODE_D;
        case XK_E: return MC_SCANCODE_E;
        case XK_F: return MC_SCANCODE_F;
        case XK_G: return MC_SCANCODE_G;
        case XK_H: return MC_SCANCODE_H;
        case XK_I: return MC_SCANCODE_I;
        case XK_J: return MC_SCANCODE_J;
        case XK_K: return MC_SCANCODE_K;
        case XK_L: return MC_SCANCODE_L;
        case XK_M: return MC_SCANCODE_M;
        case XK_N: return MC_SCANCODE_N;
        case XK_O: return MC_SCANCODE_O;
        case XK_P: return MC_SCANCODE_P;
        case XK_Q: return MC_SCANCODE_Q;
        case XK_R: return MC_SCANCODE_R;
        case XK_S: return MC_SCANCODE_S;
        case XK_T: return MC_SCANCODE_T;
        case XK_U: return MC_SCANCODE_U;
        case XK_V: return MC_SCANCODE_V;
        case XK_W: return MC_SCANCODE_W;
        case XK_X: return MC_SCANCODE_X;
        case XK_Y: return MC_SCANCODE_Y;
        case XK_Z: return MC_SCANCODE_Z;
        case XK_equal: return MC_SCANCODE_0;
        case XK_exclam: return MC_SCANCODE_1;
        case XK_quotedbl: return MC_SCANCODE_2;
        case XK_section: return MC_SCANCODE_3;
        case XK_dollar: return MC_SCANCODE_4;
        case XK_percent: return MC_SCANCODE_5;
        case XK_ampersand: return MC_SCANCODE_6;
        case XK_slash: return MC_SCANCODE_7;
        case XK_quoteright: return MC_SCANCODE_8;
        case XK_parenleft: return MC_SCANCODE_9;
        case XK_KP_0: return MC_SCANCODE_KP_0;
        case XK_KP_1: return MC_SCANCODE_KP_1;
        case XK_KP_2: return MC_SCANCODE_KP_2;
        case XK_KP_3: return MC_SCANCODE_KP_3;
        case XK_KP_4: return MC_SCANCODE_KP_4;
        case XK_KP_5: return MC_SCANCODE_KP_5;
        case XK_KP_6: return MC_SCANCODE_KP_6;
        case XK_KP_7: return MC_SCANCODE_KP_7;
        case XK_KP_8: return MC_SCANCODE_KP_8;
        case XK_KP_9: return MC_SCANCODE_KP_9;
        case XK_KP_Multiply: return MC_SCANCODE_KP_MULTIPLY;
        case XK_KP_Add: return MC_SCANCODE_KP_PLUS;
        case XK_KP_Separator: return MC_SCANCODE_KP_EQUALS;
        case XK_KP_Subtract: return MC_SCANCODE_KP_MINUS;
        case XK_KP_Decimal: return MC_SCANCODE_KP_DECIMAL;
        case XK_KP_Divide: return MC_SCANCODE_KP_DIVIDE;
        case XK_F1: return MC_SCANCODE_F1;
        case XK_F2: return MC_SCANCODE_F2;
        case XK_F3: return MC_SCANCODE_F3;
        case XK_F4: return MC_SCANCODE_F4;
        case XK_F5: return MC_SCANCODE_F5;
        case XK_F6: return MC_SCANCODE_F6;
        case XK_F7: return MC_SCANCODE_F7;
        case XK_F8: return MC_SCANCODE_F8;
        case XK_F9: return MC_SCANCODE_F9;
        case XK_F10: return MC_SCANCODE_F10;
        case XK_F11: return MC_SCANCODE_F11;
        case XK_F12: return MC_SCANCODE_F12;
        case XK_Left: return MC_SCANCODE_LEFT;
        case XK_Right: return MC_SCANCODE_RIGHT;
        case XK_Up: return MC_SCANCODE_UP;
        case XK_Down: return MC_SCANCODE_DOWN;
        case XK_Tab: return MC_SCANCODE_TAB;
        case XK_Return: return MC_SCANCODE_RETURN;
        case XK_KP_Enter: return MC_SCANCODE_KP_ENTER;
        case XK_Shift_L: return MC_SCANCODE_LSHIFT;
        case XK_Shift_R: return MC_SCANCODE_RSHIFT;
        case XK_Control_L: return MC_SCANCODE_LCTRL;
        case XK_Control_R: return MC_SCANCODE_RCTRL;
        case XK_Alt_L: return MC_SCANCODE_LALT;
        case XK_Alt_R: return MC_SCANCODE_RALT;
        case XK_Super_R: return MC_SCANCODE_LGUI;
        case XK_Super_L: return MC_SCANCODE_RGUI;
        case XK_Escape: return MC_SCANCODE_ESCAPE;
        case XK_space: return MC_SCANCODE_SPACE;
        case XK_BackSpace: return MC_SCANCODE_BACKSPACE;
        case XK_End: return MC_SCANCODE_END;
        case XK_Insert: return MC_SCANCODE_INSERT;
        case XK_Delete: return MC_SCANCODE_DELETE;
        case XK_Help: return MC_SCANCODE_HELP;
        case XK_Home: return MC_SCANCODE_HOME;
        case XK_Prior: return MC_SCANCODE_PAGEUP;
        case XK_Next: return MC_SCANCODE_PAGEDOWN;
#endif
    }

    return 0;
}

SCANCODE keycode_to_scancode(KEYCODE keycode) {
    return SDL_GetScancodeFromKey(keycode, nullptr);
}

KEYCODE scancode_to_keycode(SCANCODE scancode) {
    return SDL_GetKeyFromScancode((SDL_Scancode)scancode, 0, false);
}

}
