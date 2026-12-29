#pragma once
// Addresses in the game by name. The Mac program carries its symbol table, so no pattern and no
// table of addresses per game version is needed.
#include <cstddef>
#include <string_view>

namespace bg3se {
struct GlobalTemplateManager;
struct GlobalTemplateBank;
}

namespace bg3se::macos {

// Reads the program's symbol table. False when there is none.
bool LoadSymbols();
// The address of a function or variable by its name in the symbol table, null when it is missing.
void* Symbol(std::string_view mangled);
size_t SymbolCount();
// Calls back for every symbol whose name starts with the prefix.
void EachSymbol(std::string_view prefix, void (*found)(std::string_view name, void* address, void* context), void* context);

// ls::CriticalSection and ls::SRWKernelLock of the game, used by the lock functions of compat/windows.h.
using LockProc = void (void* lock);
extern LockProc* LockForReading;
extern LockProc* UnlockForReading;
extern LockProc* LockForWriting;
extern LockProc* UnlockForWriting;
extern LockProc* LockSection;
extern LockProc* UnlockSection;

GlobalTemplateBank* CurrentTemplateBank(GlobalTemplateManager const* manager);

}
