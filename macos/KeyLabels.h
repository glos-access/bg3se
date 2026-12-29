#pragma once
// What the player's keyboard prints on its keys (KeyLabels.mm). A key is known by its place: the SDL scancode.
#include <string>

namespace bg3se::macos {

// Reads the keyboard layout in use, on the main thread: at the start, and whenever the player chooses another one.
void ReadKeyLabels();
// The same from a layout's own data (kTISPropertyUnicodeKeyLayoutData).
void ReadKeyLabels(void const* layout);
// The sign on a key, a letter as a capital; empty for a key without one.
std::string KeyLabel(int scancode);
// The small letter a key types; 0 for a digit, a sign and a dead key.
char32_t TypedLetter(int scancode);

}
