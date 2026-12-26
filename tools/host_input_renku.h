// SPDX-License-Identifier: GPL-2.0-or-later
// The keys of Renku OS (a Haiku fork) for the guest. A BView gets each key as
// its key code of the system ("key" in B_KEY_DOWN, the position on the
// keyboard, whatever the keymap) and the state of every key ("states", one
// bit per key code). The Linux host gets USB usages from SDL and turns them
// into Windows keys with src/usb_keys.h; this header gives the same usages,
// so the Windows keys come from the one table. The codes are those of
// Haiku's keyboard drivers (the USB table of hid_shared, the AT table).
#pragma once
#include <cstdint>

namespace HostInputRenku
{
// USB usage (page 7) of each key code, 0 for none.
constexpr uint8_t Usages[0x80] = {
    // 0x00: -, Esc, F1..F12, Print, Scroll Lock
    0, 0x29, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47,
    // 0x10: Pause, `, 1..0, -, =, Backspace
    0x48, 0x35, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2d, 0x2e, 0x2a,
    // 0x1f: Insert, Home, Page up, Num Lock, pad / * -
    0x49, 0x4a, 0x4b, 0x53, 0x54, 0x55, 0x56,
    // 0x26: Tab, Q W E R T Y U I O P [ ] backslash
    0x2b, 0x14, 0x1a, 0x08, 0x15, 0x17, 0x1c, 0x18, 0x0c, 0x12, 0x13, 0x2f, 0x30, 0x31,
    // 0x34: Delete, End, Page down, pad 7 8 9 +, Caps Lock
    0x4c, 0x4d, 0x4e, 0x5f, 0x60, 0x61, 0x57, 0x39,
    // 0x3c: A S D F G H J K L ; ' Enter, pad 4 5 6
    0x04, 0x16, 0x07, 0x09, 0x0a, 0x0b, 0x0d, 0x0e, 0x0f, 0x33, 0x34, 0x28, 0x5c, 0x5d, 0x5e,
    // 0x4b: left Shift, Z X C V B N M , . /, right Shift
    0xe1, 0x1d, 0x1b, 0x06, 0x19, 0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xe5,
    // 0x57: Up, pad 1 2 3 Enter
    0x52, 0x59, 0x5a, 0x5b, 0x58,
    // 0x5c: left Ctrl, left Alt, Space, right Alt, right Ctrl, Left, Down, Right
    0xe0, 0xe2, 0x2c, 0xe6, 0xe4, 0x50, 0x51, 0x4f,
    // 0x64: pad 0 ., left and right Windows, Menu, the key between left Shift and Z
    0x62, 0x63, 0xe3, 0xe7, 0x65, 0x64,
    // 0x6a: Yen, Ro, Muhenkan, Henkan, Katakana/Hiragana, -, pad . (ABNT2)
    0x89, 0x87, 0x8b, 0x8a, 0x88, 0, 0x85,
    // 0x71..0x7f
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
static_assert(Usages[0x47] == 0x28 && Usages[0x5e] == 0x2c && Usages[0x69] == 0x64 && Usages[0x70] == 0x85,
              "the rows of the table end where the key codes say");
inline unsigned Usage(int32_t key) { return key >= 0 && key < 0x80 ? Usages[key] : 0; }
// Whether the key is down in a "states" array of B_KEY_DOWN or B_MODIFIERS_CHANGED.
inline bool Down(const uint8_t *states, unsigned key) { return states[key >> 3] & (1 << (7 - (key & 7))); }
// The keys that come as B_MODIFIERS_CHANGED and not as B_KEY_DOWN: the
// modifiers and the three locks.
constexpr uint8_t Modifiers[] = {0x4b, 0x56, 0x5c, 0x60, 0x5d, 0x5f, 0x66, 0x67, 0x3b, 0x22, 0x0f};
// The USB modifier byte of the guest (src/x86_app.h, KeyboardModifiers) from
// the keys that are down.
inline unsigned UsbModifiers(const uint8_t *states)
{
    constexpr uint8_t keys[8] = {0x5c, 0x4b, 0x5d, 0x66, 0x60, 0x56, 0x5f, 0x67};
    unsigned mask = 0;
    for (unsigned i = 0; i < 8; ++i)
        if (Down(states, keys[i])) mask |= 1u << i;
    return mask;
}
}
