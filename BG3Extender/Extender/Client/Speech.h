#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace bg3se::speech {

struct Status {
    std::string State;
    std::string Backend;
    std::string Error;
    size_t Pending;
};

// Calls copy all input; only the worker accesses Prism. Success means queued.
bool Speak(std::string_view text, bool interrupt = true);
void Stop();
void Refresh();
#if defined(__APPLE__)
// Forgets the lines that still wait. The Control key silences VoiceOver itself; what waited must not follow then.
void DropWaiting();
#endif
Status GetStatus();
// Call on the game Exit transition, never under the Windows loader lock.
void Shutdown();

}
