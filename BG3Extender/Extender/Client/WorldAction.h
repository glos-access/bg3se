#pragma once
#include <cstdint>
#include <type_traits>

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

// The pointer hit the game builds when the mouse rests on something, built for a
// target the layer names instead. ActAt builds it for the one call that chooses a
// task; WriteHover keeps it on screen frame after frame until the game's own click
// or menu button reads it. Both build it here, so there is one rule.
//
// Both hit slots carry the same hit, and Flags names its kind. Observed on the
// Nautiloid: item = 1 with Item, Tooltip and PlaceableEntity; corpse = 2 with only
// DeadCharacter. In the executable, ItemUse's GetPriority requires
// Inner[0].Item == Inner[0].Tooltip, and Dialog's GetPriority takes its target from
// Inner[0].Tooltip alone, so living characters carry it too. Live 2026-12-03: an
// item written as a living character (Character = Tooltip = the item), then the
// pad's X, hung the game in its own update.
//
// Flags is two bits, not a kind number (read in bg3_dx11.exe, 2026-12-09): bit 0 an
// item, bit 1 a character, living or dead; which handle is filled tells the two
// apart. The mouse's raycast job sets 2 for every character it hits (0x141c44a81)
// and 1 for an item (0x141c44c73); the game's own hover for a chosen entity
// (0x141c49310) writes Character, Tooltip and field_58 and sets 2 (0x141c495d7).
// Until then a living character was written with 0, a guess: attacks worked, but
// the game's ContextMenu on a party member opened nothing and its cursor took the
// hit for ground ("target point unreachable").
enum class HitKind : uint8_t { Character, Item, Corpse };

inline uint8_t HitFlags(HitKind kind) { return kind == HitKind::Item ? 1 : 2; }

inline HitKind ClassifyHit(bool isCharacter, bool isDead) {
    if (!isCharacter) return HitKind::Item;
    return isDead ? HitKind::Corpse : HitKind::Character;
}

// Clears the former hit identities and puts every position at the point. The
// game-owned validity metadata (AiGridTile, field_154_Flags) is left to the caller,
// which derives it from the point's navigation tile.
template<class Inner, class Vec> void PlaceHover(Inner& inner, Vec point) {
    inner.Inner = {}; inner.PlaceableObject = {}; inner.PlaceableEntity = {};
    inner.Position = point; inner.WorldPosition = point; inner.PlaceablePosition = point;
    inner.SceneryPosition = point;
    inner.Normal = inner.PlaceableNormal = inner.SceneryNormal = inner.WorldNormal = Vec{ 0, 1, 0 };
    inner.PlaceableFraction = inner.Fraction = inner.SceneryFraction = 1;
}

// Names the target in both hit slots as the pointer would name it.
template<class Inner, class Handle, class Vec> void AimHover(Inner& inner, Handle target, Vec point, HitKind kind) {
    std::remove_cvref_t<decltype(inner.Inner[0])> hit{};
    hit.GameObject = target;
    switch (kind) {
    case HitKind::Item:
        hit.Item = hit.Tooltip = target; hit.ItemPosition = hit.TooltipPosition = point;
        inner.PlaceableEntity = target;
        break;
    case HitKind::Corpse:
        hit.DeadCharacter = target; hit.DeadCharacterPosition = point;
        break;
    case HitKind::Character:
        hit.Character = hit.Tooltip = target; hit.CharacterPosition = hit.TooltipPosition = point;
        inner.PlaceableObject = inner.PlaceableEntity = target;
        break;
    }
    hit.Flags = HitFlags(kind);
    inner.Inner[0] = inner.Inner[1] = hit;
}
}
