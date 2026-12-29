#pragma once
// The extender's console for macOS: a socket in the player's own folder, one client at a time.
//   nc -U "$HOME/Library/Application Support/BG3Access/console"
#include <functional>
#include <string>
#include <string_view>

namespace bg3se::macos {

// ~/Library/Application Support/BG3Access, made when it is missing.
std::string SupportFolder();
// Serves the socket for the rest of the program's life; calls back with every line typed.
void RunConsoleSocket(std::function<void(std::string const&)> command);
// Tests that nobody listens to: BG3ACCESS_TEST is set. What the mod says goes to the log alone, the mod
// takes the window for the active one, and the console presses keys: !key <the Mac's key number> [scag]
bool TestMode();
void PressKey(std::string const& words);
// !flags <the Mac's key number> <flags, hexadecimal>: one report of a modifier key, 59 40001 for the left Control key going down
void ReportModifier(std::string const& words);
// For tests as well: !peek <address> [words] writes memory to the console, without a crash on a wrong address
void Peek(std::string const& words);
// One message to the connected client, if there is one. Never waits.
void SendToConsole(std::string_view message);

}
