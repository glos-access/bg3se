#pragma once
// Controllers and the mouse of the Mac game (Pad.cpp).
#include <string>
#include <macos/KeyLabels.h>

namespace bg3se::macos {

// Functions of the game, filled by BindGame.
extern void* StickChangedTarget;
extern void* InjectInputTarget;
extern void* RegisterDeviceTarget;
extern void* UnregisterDeviceTarget;

bool InstallPad();
// Once per frame, on the main thread.
void UpdatePad();
void PadDisconnected();
// Once per frame as well: no Shift or Control stays down for the game that the player has let go of (Input.mm).
void CheckModifiers();
// The pointer rests at this place of the game's picture, given in the picture's own size from the top left corner
// (Input.mm). The system's pointer does not move.
void MovePointer(float x, float y, float width, float height);
// For tests: !pad connect | disconnect | button <SDL button> <1 or 0> | axis <SDL axis> <-32767 to 32767>
void SimulatePad(std::string const& words);

}
