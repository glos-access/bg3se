#pragma once
// Where Ext.IO keeps its files on macOS (ExtenderFolder.cpp).
#include <string>

namespace bg3se::macos {

// ~/Library/Application Support/BG3Access/Script Extender
std::string const& ExtenderFolder();
// Before the game runs: takes over what an earlier version kept in Documents. Returns what to write in the log.
std::string TakeOverExtenderFolder(std::string const& old, std::string const& folder, double patience = 20);

}
