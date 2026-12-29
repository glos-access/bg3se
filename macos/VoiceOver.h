#pragma once
// What can be seen of VoiceOver from another program without any permission; SpeechPacing.h says what for.
#include <cstdint>
#include <string>

namespace bg3se::macos {

struct VoiceLook {
    bool Alive;      // VoiceOver runs, and the rest was read
    bool Running;    // its sound output runs; it goes on for 2 s after the last line
    int32_t Changes; // how often its threads have changed since it started
};
VoiceLook LookAtVoiceOver();

// For the log: what the speech worker did, or what went wrong.
void SpeechNote(bool error, std::string const& text);

}
