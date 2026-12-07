#pragma once
#include <cstdint>

namespace bg3se::navigation::action {
// InputControllerFlags::ControllerMode: the game's own record that a pad drives
// this input controller (0x1B on the pad, 0x1A on the keyboard, live 2026-12-02).
constexpr uint8_t ControllerMode = 0x1;

// Reversed on bg3_dx11 (the build whose SetRunningTask thunk is RVA 0x4245940):
// MoveTo's GetPriority (vtable slot 9, RVA 0x4263090) returns -1 while the input
// controller is in ControllerMode, unless a gate (RVA 0x1b41980) accepts. The gate
// accepts when the player's pad cursor is out (GameCameraBehavior.TargetMode 1,
// which ToggleInputMode, the left stick click, flips at RVA 0x1c4aa10) and in a
// few party states. Nothing else in MoveTo, its Enter, or SetRunningTask reads
// the bit. A movement command on the pad is therefore evaluated as the pointer
// path evaluates it.
inline bool PadMoveRoute(uint8_t controllerFlags, bool moveOnly) {
    return moveOnly && (controllerFlags & ControllerMode) != 0;
}

// Clears bits for one synchronous evaluation, then puts those bits back as they
// were. Any other bit the game changes meanwhile is kept.
template<class T> class ScopedClear {
public:
    ScopedClear(T& value, T bits) : value_(value), bits_(bits), saved_(T(value & bits)) { value_ = T(value_ & T(~bits)); }
    ~ScopedClear() { value_ = T(T(value_ & T(~bits_)) | saved_); }
    ScopedClear(ScopedClear const&) = delete;
    ScopedClear& operator=(ScopedClear const&) = delete;
private:
    T& value_; T bits_; T saved_;
};
}
