#pragma once
// Inline hooks for arm64 macOS: a function's first three instructions are replaced by a jump to ours,
// and "original" receives a copy that still runs the old function. Replaces Detours.
#include <cstddef>
#include <cstdint>
#include <string>

namespace bg3se::macos {

// Fails, and changes nothing, when the start of the function cannot be moved safely; HookError()
// then says why.
bool AttachHook(void* target, void* replacement, void** original);
bool DetachHook(void* target);
std::string const& HookError();

// Writes code or constant data of the game. The page is swapped as a whole, so another thread
// running in it never finds it without its execute permission.
bool PatchCode(void* target, void const* bytes, size_t size);

}
