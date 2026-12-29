// Controllers and the mouse on macOS. Once per frame the game reads every controller through Apple's framework
// (cocoa::MFIInputDevice::UpdateControls, main thread) and hands on what it finds: sticks and triggers to
// OnStickChanged with SDL's axis numbers and SDL's range, buttons to ls::InputManager::InjectInput. Controllers
// Apple's framework does not know come from cocoa::HIDInputDevice, whose sticks go straight to InjectInput. Both
// functions are hooked, so a button or stick our layer owns never reaches the game. The steps are those of
// SDLPollEventInternal in Extender/Client/SDL.cpp.
#include <stdafx.h>
#include <Extender/ScriptExtender.h>
#include <Extender/Client/ExtensionStateClient.h>
#include <Extender/Client/GraphInput.h>
#include <Extender/Client/NavigationInput.h>
#include <Extender/Client/PadInput.h>
#include <GameDefinitions/Input.h>
#include <GameDefinitions/Resources.h>
#include <GameDefinitions/UI.h>
#include <macos/Hook.h>
#include <macos/Pad.h>

namespace bg3se::macos {

void* StickChangedTarget{ nullptr };
void* InjectInputTarget{ nullptr };
void* RegisterDeviceTarget{ nullptr };
void* UnregisterDeviceTarget{ nullptr };

namespace {

using StickProc = void (void* device, int axis, float value);
using InjectProc = void (input::InputManager* manager, input::InputRawChange const* change, bool debug);
StickProc* OriginalStick{ nullptr };
InjectProc* OriginalInject{ nullptr };

constexpr int Mouse = 1, FirstController = 3, Controllers = 8;
constexpr int FirstButton = 153, Buttons = 15; // controller_a to dpad_right stand in SDL's order
constexpr int NumberOffset = 0x171;            // cocoa::IInputDevice: which controller it is, from 0

float LastAxis[Controllers][6]{};
bool InStickChanged{ false };
// Sticks of a controller without Apple's framework, as they last were: such a one reports changes alone.
input::InputRawChange LastDirection[4]{}; // leftstick_xneg, _ypos, _xpos, _yneg

bool ToLua(SDL_Event& event)
{
    int result = 1;
    if (gExtender && gExtender->GetClient().HasExtensionState()) ecl::ExtensionState::Get().OnInputEvent(&event, result);
    return result == 1;
}

void ControllerUsed()
{
    graph::GetInput().ControllerInput();
    navigation::GetInput().ControllerInput();
}

// One axis has a new value; what the game may see of it.
int Axis(int which, int axis, int value, bool moved)
{
    if (axis < 2 && pad::GetInput().Axis(axis, value)) value = 0;
    if (axis >= 4 && pad::GetInput().Trigger(axis, value, which)) value = 0;
    if (!moved) return value;
    if (value > 16000 || value < -16000) ControllerUsed();
    SDL_Event event;
    memset(&event, 0, sizeof(event));
    event.type = SDL_CONTROLLERAXISMOTION;
    event.caxis.timestamp = SDL_GetTicks();
    event.caxis.which = which;
    event.caxis.axis = (Uint8)axis;
    event.caxis.value = (Sint16)std::clamp(value, -32768, 32767);
    ToLua(event);
    return value;
}

// Whether the game may see the button.
bool Button(int which, int button, bool pressed)
{
    if (pressed) ControllerUsed();
    if (pad::GetInput().Process(button, pressed, which) != pad::Input::Action::Pass) return false;
    SDL_Event event;
    memset(&event, 0, sizeof(event));
    event.type = pressed ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
    event.cbutton.timestamp = SDL_GetTicks();
    event.cbutton.which = which;
    event.cbutton.button = (Uint8)button;
    event.cbutton.state = pressed ? SDL_PRESSED : SDL_RELEASED;
    return ToLua(event);
}

bool MouseInput(input::InputRawChange const& change)
{
    glm::vec2 at{};
    if (auto resources = GetStaticSymbols().ls__gGlobalResourceManager; resources && *resources && (*resources)->UI)
        at = { (float)(*resources)->UI->NoesisUIManager.LastMouseX, (float)(*resources)->UI->NoesisUIManager.LastMouseY };
    auto id = (int)change.Input.InputId;
    SDL_Event event;
    memset(&event, 0, sizeof(event));
    if (id >= 123 && id <= 127) { // left2, middle, right2, x1, x2: SDL's buttons from 1 on
        auto pressed = change.Value.State != InputState::Released;
        event.type = pressed ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        event.button.button = (Uint8)(id - 122);
        event.button.state = pressed ? SDL_PRESSED : SDL_RELEASED;
        event.button.clicks = 1;
        event.button.x = (Sint32)at.x;
        event.button.y = (Sint32)at.y;
    } else if (id >= 133 && id <= 136 && change.Value.Value != 0) { // wheel_xpos, _xneg, _ypos, _yneg
        auto way = (id & 1) ? change.Value.Value : -change.Value.Value;
        event.type = SDL_MOUSEWHEEL;
        event.wheel.preciseX = id < 135 ? way : 0;
        event.wheel.preciseY = id < 135 ? 0 : way;
        event.wheel.x = (Sint32)event.wheel.preciseX;
        event.wheel.y = (Sint32)event.wheel.preciseY;
    } else return true;
    return ToLua(event);
}

void StickChanged(void* device, int axis, float value)
{
    int which = *(static_cast<uint8_t const*>(device) + NumberOffset);
    if (axis >= 0 && axis < 6 && which < Controllers) {
        auto moved = LastAxis[which][axis] != value;
        LastAxis[which][axis] = value;
        auto shown = Axis(which, axis, (int)value, moved);
        if (shown != (int)value) value = (float)shown;
    }
    InStickChanged = true;
    OriginalStick(device, axis, value);
    InStickChanged = false;
}

// The four directions of the left stick: each has a number of its own and a strength from 0 to 1.
bool LeftStickDirection(int which, input::InputRawChange const& change, input::InputRawChange& shown)
{
    auto direction = (int)change.Input.InputId - 140;
    if (direction < 0 || direction > 3) return false;
    LastDirection[direction] = change;
    auto strength = (int)(change.Value.Value2 * 32767.0f);
    // xneg and yneg push to the left and up, SDL's negative side
    auto value = Axis(which, direction & 1, direction == 0 || direction == 3 ? -strength : strength, true);
    if (value == 0) shown.Value = { 0, 0, InputState::Released };
    return true;
}

void InjectInput(input::InputManager* manager, input::InputRawChange const* change, bool debug)
{
    auto which = (int)change->Input.DeviceId - FirstController;
    auto shown = *change;
    if (which >= 0 && which < Controllers) {
        auto button = (int)change->Input.InputId - FirstButton;
        if (button >= 0 && button < Buttons) {
            if (!Button(which, button, change->Value.State != InputState::Released)) return;
        } else if (!InStickChanged && !LeftStickDirection(which, *change, shown)) {
            auto axis = (int)change->Input.InputId - 151; // lefttrigger, righttrigger
            if (axis == 0 || axis == 1)
                if (Axis(which, 4 + axis, (int)(change->Value.Value2 * 32767.0f), true) == 0) shown.Value = { 0, 0, InputState::Released };
        }
    } else if (change->Input.DeviceId == Mouse && !MouseInput(*change)) return;
    OriginalInject(manager, &shown, debug);
}

input::InputManager* Manager()
{
    auto manager = GetStaticSymbols().ls__gInputManager;
    return manager ? *manager : nullptr;
}

input::InputRawChange Raw(int which, int id, float value)
{
    input::InputRawChange change{};
    change.Input.InputId = (InputRawType)id;
    change.Input.DeviceId = (input::InputDeviceId)(FirstController + which);
    change.Value = { value, value, value != 0 ? InputState::Pressed : InputState::Released };
    return change;
}

}

bool InstallPad()
{
    if (!StickChangedTarget || !InjectInputTarget) return false;
    if (!AttachHook(InjectInputTarget, (void*)&InjectInput, (void**)&OriginalInject)
        || !AttachHook(StickChangedTarget, (void*)&StickChanged, (void**)&OriginalStick)) {
        ERR("Controllers cannot be read: %s", HookError().c_str());
        return false;
    }
    return true;
}

void UpdatePad()
{
    auto manager = Manager();
    if (!manager || !OriginalInject) return;
    // A lone tap of a chord button, given back to the game: a press now, the release some frames later.
    while (auto replay = pad::GetInput().TakeReplay()) {
        auto change = Raw(replay->Which, FirstButton + replay->Button, replay->Pressed ? 1.0f : 0.0f);
        OriginalInject(manager, &change, false);
    }
    // Where the left stick is, once a chord button let go of it. The game asks Apple's framework again anyway.
    if (auto stick = pad::GetInput().TakeStick(); stick && (stick->X != 0 || stick->Y != 0))
        for (auto const& change : LastDirection)
            if (change.Value.Value2 != 0) OriginalInject(manager, &change, false);
}

void PadDisconnected()
{
    pad::GetInput().Disconnect();
    memset(LastAxis, 0, sizeof(LastAxis));
    for (auto& change : LastDirection) change.Value = { 0, 0, InputState::Released };
}

// For tests without a controller: the game is told of one, and what it would report comes from the console.
void SimulatePad(std::string const& words)
{
    auto manager = Manager();
    char what[16]{};
    int number = 0, value = 0;
    if (!manager || sscanf(words.c_str(), "%15s %d %d", what, &number, &value) < 1) return;
    std::string const kind = what;
    if (kind == "connect" && RegisterDeviceTarget) {
        input::InputDevice device{ .InputPlayerIndex = 0, .field_8 = -1, .ControllerMapping = 1, .DeviceId = FirstController, .field_14 = { 1, 1, 1, 1 } };
        ((void (*)(input::InputManager*, input::InputDevice const*))RegisterDeviceTarget)(manager, &device);
    } else if (kind == "disconnect" && UnregisterDeviceTarget) {
        ((void (*)(input::InputManager*, int))UnregisterDeviceTarget)(manager, FirstController);
        PadDisconnected();
    } else if (kind == "button") {
        auto change = Raw(0, FirstButton + number, value ? 1.0f : 0.0f);
        InjectInput(manager, &change, false);
    } else if (kind == "axis" && number >= 4 && number < 6) {
        auto change = Raw(0, 147 + number, value / 32767.0f); // lefttrigger, righttrigger
        InjectInput(manager, &change, false);
    } else if (kind == "axis" && number >= 0) {
        // SDL's axis and its value from -32767 to 32767; the game has a number for each direction
        constexpr int Negative[] = { 140, 143, 146, 150 }, Positive[] = { 142, 141, 149, 148 };
        for (auto id : { Negative[number], Positive[number] }) {
            auto change = Raw(0, id, id == (value < 0 ? Negative[number] : Positive[number]) ? std::abs(value) / 32767.0f : 0.0f);
            InjectInput(manager, &change, false);
        }
    }
}

}
