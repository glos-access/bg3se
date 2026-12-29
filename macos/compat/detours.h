#pragma once
// Hooks go in one by one on macOS (macos/Hook.h); the transaction calls around them stay in place.
#include <windows.h>
inline LONG DetourTransactionBegin() { return 0; }
inline LONG DetourTransactionCommit() { return 0; }
inline HANDLE GetCurrentThread() { return nullptr; }
inline LONG DetourUpdateThread(HANDLE) { return 0; }
