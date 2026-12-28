#pragma once
#include <optional>

namespace bg3se::keyboard {
// SDL scancode to the keyboard's own scan code (set 1), for the typing block without the digits,
// or 0. SDL names a key by its place on the board, the same on every layout.
inline unsigned ScanOf(int key) {
    static constexpr unsigned Letters[] = {
        0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, // A to M
        0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C, // N to Z
    };
    if (key >= 4 && key <= 29) return Letters[key - 4];
    switch (key) {
    case 45: return 0x0C; // minus
    case 46: return 0x0D; // equals
    case 47: return 0x1A; // left bracket
    case 48: return 0x1B; // right bracket
    case 49: case 50: return 0x2B; // backslash, and its ISO twin
    case 51: return 0x27; // semicolon
    case 52: return 0x28; // apostrophe
    case 53: return 0x29; // grave
    case 54: return 0x33; // comma
    case 55: return 0x34; // period
    case 56: return 0x35; // slash
    case 100: return 0x56; // the ISO key beside the left shift
    default: return 0;
    }
}

struct Sign {
    wchar_t Unit;
    bool Letter;
};
// What is printed on a key, by what it types: a letter in capitals where the shift types that capital
// (Q on AZERTY's A), as it is where the shift types something else (the accented letters of AZERTY,
// the sharp s of QWERTZ), a dead key by its accent. Nothing for a key that types nothing, and for
// every key of a layout without Latin letters: those boards print the Latin ones as well.
//   type(scan, shift): the character the key types in the player's layout, 0 for none
//   upper(unit), letter(unit): Windows' capital of a character, and whether it is a letter
template<class Type, class Upper, class IsLetter>
std::optional<Sign> PrintedSign(int key, Type&& type, Upper&& upper, IsLetter&& letter) {
    unsigned scan = ScanOf(key);
    if (scan == 0) return {};
    wchar_t latin = type(ScanOf(4), false); // the A key: Q on AZERTY, a Cyrillic letter on a Russian layout
    if (latin == 0 || latin >= 0x250) return {};
    wchar_t unit = type(scan, false);
    if (unit <= L' ') return {};
    if (!letter(unit)) return Sign{ unit, false };
    wchar_t capital = upper(unit);
    return Sign{ type(scan, true) == capital ? capital : unit, true };
}

// The sign on a key in the layout the game's window types with (SDL.cpp); nothing before the window
// has had its first event.
std::optional<Sign> SignOn(int key);
}
