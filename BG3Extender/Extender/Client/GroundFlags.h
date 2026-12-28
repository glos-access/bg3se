#pragma once
#include <cstdint>

namespace bg3se::navigation {
// What bars a walk on an AI grid tile. The game's path settings start with this mask for a moving
// body (their constructor writes it, bg3_dx11.exe 0x141bcc979, Patch 8 hotfix 10), and its test of
// a place against a mask refuses a tile with any of the bits set (0x140e3c970, called with this
// same mask from 0x144227071). AiPath::Reset has the same bits without the door.
// The bits are AiBaseFlags', and AiExtraFlags' Chasm (0x100, from bit 46).
inline constexpr uint64_t WalkBarWall=0x4, WalkBarItem=0x80, WalkBarDoor=0x400000, WalkBarChasm=1ull<<54;
inline constexpr uint64_t WalkBarMask=WalkBarWall|WalkBarItem|WalkBarDoor|WalkBarChasm;
static_assert(WalkBarMask==0x40000000400084ull);
// The flag that bars the tile, by the extender's name for it, or "" for ground the game walks on.
// Where several do, the one that says most about the place.
inline char const* WalkBarredBy(uint64_t flags) {
    if(flags&WalkBarChasm) return "Chasm";
    if(flags&WalkBarWall) return "WalkBlock2";
    if(flags&WalkBarItem) return "WalkBlockItem";
    if(flags&WalkBarDoor) return "Door";
    return "";
}
}
