/* Part of Cerminality. Key numbers and modifiers taken from kitty's modified
 * glfw/glfw3.h in December 2026; this is not the original GLFW header.
 * Additions Copyright (C) Kovid Goyal, GPL-3.0. Original notice:
 *
 * Copyright (c) 2002-2006 Marcus Geelnard
 * Copyright (c) 2006-2019 Camilla Löwy <elmindreda@glfw.org>
 *
 * This software is provided 'as-is', without any express or implied
 * warranty. In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would
 *    be appreciated but is not required.
 *
 * 2. Altered source versions must be plainly marked as such, and must not
 *    be misrepresented as being the original software.
 *
 * 3. This notice may not be removed or altered from any source
 *    distribution.
 *
 */
#pragma once
#include <stdint.h>
enum {
    GLFW_FKEY_FIRST = 0xe000u,
    GLFW_FKEY_ESCAPE = 0xe000u,
    GLFW_FKEY_ENTER = 0xe001u,
    GLFW_FKEY_TAB = 0xe002u,
    GLFW_FKEY_BACKSPACE = 0xe003u,
    GLFW_FKEY_INSERT = 0xe004u,
    GLFW_FKEY_DELETE = 0xe005u,
    GLFW_FKEY_LEFT = 0xe006u,
    GLFW_FKEY_RIGHT = 0xe007u,
    GLFW_FKEY_UP = 0xe008u,
    GLFW_FKEY_DOWN = 0xe009u,
    GLFW_FKEY_PAGE_UP = 0xe00au,
    GLFW_FKEY_PAGE_DOWN = 0xe00bu,
    GLFW_FKEY_HOME = 0xe00cu,
    GLFW_FKEY_END = 0xe00du,
    GLFW_FKEY_CAPS_LOCK = 0xe00eu,
    GLFW_FKEY_SCROLL_LOCK = 0xe00fu,
    GLFW_FKEY_NUM_LOCK = 0xe010u,
    GLFW_FKEY_PRINT_SCREEN = 0xe011u,
    GLFW_FKEY_PAUSE = 0xe012u,
    GLFW_FKEY_MENU = 0xe013u,
    GLFW_FKEY_F1 = 0xe014u,
    GLFW_FKEY_F2 = 0xe015u,
    GLFW_FKEY_F3 = 0xe016u,
    GLFW_FKEY_F4 = 0xe017u,
    GLFW_FKEY_F5 = 0xe018u,
    GLFW_FKEY_F6 = 0xe019u,
    GLFW_FKEY_F7 = 0xe01au,
    GLFW_FKEY_F8 = 0xe01bu,
    GLFW_FKEY_F9 = 0xe01cu,
    GLFW_FKEY_F10 = 0xe01du,
    GLFW_FKEY_F11 = 0xe01eu,
    GLFW_FKEY_F12 = 0xe01fu,
    GLFW_FKEY_F13 = 0xe020u,
    GLFW_FKEY_F14 = 0xe021u,
    GLFW_FKEY_F15 = 0xe022u,
    GLFW_FKEY_F16 = 0xe023u,
    GLFW_FKEY_F17 = 0xe024u,
    GLFW_FKEY_F18 = 0xe025u,
    GLFW_FKEY_F19 = 0xe026u,
    GLFW_FKEY_F20 = 0xe027u,
    GLFW_FKEY_F21 = 0xe028u,
    GLFW_FKEY_F22 = 0xe029u,
    GLFW_FKEY_F23 = 0xe02au,
    GLFW_FKEY_F24 = 0xe02bu,
    GLFW_FKEY_F25 = 0xe02cu,
    GLFW_FKEY_F26 = 0xe02du,
    GLFW_FKEY_F27 = 0xe02eu,
    GLFW_FKEY_F28 = 0xe02fu,
    GLFW_FKEY_F29 = 0xe030u,
    GLFW_FKEY_F30 = 0xe031u,
    GLFW_FKEY_F31 = 0xe032u,
    GLFW_FKEY_F32 = 0xe033u,
    GLFW_FKEY_F33 = 0xe034u,
    GLFW_FKEY_F34 = 0xe035u,
    GLFW_FKEY_F35 = 0xe036u,
    GLFW_FKEY_KP_0 = 0xe037u,
    GLFW_FKEY_KP_1 = 0xe038u,
    GLFW_FKEY_KP_2 = 0xe039u,
    GLFW_FKEY_KP_3 = 0xe03au,
    GLFW_FKEY_KP_4 = 0xe03bu,
    GLFW_FKEY_KP_5 = 0xe03cu,
    GLFW_FKEY_KP_6 = 0xe03du,
    GLFW_FKEY_KP_7 = 0xe03eu,
    GLFW_FKEY_KP_8 = 0xe03fu,
    GLFW_FKEY_KP_9 = 0xe040u,
    GLFW_FKEY_KP_DECIMAL = 0xe041u,
    GLFW_FKEY_KP_DIVIDE = 0xe042u,
    GLFW_FKEY_KP_MULTIPLY = 0xe043u,
    GLFW_FKEY_KP_SUBTRACT = 0xe044u,
    GLFW_FKEY_KP_ADD = 0xe045u,
    GLFW_FKEY_KP_ENTER = 0xe046u,
    GLFW_FKEY_KP_EQUAL = 0xe047u,
    GLFW_FKEY_KP_SEPARATOR = 0xe048u,
    GLFW_FKEY_KP_LEFT = 0xe049u,
    GLFW_FKEY_KP_RIGHT = 0xe04au,
    GLFW_FKEY_KP_UP = 0xe04bu,
    GLFW_FKEY_KP_DOWN = 0xe04cu,
    GLFW_FKEY_KP_PAGE_UP = 0xe04du,
    GLFW_FKEY_KP_PAGE_DOWN = 0xe04eu,
    GLFW_FKEY_KP_HOME = 0xe04fu,
    GLFW_FKEY_KP_END = 0xe050u,
    GLFW_FKEY_KP_INSERT = 0xe051u,
    GLFW_FKEY_KP_DELETE = 0xe052u,
    GLFW_FKEY_KP_BEGIN = 0xe053u,
    GLFW_FKEY_MEDIA_PLAY = 0xe054u,
    GLFW_FKEY_MEDIA_PAUSE = 0xe055u,
    GLFW_FKEY_MEDIA_PLAY_PAUSE = 0xe056u,
    GLFW_FKEY_MEDIA_REVERSE = 0xe057u,
    GLFW_FKEY_MEDIA_STOP = 0xe058u,
    GLFW_FKEY_MEDIA_FAST_FORWARD = 0xe059u,
    GLFW_FKEY_MEDIA_REWIND = 0xe05au,
    GLFW_FKEY_MEDIA_TRACK_NEXT = 0xe05bu,
    GLFW_FKEY_MEDIA_TRACK_PREVIOUS = 0xe05cu,
    GLFW_FKEY_MEDIA_RECORD = 0xe05du,
    GLFW_FKEY_LOWER_VOLUME = 0xe05eu,
    GLFW_FKEY_RAISE_VOLUME = 0xe05fu,
    GLFW_FKEY_MUTE_VOLUME = 0xe060u,
    GLFW_FKEY_LEFT_SHIFT = 0xe061u,
    GLFW_FKEY_LEFT_CONTROL = 0xe062u,
    GLFW_FKEY_LEFT_ALT = 0xe063u,
    GLFW_FKEY_LEFT_SUPER = 0xe064u,
    GLFW_FKEY_LEFT_HYPER = 0xe065u,
    GLFW_FKEY_LEFT_META = 0xe066u,
    GLFW_FKEY_RIGHT_SHIFT = 0xe067u,
    GLFW_FKEY_RIGHT_CONTROL = 0xe068u,
    GLFW_FKEY_RIGHT_ALT = 0xe069u,
    GLFW_FKEY_RIGHT_SUPER = 0xe06au,
    GLFW_FKEY_RIGHT_HYPER = 0xe06bu,
    GLFW_FKEY_RIGHT_META = 0xe06cu,
    GLFW_FKEY_ISO_LEVEL3_SHIFT = 0xe06du,
    GLFW_FKEY_ISO_LEVEL5_SHIFT = 0xe06eu,
    GLFW_FKEY_LAST = 0xe06eu
};
#define GLFW_RELEASE 0
#define GLFW_PRESS 1
#define GLFW_REPEAT 2
#define GLFW_MOD_SHIFT 0x0001
#define GLFW_MOD_ALT 0x0002
#define GLFW_MOD_CONTROL 0x0004
#define GLFW_MOD_SUPER 0x0008
#define GLFW_MOD_HYPER 0x0010
#define GLFW_MOD_META 0x0020
#define GLFW_MOD_CAPS_LOCK 0x0040
#define GLFW_MOD_NUM_LOCK 0x0080
#define GLFW_MOD_LAST GLFW_MOD_NUM_LOCK
#define GLFW_LOCK_MASK (GLFW_MOD_NUM_LOCK | GLFW_MOD_CAPS_LOCK)
typedef struct GLFWkeyevent {
    uint32_t key, shifted_key, alternate_key;
    int action, mods;
    const char *text;
} GLFWkeyevent;
