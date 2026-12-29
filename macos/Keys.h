#pragma once
// The number of a key on the Mac (kVK_..., the same on every keyboard for the same place) as the SDL
// scancode our Lua layer works with.
#include <SDL_scancode.h>
#include <cstdint>

namespace bg3se::macos {

inline SDL_Scancode KeyToScancode(uint16_t key)
{
    static constexpr struct Table
    {
        uint16_t Codes[128]{};
        constexpr Table()
        {
            constexpr struct { uint8_t Key; uint16_t Code; } Pairs[] = {
                {0x00, SDL_SCANCODE_A}, {0x0b, SDL_SCANCODE_B}, {0x08, SDL_SCANCODE_C}, {0x02, SDL_SCANCODE_D},
                {0x0e, SDL_SCANCODE_E}, {0x03, SDL_SCANCODE_F}, {0x05, SDL_SCANCODE_G}, {0x04, SDL_SCANCODE_H},
                {0x22, SDL_SCANCODE_I}, {0x26, SDL_SCANCODE_J}, {0x28, SDL_SCANCODE_K}, {0x25, SDL_SCANCODE_L},
                {0x2e, SDL_SCANCODE_M}, {0x2d, SDL_SCANCODE_N}, {0x1f, SDL_SCANCODE_O}, {0x23, SDL_SCANCODE_P},
                {0x0c, SDL_SCANCODE_Q}, {0x0f, SDL_SCANCODE_R}, {0x01, SDL_SCANCODE_S}, {0x11, SDL_SCANCODE_T},
                {0x20, SDL_SCANCODE_U}, {0x09, SDL_SCANCODE_V}, {0x0d, SDL_SCANCODE_W}, {0x07, SDL_SCANCODE_X},
                {0x10, SDL_SCANCODE_Y}, {0x06, SDL_SCANCODE_Z},
                {0x12, SDL_SCANCODE_1}, {0x13, SDL_SCANCODE_2}, {0x14, SDL_SCANCODE_3}, {0x15, SDL_SCANCODE_4},
                {0x17, SDL_SCANCODE_5}, {0x16, SDL_SCANCODE_6}, {0x1a, SDL_SCANCODE_7}, {0x1c, SDL_SCANCODE_8},
                {0x19, SDL_SCANCODE_9}, {0x1d, SDL_SCANCODE_0},
                {0x24, SDL_SCANCODE_RETURN}, {0x35, SDL_SCANCODE_ESCAPE}, {0x33, SDL_SCANCODE_BACKSPACE},
                {0x30, SDL_SCANCODE_TAB}, {0x31, SDL_SCANCODE_SPACE}, {0x1b, SDL_SCANCODE_MINUS},
                {0x18, SDL_SCANCODE_EQUALS}, {0x21, SDL_SCANCODE_LEFTBRACKET}, {0x1e, SDL_SCANCODE_RIGHTBRACKET},
                {0x2a, SDL_SCANCODE_BACKSLASH}, {0x29, SDL_SCANCODE_SEMICOLON}, {0x27, SDL_SCANCODE_APOSTROPHE},
                {0x32, SDL_SCANCODE_GRAVE}, {0x2b, SDL_SCANCODE_COMMA}, {0x2f, SDL_SCANCODE_PERIOD},
                {0x2c, SDL_SCANCODE_SLASH}, {0x39, SDL_SCANCODE_CAPSLOCK}, {0x0a, SDL_SCANCODE_NONUSBACKSLASH},
                {0x7a, SDL_SCANCODE_F1}, {0x78, SDL_SCANCODE_F2}, {0x63, SDL_SCANCODE_F3}, {0x76, SDL_SCANCODE_F4},
                {0x60, SDL_SCANCODE_F5}, {0x61, SDL_SCANCODE_F6}, {0x62, SDL_SCANCODE_F7}, {0x64, SDL_SCANCODE_F8},
                {0x65, SDL_SCANCODE_F9}, {0x6d, SDL_SCANCODE_F10}, {0x67, SDL_SCANCODE_F11}, {0x6f, SDL_SCANCODE_F12},
                {0x69, SDL_SCANCODE_PRINTSCREEN}, {0x6b, SDL_SCANCODE_SCROLLLOCK}, {0x71, SDL_SCANCODE_PAUSE},
                {0x6a, SDL_SCANCODE_F16}, {0x40, SDL_SCANCODE_F17}, {0x4f, SDL_SCANCODE_F18}, {0x50, SDL_SCANCODE_F19},
                {0x72, SDL_SCANCODE_INSERT}, {0x73, SDL_SCANCODE_HOME}, {0x74, SDL_SCANCODE_PAGEUP},
                {0x75, SDL_SCANCODE_DELETE}, {0x77, SDL_SCANCODE_END}, {0x79, SDL_SCANCODE_PAGEDOWN},
                {0x7c, SDL_SCANCODE_RIGHT}, {0x7b, SDL_SCANCODE_LEFT}, {0x7d, SDL_SCANCODE_DOWN}, {0x7e, SDL_SCANCODE_UP},
                {0x47, SDL_SCANCODE_NUMLOCKCLEAR}, {0x4b, SDL_SCANCODE_KP_DIVIDE}, {0x43, SDL_SCANCODE_KP_MULTIPLY},
                {0x4e, SDL_SCANCODE_KP_MINUS}, {0x45, SDL_SCANCODE_KP_PLUS}, {0x4c, SDL_SCANCODE_KP_ENTER},
                {0x53, SDL_SCANCODE_KP_1}, {0x54, SDL_SCANCODE_KP_2}, {0x55, SDL_SCANCODE_KP_3}, {0x56, SDL_SCANCODE_KP_4},
                {0x57, SDL_SCANCODE_KP_5}, {0x58, SDL_SCANCODE_KP_6}, {0x59, SDL_SCANCODE_KP_7}, {0x5b, SDL_SCANCODE_KP_8},
                {0x5c, SDL_SCANCODE_KP_9}, {0x52, SDL_SCANCODE_KP_0}, {0x41, SDL_SCANCODE_KP_PERIOD},
                {0x51, SDL_SCANCODE_KP_EQUALS}, {0x6e, SDL_SCANCODE_APPLICATION},
                {0x3b, SDL_SCANCODE_LCTRL}, {0x38, SDL_SCANCODE_LSHIFT}, {0x3a, SDL_SCANCODE_LALT}, {0x37, SDL_SCANCODE_LGUI},
                {0x3e, SDL_SCANCODE_RCTRL}, {0x3c, SDL_SCANCODE_RSHIFT}, {0x3d, SDL_SCANCODE_RALT}, {0x36, SDL_SCANCODE_RGUI},
            };
            for (auto const& pair : Pairs) Codes[pair.Key] = pair.Code;
        }
    } Keys;
    return key < 128 ? (SDL_Scancode)Keys.Codes[key] : SDL_SCANCODE_UNKNOWN;
}

// The other way round; 0xffff for a key the Mac does not have.
inline uint16_t ScancodeToKey(SDL_Scancode code)
{
    if (code != SDL_SCANCODE_UNKNOWN)
        for (uint16_t key = 0; key < 128; ++key) if (KeyToScancode(key) == code) return key;
    return 0xffff;
}

}
