#if defined(__APPLE__)
#include <macos/Pad.h>
#endif
#include <Extender/ScriptExtender.h>
#include <GameDefinitions/Input.h>
#include <GameDefinitions/Resources.h>
#include <GameDefinitions/UI.h>
#include <Extender/Client/GraphInput.h>
#include <Extender/Client/BindingSave.h>

/// <lua_module>Input</lua_module>
BEGIN_NS(ecl::lua::input)

void InjectKeyEvent(Uint32 type, Uint8 state, SDLScanCode key, std::optional<SDLKeyModifier> modifiers)
{
    SDL_Event evt;
    memset(&evt, 0, sizeof(evt));

    evt.type = type;
    evt.key.timestamp = SDL_GetTicks();
    evt.key.windowID = 0;
    evt.key.state = state;
    evt.key.repeat = 0;
    evt.key.keysym.scancode = (SDL_Scancode)key;
    evt.key.keysym.sym = SDL_SCANCODE_TO_KEYCODE((SDL_Scancode)key);
    evt.key.keysym.mod = modifiers ? (Uint16)*modifiers : 0;

    gExtender->GetClient().GetSDL().InjectEvent(evt);
}

void InjectKeyPress(SDLScanCode key, std::optional<SDLKeyModifier> modifiers)
{
    InjectKeyEvent(SDL_KEYDOWN, SDL_PRESSED, key, modifiers);
    InjectKeyEvent(SDL_KEYUP, SDL_RELEASED, key, modifiers);
}

void InjectKeyDown(SDLScanCode key, std::optional<SDLKeyModifier> modifiers)
{
    InjectKeyEvent(SDL_KEYDOWN, SDL_PRESSED, key, modifiers);
}

void InjectKeyUp(SDLScanCode key, std::optional<SDLKeyModifier> modifiers)
{
    InjectKeyEvent(SDL_KEYUP, SDL_RELEASED, key, modifiers);
}

// A raw input change through the game's own injection queue (InputManager.InputInjects): the
// game processes it as the device input itself, binding it to events such as Action1 for the
// left mouse button (raw "left2"). Device: 0 keyboard, 1 mouse (EInputDeviceId).
bool InjectRawInput(InputRawType input, bool pressed, std::optional<int> device)
{
    auto manager = *GetStaticSymbols().ls__gInputManager;
    if (!manager) return false;
    bg3se::input::InjectInputData inject{};
    inject.Input.InputId = input;
    inject.Input.DeviceId = (bg3se::input::InputDeviceId)device.value_or((int)bg3se::input::EInputDeviceId::Mouse);
    inject.Value.Value = pressed ? 1.0f : 0.0f;
    inject.Value.Value2 = 0.0f;
    inject.Value.State = pressed ? InputState::Pressed : InputState::Released;
    inject.InjectRawInput = true;
    inject.Debug = false;
    manager->InputInjects.push_back(inject);
    return true;
}

// The game's dispatch of fired input events (ls::InputManager): its raw input handler calls it
// once a key's binding has matched, with a range of FireEventDescs, and gets back which listener
// took the event.
struct InputDispatchRange
{
    bg3se::input::FireEventDesc* Begin;
    bg3se::input::FireEventDesc* End;
};

struct InputDispatchResult
{
    bg3se::input::FireEventDesc Fired;
    bool Handled;
    void* Listener;
};

static_assert(sizeof(bg3se::input::FireEventDesc) == 0x38);
static_assert(offsetof(InputDispatchResult, Handled) == 0x38 && offsetof(InputDispatchResult, Listener) == 0x40);

using InputDispatchProc = InputDispatchResult* (bg3se::input::InputManager* self, InputDispatchResult* result,
    InputDispatchRange* range, bool debug);

// A local player's list of bindings of an event (InputScheme.InputBindings), one per slot, or none
// when the event has no list for that player.
bg3se::LegacyArray<bg3se::input::InputBinding>* PlayerEventBindings(bg3se::input::InputManager* manager,
    int eventId, uint8_t playerIndex)
{
    // Walked rather than looked up: a lookup divides by the bucket count, an empty table has none.
    auto& byEvent = manager->InputScheme.InputBindings[playerIndex];
    for (auto it = byEvent.begin(); it != byEvent.end(); ++it) {
        if (it.Key() == (bg3se::input::InputEventId)eventId) return &it.Value();
    }
    return nullptr;
}

// The raw input a local player's binding of an event has on a device (InputScheme.InputBindings):
// the same device first, then the other of keyboard and mouse, which share one player; a binding
// without modifiers before one with them. None when the event has no binding there.
std::optional<InputRawType> BoundInput(bg3se::input::InputManager* manager, int eventId, uint8_t playerIndex,
    bg3se::input::InputDeviceId deviceId)
{
    auto bindings = PlayerEventBindings(manager, eventId, playerIndex);
    if (!bindings) return {};
    auto keyboardOrMouse = [](bg3se::input::InputDeviceId id) {
        return id == (bg3se::input::InputDeviceId)bg3se::input::EInputDeviceId::Key
            || id == (bg3se::input::InputDeviceId)bg3se::input::EInputDeviceId::Mouse;
    };
    std::optional<InputRawType> best;
    int bestRank = 0;
    for (auto const& binding : *bindings) {
        // A slot the table keeps free is -1 on -1.
        if (binding.InputId == (InputRawType)0xffff) continue;
        // A misread table once gave 260; the raw inputs end at NumRawInputs.
        if ((unsigned)binding.InputId >= bg3se::input::NumRawInputs) continue;
        int rank = 0;
        if (binding.DeviceId == deviceId) rank = 4;
        else if (keyboardOrMouse(binding.DeviceId) && keyboardOrMouse(deviceId)) rank = 2;
        if (rank == 0) continue;
        if ((uint32_t)binding.Modifiers == 0) rank += 1;
        if (rank > bestRank) { bestRank = rank; best = binding.InputId; }
    }
    return best;
}

// A listener named by where its class's vtable lies in the game's executable ("exe+0x4a1b2c8"),
// the same in every run of one game build, so the listener that took a click can be compared
// across sessions; "nobody" when there is none.
STDString ListenerName(void const* listener)
{
    if (!listener) return "nobody";
    auto vtable = *static_cast<uintptr_t const*>(listener);
    auto exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    char name[32];
    snprintf(name, sizeof(name), "exe+0x%llx", (unsigned long long)(vtable - exe));
    return name;
}

// One event through the game's dispatch of fired input events, built as the raw input handler
// builds it, and, as that handler does after it, the listener that took a press holds the event
// (the event's slot for the player), so the release reaches it.
InputDispatchResult Dispatch(bg3se::input::InputManager* manager, InputDispatchProc* dispatch,
    bg3se::input::InputEventDesc* desc, uint8_t playerIndex, bg3se::input::InputDeviceId deviceId,
    InputType type, bg3se::input::InputValue oldValue, bg3se::input::InputValue newValue, InputRawType inputId)
{
    bg3se::input::FireEventDesc fire{};
    fire.EventDesc = desc;
    fire.PlayerIndex = playerIndex;
    fire.Event.EventId = desc->EventID;
    fire.Event.DeviceId = deviceId;
    fire.Event.InputPlayerIndex = playerIndex;
    fire.Event.Type = type;
    fire.Event.OldValue = oldValue;
    fire.Event.NewValue = newValue;
    fire.Event.WasPreferred = false;
    fire.DeviceId = deviceId;
    fire.InputId = inputId;

    InputDispatchRange range{ &fire, &fire + 1 };
    InputDispatchResult result{};
    {
        bg3se::graph::InterfaceUnlocked unlocked;
        dispatch(manager, &result, &range, false);
    }
    if (result.Handled && result.Listener && result.Fired.EventDesc
        && (result.Fired.Event.NewValue.State == InputState::Pressed
            || (result.Fired.Event.Type == InputType::ValueChange && result.Fired.Event.NewValue.Value2 > 0.0f))) {
        result.Fired.EventDesc->EventListeners[result.Fired.PlayerIndex] = result.Listener;
    }
    return result;
}

// Fires an input event by its InputDefinitions name ("ContextMenu") for a local player, as the
// game does once a key bound to it is pressed or released. No raw input is made: an injected key
// or click is dropped while its device belongs to no player (after the pad, the keyboard and
// mouse do not), before any binding is looked at. device says where the event came from, which
// decides the mode that accepts it: the mouse (1, the default) on the keyboard.
// Returns whether it was dispatched, and what was found on the way: "no dispatch" (the mapping
// failed), "no event" (no such name, with the menu events there are), or the event's id, Type and
// Flags and whether a listener held it. Whether a listener acted shows only in what the game does:
// the dispatch result's flag read false while ContextMenu opened its menu (2026-12-04). So the
// detail also says what the dispatch answered and which listener it names (ListenerName), and the
// player's device as the input manager keeps it (PlayerDevices, PlayerDeviceIDs) with
// ControllerAllowKeyboardMouseInput: a keyboard or mouse event in controller mode is dropped
// unless that is set. Every left click of one session went unanswered while the game's preview
// said yes, and the detail had no way to tell where they went (2026-12-10).
UserReturn FireInputEvent(lua_State* L, FixedString name, bool pressed, std::optional<int> player, std::optional<int> device)
{
    if (!bg3se::graph::InClientUpdate) {
        luaL_error(L, "Ext.Input.FireInputEvent requires the client update callback");
    }

    auto manager = *GetStaticSymbols().ls__gInputManager;
    auto dispatch = (InputDispatchProc*)GetStaticSymbols().ls__InputManager__DispatchEvent;
    if (!manager || !dispatch) {
        lua::push(L, false);
        lua::push(L, "no dispatch");
        return 2;
    }

    bg3se::input::InputEventDesc* desc{ nullptr };
    for (auto it = manager->InputDefinitions.begin(); it != manager->InputDefinitions.end(); ++it) {
        auto const& eventName = it.Value().EventName;
        if (std::string_view(eventName.data(), eventName.size()) == name.GetStringView()) {
            desc = &it.Value();
            break;
        }
    }
    if (!desc) {
        // The names the game has that a menu action could go by, so a wrong name says the right one.
        STDString menuEvents{ "no event; menu events:" };
        for (auto it = manager->InputDefinitions.begin(); it != manager->InputDefinitions.end(); ++it) {
            std::string_view eventName(it.Value().EventName.data(), it.Value().EventName.size());
            if (eventName.find("Menu") != std::string_view::npos) {
                menuEvents += " ";
                menuEvents += STDString(eventName);
            }
        }
        lua::push(L, false);
        lua::push(L, menuEvents);
        return 2;
    }

    if (player.value_or(0) < 0 || player.value_or(0) >= (int)bg3se::input::NumPlayers) {
        luaL_error(L, "Ext.Input.FireInputEvent: no local player %d", player.value_or(0));
    }
    auto playerIndex = (uint8_t)player.value_or(0);
    auto deviceId = (bg3se::input::InputDeviceId)device.value_or((int)bg3se::input::EInputDeviceId::Mouse);
    bg3se::input::InputValue on{ 1.0f, 0.0f, InputState::Pressed };
    bg3se::input::InputValue off{ 0.0f, 0.0f, InputState::Released };
    // The raw input is the one the player's own binding of this event has on that device (Action1:
    // the left mouse button, ContextMenu: the right one), as the raw handler passes the input it
    // matched. A binding without modifiers is preferred; with none found the old default stays.
    auto boundInput = BoundInput(manager, desc->EventID, playerIndex, deviceId);
    auto inputId = boundInput ? *boundInput
        : (deviceId == (bg3se::input::InputDeviceId)bg3se::input::EInputDeviceId::Mouse
            ? InputRawType::right2 : InputRawType::enter);

    auto holder = desc->EventListeners[playerIndex];
    bool held = holder != nullptr;
    auto holderName = ListenerName(holder);
    auto result = Dispatch(manager, dispatch, desc, playerIndex, deviceId,
        pressed ? InputType::Press : InputType::Release, pressed ? off : on, pressed ? on : off, inputId);
    char detail[384];
    snprintf(detail, sizeof(detail),
        "id=%d type=0x%x flags=0x%x held=%s%s input=%d%s handled=%s by=%s device=%d/%d kbm-in-pad=%s",
        desc->EventID, (unsigned)desc->Type, desc->Flags, held ? "yes by " : "no", held ? holderName.c_str() : "",
        (int)inputId, boundInput ? "" : " (default)", result.Handled ? "yes" : "no",
        ListenerName(result.Listener).c_str(), manager->PlayerDevices[playerIndex],
        (int)manager->PlayerDeviceIDs[playerIndex], manager->ControllerAllowKeyboardMouseInput ? "yes" : "no");
    lua::push(L, true);
    lua::push(L, detail);
    return 2;
}

// The event the game's interface takes as the mouse having moved: NoesisUIManager's input handler
// (0x1420c3660 in Patch 8 HF10) answers UIMouseMove (event 0x4e then) from the mouse by passing the
// game's pointer position to the Noesis view's MouseMove, which finds the element under it, and by
// working out again whether the pointer is over the interface (MouseOverUI). Nothing else refreshes
// either. It is found by name, as the game registers it, so a patch that renumbers the events
// cannot turn the motion into some other action.
constexpr std::string_view UIMouseMotionEvent = "UIMouseMove";

#if defined(__APPLE__)
// What the player's keyboard prints on the key with this SDL scancode, by its layout; empty for a key without a sign.
STDString GetKeyLabel(int scancode) { return STDString(macos::KeyLabel(scancode).c_str()); }
#endif

// Rests the game's pointer at x, y (window pixels) and tells the game it moved, by its own mouse
// motion event, so the interface finds what is under it as after a real move. The OS pointer is
// not moved, and no SDL event is made. A keyboard player's pointer rests where it was last left,
// and the game sends every click there first: one session's clicks all went to the action bar's
// background under it and did nothing (2026-12-10). Returns whether it moved, and what the game
// was told: the motion event's name and id and what the dispatch answered, or why not ("no
// cursor": the ls::gCursor mapping failed; "no dispatch"; "no motion event").
UserReturn RestCursor(lua_State* L, float x, float y)
{
    if (!bg3se::graph::InClientUpdate) {
        luaL_error(L, "Ext.Input.RestCursor requires the client update callback");
    }
#if defined(__APPLE__)
    // The game's cursor is another class there, without the pointer's place: that comes with every movement its window
    // reports. So the window reports one, and the interface works out by itself what lies under it.
    auto resourceRef = GetStaticSymbols().ls__gGlobalResourceManager;
    if (!resourceRef || !*resourceRef || !(*resourceRef)->UI) {
        lua::push(L, false);
        lua::push(L, "no UI manager");
        return 2;
    }
    auto const& ui = (*resourceRef)->UI->NoesisUIManager;
    macos::MovePointer(x, y, (float)ui.ScreenWidth, (float)ui.ScreenHeight);
    lua::push(L, true);
    lua::push(L, "mouseMoved");
    return 2;
#else
    auto cursorRef = GetStaticSymbols().ls__gCursor;
    auto cursor = cursorRef ? *cursorRef : nullptr;
    if (!cursor) {
        lua::push(L, false);
        lua::push(L, "no cursor");
        return 2;
    }
    auto manager = *GetStaticSymbols().ls__gInputManager;
    auto dispatch = (InputDispatchProc*)GetStaticSymbols().ls__InputManager__DispatchEvent;
    if (!manager || !dispatch) {
        lua::push(L, false);
        lua::push(L, "no dispatch");
        return 2;
    }
    bg3se::input::InputEventDesc* desc{ nullptr };
    for (auto it = manager->InputDefinitions.begin(); it != manager->InputDefinitions.end(); ++it) {
        auto const& eventName = it.Value().EventName;
        if (std::string_view(eventName.data(), eventName.size()) == UIMouseMotionEvent) {
            desc = &it.Value();
            break;
        }
    }
    if (!desc) {
        lua::push(L, false);
        lua::push(L, "no motion event");
        return 2;
    }

    cursor->Position = glm::vec2(x, y);
    bg3se::input::InputValue still{ 0.0f, 0.0f, InputState::Released };
    auto mouse = (bg3se::input::InputDeviceId)bg3se::input::EInputDeviceId::Mouse;
    auto result = Dispatch(manager, dispatch, desc, 0, mouse, InputType::ValueChange, still, still, InputRawType::motion);
    // The motion works MouseOverUI out again only when the pointer lands on an element; over the
    // world the old answer would stand. The UI manager's frame update works it out again when
    // Flags2 bit 2 is set, as its mouse button handler (0x1420c2af0) sets it, so it is set here too.
    auto resources = GetStaticSymbols().ls__gGlobalResourceManager;
    if (resources && *resources && (*resources)->UI) (*resources)->UI->NoesisUIManager.Flags2 |= 2;
    char detail[192];
    snprintf(detail, sizeof(detail), "%.*s id=%d type=0x%x handled=%s by=%s",
        (int)desc->EventName.size(), desc->EventName.data(), desc->EventID, (unsigned)desc->Type,
        result.Handled ? "yes" : "no", ListenerName(result.Listener).c_str());
    lua::push(L, true);
    lua::push(L, detail);
    return 2;
#endif
}

bg3se::input::InputManager* GetInputManager()
{
    return *GetStaticSymbols().ls__gInputManager;
}

// The game's own calls on its binding table (ls::InputScheme, InputManager+0xF8), as its loader of
// a binding file makes them (BinaryMappings.xml, ls::InputScheme::LoadBindings; Patch 8 HF10).
// The parser reads a binding text as the files have it ("ctrl+key:m": alt, ctrl, shift and gui
// joined by +, then key, mouse, c or touchbar and the raw input's name) into the six bytes of an
// InputBinding, the raw input -1 when it does not know the text, and touches nothing past them.
// The setter puts a binding into one slot of an event's list for a player, or after the last
// (slot -1), takes the slot's old binding out of the table the raw input handler matches keys
// against (RawToBinding) and puts the new one in, so the next key press already finds it. It
// indexes that table by the new raw input unchecked: every binding is checked before it is given.
// The clearer empties one slot and takes it out of that table too. The Controls menu's Apply and
// Clear (0x141b70c90, 0x141b70d90) make the same calls with isDefault false, as these do.
// Neither writes a file. Both mark the event as the player's own (InputScheme field_D8, through
// 0x144121e00), and the game writes exactly the marked events, with what their lists hold then,
// to inputconfig_pN.json (0x14411fd90, its only writer). It does so from the Controls page's save
// (0x141b71110), which the Options menu calls as it closes when a binding was changed in the menu
// (0x1415dff50, the page's flag +0x40), for all four players. A change made here does not set
// that flag, but a later change of the player's in the menu does, and the save would then write
// what this added beside it. So a change made here leaves the marks as they were, and the save
// is wrapped (OnSaveBindings): what this added is taken out while the game writes the file.
using InputBindingParseProc = bg3se::input::InputBinding* (bg3se::input::InputBinding* out, char const* text);
// The setter keeps a slot it found in the stack slot after its six arguments (0x14411e982 writes
// -1 to rsp+0xb0, 0x14411ea85 a word): the game's callers leave room there, and a caller that
// passes six crashed when that slot held its own return address (the off switch, 2026-12-21:
// AddBinding wrote through a pointer with its low half -1). The seventh, scratch, keeps it ours.
using InputBindingSetProc = void (bg3se::input::InputScheme* self, int8_t playerIndex,
    bg3se::input::InputEventId const* eventId, int32_t slot, bg3se::input::InputBinding const* binding, bool isDefault,
    uint64_t scratch);
using InputBindingClearProc = bool (bg3se::input::InputScheme* self, int8_t playerIndex,
    bg3se::input::InputEventId const* eventId, int64_t slot);

// The setter and clearer read the scheme at these places (0x14411e850: RawToBinding +0x40 by raw
// input * 0x18, entries of 0x10; the player's list map +0x48 + player * 0x10); the Controls menu
// keeps the key it waits for in CurrentRemap (+0x3A8 of the manager, -1 when it waits for none).
#if defined(__APPLE__)
// ecl::KeybindingOptionsManager::ApplyBinding; the locks in front are smaller there.
static_assert(offsetof(bg3se::input::InputManager, InputScheme) == 0xD0);
static_assert(offsetof(bg3se::input::InputManager, CurrentRemap) == 0x378);
#else
static_assert(offsetof(bg3se::input::InputManager, InputScheme) == 0xF8);
static_assert(offsetof(bg3se::input::InputManager, CurrentRemap) == 0x3A0);
#endif
static_assert(offsetof(bg3se::input::InputScheme, RawToBinding) == 0x40);
static_assert(offsetof(bg3se::input::InputScheme, InputBindings) == 0x48);
static_assert(sizeof(bg3se::input::RawBindingDataMapping) == 0x18);
static_assert(sizeof(bg3se::input::InputBindingDesc) == 0x10 && offsetof(bg3se::input::InputBindingDesc, Binding) == 4);
static_assert(offsetof(bg3se::input::PendingInputRemap, Binding) == 8);

// Slots an event's list may reach through AddBinding. The game's own lists have up to three
// (CameraForward: W, Up and the left stick); a caller that adds without removing stops here.
constexpr uint32_t MaxBindingSlots = 16;
// The longest binding text read; the game's own are under 32 ("ctrl+shift+key:rightbracket").
constexpr size_t MaxBindingText = 63;

// The events a player changed, one map per player (InputScheme field_D8): the event's id and a
// byte the file's writer reads, in nodes of 0x10 from the game's allocator, bucket eventId %
// HashSize (the marker 0x144121e00; 37 buckets from the constructor 0x14411e6f0; freed by the
// game's free, 0x1441705c0, which takes the small blocks back to their pool).
struct BindingMark
{
    BindingMark* Next;
    uint32_t EventId;
    uint8_t Value;
};
static_assert(offsetof(BindingMark, EventId) == 8 && offsetof(BindingMark, Value) == 0xC && sizeof(BindingMark) == 0x10);

struct BindingMarks
{
    BindingMark** Table;
    uint32_t HashSize;
    uint32_t Count;
};
static_assert(sizeof(BindingMarks) == 0x10);
static_assert(offsetof(bg3se::input::InputScheme, field_D8) == 0xD8
    && sizeof(decltype(bg3se::input::InputScheme::field_D8)::value_type) == sizeof(BindingMarks));

BindingMarks& PlayerMarks(bg3se::input::InputScheme& scheme, uint8_t playerIndex)
{
    return *reinterpret_cast<BindingMarks*>(&scheme.field_D8[playerIndex]);
}

struct BindingMarkState
{
    bool Present{ false };
    uint8_t Value{ 0 };
};

BindingMarkState ReadMark(BindingMarks const& marks, uint32_t eventId)
{
    if (!marks.Table || !marks.HashSize) return {};
    for (auto node = marks.Table[eventId % marks.HashSize]; node; node = node->Next) {
        if (node->EventId == eventId) return { true, node->Value };
    }
    return {};
}

// Puts an event's mark back as it was before a call of the setter or clearer: its byte, or no
// mark at all, so the event is not written for a change the player did not make.
void RestoreMark(BindingMarks& marks, uint32_t eventId, BindingMarkState before)
{
    if (!marks.Table || !marks.HashSize) return;
    auto link = &marks.Table[eventId % marks.HashSize];
    while (*link && (*link)->EventId != eventId) link = &(*link)->Next;
    auto node = *link;
    if (!node) return;
    if (before.Present) {
        node->Value = before.Value;
        return;
    }
    *link = node->Next;
    if (marks.Count > 0) marks.Count--;
    GameFree(node);
}

// The setter and clearer as the Controls menu calls them, leaving the player's marks unchanged.
void SetBindingUnmarked(InputBindingSetProc* set, bg3se::input::InputScheme& scheme, uint8_t playerIndex,
    int32_t eventId, int32_t slot, bg3se::input::InputBinding const& binding)
{
    auto& marks = PlayerMarks(scheme, playerIndex);
    auto before = ReadMark(marks, (uint32_t)eventId);
    auto id = (bg3se::input::InputEventId)eventId;
    set(&scheme, (int8_t)playerIndex, &id, slot, &binding, false, 0);
    RestoreMark(marks, (uint32_t)eventId, before);
}

bool ClearBindingUnmarked(InputBindingClearProc* clear, bg3se::input::InputScheme& scheme, uint8_t playerIndex,
    int32_t eventId, int64_t slot)
{
    auto& marks = PlayerMarks(scheme, playerIndex);
    auto before = ReadMark(marks, (uint32_t)eventId);
    auto id = (bg3se::input::InputEventId)eventId;
    auto cleared = clear(&scheme, (int8_t)playerIndex, &id, slot);
    RestoreMark(marks, (uint32_t)eventId, before);
    return cleared;
}

// The bindings AddBinding gave in this run of the game. Only these can RemoveBinding take away,
// and the file's writer never sees them. Kept as plain values: the lists move as they grow.
struct LiveBinding
{
    uint8_t PlayerIndex;
    int32_t EventId;
    bg3se::input::InputBinding Binding;
};

std::vector<LiveBinding>& LiveBindings()
{
    static std::vector<LiveBinding> live;
    return live;
}

// AddBinding and RemoveBinding run in the client update, the file's writer where the Options
// menu closes; the list is shared between them. The update waits for it 150 ms at most.
std::timed_mutex& LiveBindingsLock()
{
    static std::timed_mutex lock;
    return lock;
}

constexpr auto LiveBindingsWait = std::chrono::milliseconds(150);

bool IsLive(LiveBinding const& live, uint8_t playerIndex, int32_t eventId, bg3se::input::InputBinding const& binding)
{
    return live.PlayerIndex == playerIndex && live.EventId == eventId && live.Binding.InputId == binding.InputId
        && live.Binding.DeviceId == binding.DeviceId && live.Binding.Modifiers == binding.Modifiers;
}

bg3se::input::InputEventDesc* FindInputEvent(bg3se::input::InputManager* manager, std::string_view name)
{
    for (auto it = manager->InputDefinitions.begin(); it != manager->InputDefinitions.end(); ++it) {
        auto const& eventName = it.Value().EventName;
        if (std::string_view(eventName.data(), eventName.size()) == name) return &it.Value();
    }
    return nullptr;
}

std::string_view InputEventName(bg3se::input::InputManager* manager, int eventId)
{
    for (auto it = manager->InputDefinitions.begin(); it != manager->InputDefinitions.end(); ++it) {
        if (it.Value().EventID == eventId) {
            return std::string_view(it.Value().EventName.data(), it.Value().EventName.size());
        }
    }
    return {};
}

bool IsControllerDevice(bg3se::input::InputDeviceId id)
{
    return (int16_t)id >= (int16_t)bg3se::input::EInputDeviceId::Controller1
        && (int16_t)id <= (int16_t)bg3se::input::EInputDeviceId::Controller8;
}

bool IsEmptyBinding(bg3se::input::InputBinding const& binding)
{
    return binding.InputId == (InputRawType)0xffff && binding.DeviceId == (bg3se::input::InputDeviceId)0xffff;
}

// One binding as the binding files write it ("ctrl+key:m"); empty for a free slot. A controller
// binding is "c:", as the files have it, whichever pad it was given to.
STDString BindingText(bg3se::input::InputBinding const& binding)
{
    if (IsEmptyBinding(binding)) return {};
    STDString text;
    auto mods = (uint8_t)binding.Modifiers;
    if (mods & (uint8_t)InputModifier::Alt) text += "alt+";
    if (mods & (uint8_t)InputModifier::Ctrl) text += "ctrl+";
    if (mods & (uint8_t)InputModifier::Shift) text += "shift+";
    if (mods & (uint8_t)InputModifier::Gui) text += "gui+";
    auto device = (int16_t)binding.DeviceId;
    char number[16];
    if (device == (int16_t)bg3se::input::EInputDeviceId::Key) text += "key:";
    else if (device == (int16_t)bg3se::input::EInputDeviceId::Mouse) text += "mouse:";
    else if (device == (int16_t)bg3se::input::EInputDeviceId::Touchbar) text += "touchbar:";
    else if (device == (int16_t)bg3se::input::EInputDeviceId::C || IsControllerDevice(binding.DeviceId)) text += "c:";
    else { snprintf(number, sizeof(number), "device%d:", device); text += number; }
    auto name = (unsigned)binding.InputId < bg3se::input::NumRawInputs ? EnumInfo<InputRawType>::Find(binding.InputId) : FixedString{};
    if (name) text += name.GetString();
    else { snprintf(number, sizeof(number), "raw%u", (unsigned)binding.InputId); text += number; }
    return text;
}

// Whether a slot holds the binding a text was read into. The parser gives a controller binding
// device C (-2), which the setter replaces with the player's pad (3 to 10).
bool SameBinding(bg3se::input::InputBinding const& slot, bg3se::input::InputBinding const& wanted)
{
    if (slot.InputId != wanted.InputId || slot.Modifiers != wanted.Modifiers) return false;
    if (slot.DeviceId == wanted.DeviceId) return true;
    return wanted.DeviceId == (bg3se::input::InputDeviceId)bg3se::input::EInputDeviceId::C
        && IsControllerDevice(slot.DeviceId);
}

// What AddBinding and RemoveBinding both need, found and checked before the game is called.
struct BindingChange
{
    bg3se::input::InputManager* Manager{ nullptr };
    bg3se::input::InputEventDesc* Event{ nullptr };
    uint8_t PlayerIndex{ 0 };
    bg3se::input::InputBinding Binding{};
    InputBindingSetProc* Set{ nullptr };
    InputBindingClearProc* Clear{ nullptr };
};

// Why a binding of an event cannot be changed now, or empty when it can (change filled in).
STDString PrepareBindingChange(BindingChange& change, FixedString const& eventName, char const* text,
    std::optional<int> player)
{
    auto manager = *GetStaticSymbols().ls__gInputManager;
    if (!manager) return "no input manager";
    auto parse = (InputBindingParseProc*)GetStaticSymbols().ls__InputScheme__ParseBinding;
    change.Set = (InputBindingSetProc*)GetStaticSymbols().ls__InputScheme__SetBinding;
    change.Clear = (InputBindingClearProc*)GetStaticSymbols().ls__InputScheme__ClearBinding;
    if (!parse || !change.Set || !change.Clear) return "no binding calls (mapping ls::InputScheme::LoadBindings failed)";
    if (!manager->InputScheme.RawToBinding) return "no binding table";
    if (!IsEmptyBinding(manager->CurrentRemap.Binding)) return "the Controls menu is waiting for a key";
    if (player.value_or(0) < 0 || player.value_or(0) >= (int)bg3se::input::NumPlayers) {
        char reason[48];
        snprintf(reason, sizeof(reason), "no local player %d", player.value_or(0));
        return reason;
    }
    change.Manager = manager;
    change.PlayerIndex = (uint8_t)player.value_or(0);
    change.Event = FindInputEvent(manager, eventName.GetStringView());
    if (!change.Event) return STDString("no event ") + eventName.GetString();

    if (!text || !*text) return "no binding text";
    auto length = strnlen(text, MaxBindingText + 1);
    if (length > MaxBindingText) return "binding text longer than 63";
    // Six bytes are what the parser writes; the game's own caller gives it a stack slot with room
    // after it (0x14411fb65: rsp+0x44 of a 0x200 frame), and so is this.
    struct { bg3se::input::InputBinding Binding; uint8_t Spare[10]; } parsed{};
    parsed.Binding.InputId = (InputRawType)0xffff;
    parsed.Binding.DeviceId = (bg3se::input::InputDeviceId)0xffff;
    parse(&parsed.Binding, text);
    auto const& binding = parsed.Binding;
    char reason[112];
    if (binding.InputId == (InputRawType)0xffff) {
        snprintf(reason, sizeof(reason), "the game cannot read the binding \"%s\"", text);
        return reason;
    }
    if ((unsigned)binding.InputId >= bg3se::input::NumRawInputs) {
        snprintf(reason, sizeof(reason), "raw input %u of \"%s\" is past the last (%u)", (unsigned)binding.InputId,
            text, bg3se::input::NumRawInputs - 1);
        return reason;
    }
    auto device = (int16_t)binding.DeviceId;
    if (device != (int16_t)bg3se::input::EInputDeviceId::Key && device != (int16_t)bg3se::input::EInputDeviceId::Mouse
        && device != (int16_t)bg3se::input::EInputDeviceId::C && device != (int16_t)bg3se::input::EInputDeviceId::Touchbar) {
        snprintf(reason, sizeof(reason), "device %d of \"%s\" is none the parser gives", device, text);
        return reason;
    }
    if (((uint8_t)binding.Modifiers & ~0x0f) != 0) {
        snprintf(reason, sizeof(reason), "modifiers 0x%x of \"%s\" are none the parser gives", (unsigned)binding.Modifiers, text);
        return reason;
    }
    change.Binding = binding;
    change.Binding.field_9 = 0;
    return {};
}

// The other events the same key with the same modifiers fires, as the raw input handler finds
// them (RawToBinding), for the detail: " also fires: Jump ToggleSneak", or empty.
STDString SharedWith(bg3se::input::InputManager* manager, bg3se::input::InputBinding const& binding, int eventId)
{
    STDString shared;
    auto const& entries = (*manager->InputScheme.RawToBinding)[(unsigned)binding.InputId].Bindings;
    for (auto const& entry : entries) {
        if (entry.InputIndex == eventId || entry.Binding.Modifiers != binding.Modifiers) continue;
        if (shared.empty()) shared = " also fires:";
        auto name = InputEventName(manager, entry.InputIndex);
        if (name.empty()) {
            char number[16];
            snprintf(number, sizeof(number), " event%d", entry.InputIndex);
            shared += number;
        } else {
            shared += " ";
            shared += STDString(name);
        }
    }
    return shared;
}

// The bindings a local player has for an input event, by its InputDefinitions name
// ("ToggleSneak"), one text per slot in the game's order, as the binding files write them
// ("ctrl+key:c", "c:dpad_down"), "" for a free slot. The keyboard and the pads share one list.
// Returns the list, or nil and why not: "no input manager", "no local player", "no event X";
// an event the player has no list for gives an empty one.
UserReturn GetBindings(lua_State* L, FixedString event, std::optional<int> player)
{
    auto manager = *GetStaticSymbols().ls__gInputManager;
    STDString reason;
    bg3se::input::InputEventDesc* desc{ nullptr };
    if (!manager) reason = "no input manager";
    else if (player.value_or(0) < 0 || player.value_or(0) >= (int)bg3se::input::NumPlayers) reason = "no local player";
    else if (!(desc = FindInputEvent(manager, event.GetStringView()))) reason = STDString("no event ") + event.GetString();
    if (!reason.empty()) {
        lua::push(L, nullptr);
        lua::push(L, reason);
        return 2;
    }
    auto bindings = PlayerEventBindings(manager, desc->EventID, (uint8_t)player.value_or(0));
    lua_createtable(L, bindings ? (int)bindings->size() : 0, 0);
    if (bindings) {
        int index = 0;
        for (auto const& binding : *bindings) {
            lua::push(L, BindingText(binding));
            lua_rawseti(L, -2, ++index);
        }
    }
    return 1;
}

// Gives an input event of a local player one more binding, live, through the game's own setter,
// as the Controls menu's Apply does: binding is a text as the binding files have it
// ("key:c", "ctrl+key:m"); player 0 when left out. The binding goes into the event's first free
// slot, or after the last. It lasts until RemoveBinding takes it or the game quits: the game's
// file is not written, now or when the player later saves the Controls page (see
// InputBindingSetProc above). Returns true and a detail: "slot=N"; "already at slot N, the
// player's own" (nothing changed, and RemoveBinding will not take it); "already at slot N, added
// here"; each with " also fires: X Y" when the same key with the same modifiers fires other events
// too. Or false and why not: "no input manager"; "no binding calls (...)" (the mapping failed);
// "no binding table"; "the Controls menu is waiting for a key"; "no local player N"; "no event
// X"; "no binding text"; "binding text longer than 63"; "the game cannot read the binding ...";
// "raw input N ... is past the last"; "device N ..." or "modifiers ..." the parser never gives;
// "X has N slots already" (16); "the game is writing its binding file" (busy past 150 ms); "the
// binding file's writer is not mapped" (nothing would keep this out of the player's file); "the
// game did not keep it" (not in the list afterwards).
UserReturn AddBinding(lua_State* L, FixedString event, char const* binding, std::optional<int> player)
{
    if (!bg3se::graph::InClientUpdate) {
        luaL_error(L, "Ext.Input.AddBinding requires the client update callback");
    }
    BindingChange change;
    auto refusal = PrepareBindingChange(change, event, binding, player);
    if (refusal.empty() && !GetStaticSymbols().ls__InputScheme__SaveBindings) refusal = "the binding file's writer is not mapped";
    std::unique_lock<std::timed_mutex> lock(LiveBindingsLock(), std::defer_lock);
    if (refusal.empty() && !lock.try_lock_for(LiveBindingsWait)) refusal = "the game is writing its binding file";
    char detail[256];
    int32_t freeSlot = -1;
    if (refusal.empty()) {
        auto bindings = PlayerEventBindings(change.Manager, change.Event->EventID, change.PlayerIndex);
        if (bindings) {
            for (uint32_t slot = 0; slot < bindings->size(); ++slot) {
                if (SameBinding((*bindings)[slot], change.Binding)) {
                    auto& live = LiveBindings();
                    auto added = std::any_of(live.begin(), live.end(), [&](LiveBinding const& l) {
                        return IsLive(l, change.PlayerIndex, change.Event->EventID, change.Binding);
                    });
                    snprintf(detail, sizeof(detail), "already at slot %u, %s%s", slot,
                        added ? "added here" : "the player's own",
                        SharedWith(change.Manager, change.Binding, change.Event->EventID).c_str());
                    lua::push(L, true);
                    lua::push(L, detail);
                    return 2;
                }
                if (freeSlot < 0 && IsEmptyBinding((*bindings)[slot])) freeSlot = (int32_t)slot;
            }
            if (freeSlot < 0 && bindings->size() >= MaxBindingSlots) {
                snprintf(detail, sizeof(detail), "%s has %u slots already", event.GetString(), bindings->size());
                refusal = detail;
            }
        }
    }
    if (!refusal.empty()) {
        lua::push(L, false);
        lua::push(L, refusal);
        return 2;
    }

    SetBindingUnmarked(change.Set, change.Manager->InputScheme, change.PlayerIndex, change.Event->EventID,
        freeSlot, change.Binding);

    auto bindings = PlayerEventBindings(change.Manager, change.Event->EventID, change.PlayerIndex);
    if (bindings) {
        for (uint32_t slot = 0; slot < bindings->size(); ++slot) {
            if (SameBinding((*bindings)[slot], change.Binding)) {
                LiveBindings().push_back({ change.PlayerIndex, change.Event->EventID, change.Binding });
                snprintf(detail, sizeof(detail), "slot=%u%s", slot,
                    SharedWith(change.Manager, change.Binding, change.Event->EventID).c_str());
                lua::push(L, true);
                lua::push(L, detail);
                return 2;
            }
        }
    }
    lua::push(L, false);
    lua::push(L, "the game did not keep it");
    return 2;
}

// Takes a binding that AddBinding gave from an input event of a local player, live, through the
// game's own clearer, as the Controls menu's Clear does: the slot holding that binding text
// ("key:c") is emptied (the last slot is dropped). A binding the player has, from their file or
// the Controls menu, is never taken. The game's file is not written. Returns true and "slot=N",
// or false and why not: every reason of AddBinding before the game is called, "not bound" (no
// slot holds it), "not added here" (the player's own), "the game refused slot N" or "slot N
// still holds it".
UserReturn RemoveBinding(lua_State* L, FixedString event, char const* binding, std::optional<int> player)
{
    if (!bg3se::graph::InClientUpdate) {
        luaL_error(L, "Ext.Input.RemoveBinding requires the client update callback");
    }
    BindingChange change;
    auto refusal = PrepareBindingChange(change, event, binding, player);
    std::unique_lock<std::timed_mutex> lock(LiveBindingsLock(), std::defer_lock);
    if (refusal.empty() && !lock.try_lock_for(LiveBindingsWait)) refusal = "the game is writing its binding file";
    if (!refusal.empty()) {
        lua::push(L, false);
        lua::push(L, refusal);
        return 2;
    }
    auto bindings = PlayerEventBindings(change.Manager, change.Event->EventID, change.PlayerIndex);
    int64_t found = -1;
    if (bindings) {
        for (uint32_t slot = 0; slot < bindings->size(); ++slot) {
            if (SameBinding((*bindings)[slot], change.Binding)) { found = slot; break; }
        }
    }
    auto& live = LiveBindings();
    auto added = std::find_if(live.begin(), live.end(), [&](LiveBinding const& l) {
        return IsLive(l, change.PlayerIndex, change.Event->EventID, change.Binding);
    });
    if (found < 0) {
        // Gone already: the player changed that slot in the Controls menu, so it is theirs now.
        if (added != live.end()) live.erase(added);
        lua::push(L, false);
        lua::push(L, "not bound");
        return 2;
    }
    if (added == live.end()) {
        lua::push(L, false);
        lua::push(L, "not added here");
        return 2;
    }

    char detail[48];
    if (!ClearBindingUnmarked(change.Clear, change.Manager->InputScheme, change.PlayerIndex, change.Event->EventID, found)) {
        snprintf(detail, sizeof(detail), "the game refused slot %lld", (long long)found);
        lua::push(L, false);
        lua::push(L, detail);
        return 2;
    }
    bindings = PlayerEventBindings(change.Manager, change.Event->EventID, change.PlayerIndex);
    if (bindings && (uint64_t)found < bindings->size() && SameBinding((*bindings)[(uint32_t)found], change.Binding)) {
        snprintf(detail, sizeof(detail), "slot %lld still holds it", (long long)found);
        lua::push(L, false);
        lua::push(L, detail);
        return 2;
    }
    live.erase(added);
    snprintf(detail, sizeof(detail), "slot=%lld", (long long)found);
    lua::push(L, true);
    lua::push(L, detail);
    return 2;
}

// One player's binding lists, as SaveWithoutLiveBindings (BindingSave.h) asks for them.
struct PlayerBindingSlots
{
    bg3se::input::InputManager* Manager;
    InputBindingSetProc* SetProc;
    InputBindingClearProc* ClearProc;
    uint8_t PlayerIndex;

    auto List(LiveBinding const& live) const { return PlayerEventBindings(Manager, live.EventId, live.PlayerIndex); }
    bool Mine(LiveBinding const& live) const { return live.PlayerIndex == PlayerIndex; }
    int32_t Count(LiveBinding const& live) const { auto list = List(live); return list ? (int32_t)list->size() : 0; }
    bool Holds(LiveBinding const& live, int32_t slot) const { return SameBinding((*List(live))[(uint32_t)slot], live.Binding); }
    bool IsFree(LiveBinding const& live, int32_t slot) const { return IsEmptyBinding((*List(live))[(uint32_t)slot]); }
    void Clear(LiveBinding const& live, int32_t slot) const
    {
        ClearBindingUnmarked(ClearProc, Manager->InputScheme, live.PlayerIndex, live.EventId, slot);
    }
    void Set(LiveBinding const& live, int32_t slot) const
    {
        SetBindingUnmarked(SetProc, Manager->InputScheme, live.PlayerIndex, live.EventId, slot, live.Binding);
    }
};

// Wraps the writer of a player's binding file (ls::InputScheme::SaveBindings): every binding
// AddBinding gave that player is taken out of its slot while the game writes, without a mark, and
// put back after, so the file holds only what the player and the game's defaults put there. If
// one cannot be taken out, the file is not written and the answer is false. The game's only
// caller drops the answer (0x141b71199), so the log line is the one report of it.
bool OnSaveBindings(bg3se::input::InputScheme__SaveBindingsProc* next, bg3se::input::InputScheme* self,
    void const* path, int8_t playerIndex)
{
    std::unique_lock<std::timed_mutex> lock(LiveBindingsLock());
    auto& live = LiveBindings();
    auto manager = *GetStaticSymbols().ls__gInputManager;
    auto set = (InputBindingSetProc*)GetStaticSymbols().ls__InputScheme__SetBinding;
    auto clear = (InputBindingClearProc*)GetStaticSymbols().ls__InputScheme__ClearBinding;
#if defined(__APPLE__)
    // The writer is a function of the manager there, and answers nothing.
    auto ours = manager && (void*)manager == (void*)self;
#else
    auto ours = manager && &manager->InputScheme == self;
#endif
    if (live.empty() || !ours || !set || !clear
        || playerIndex < 0 || playerIndex >= (int)bg3se::input::NumPlayers) {
        return next(self, path, playerIndex);
    }

    PlayerBindingSlots slots{ manager, set, clear, (uint8_t)playerIndex };
    auto result = bg3se::input::SaveWithoutLiveBindings(live, slots, (int32_t)MaxBindingSlots,
        [&]() { return next(self, path, playerIndex); });
    for (auto const& stuck : result.Stuck) {
        ERR("[input] The binding file of player %d was not written: %s of event %d, which the mod gave, could not be taken out. The player's changes hold until the game quits",
            (int)playerIndex, BindingText(stuck.Binding).c_str(), stuck.EventId);
    }
    for (auto const& lost : result.Lost) {
        ERR("[input] %s of event %d, which the mod gave player %d, could not be put back after the binding file's save; AddBinding can give it again",
            BindingText(lost.Binding).c_str(), lost.EventId, (int)playerIndex);
    }
    return result.Written && result.Saved;
}

void RegisterInputLib()
{
    // Called once, before the engine hooks go in (ScriptExtender::PostStartup); a game without the
    // writer's mapping keeps no hook, and AddBinding then refuses.
    static bool savingWrapped = false;
    if (!savingWrapped) {
        savingWrapped = true;
        gExtender->GetEngineHooks().ls__InputScheme__SaveBindings.SetWrapper(&OnSaveBindings);
    }

    DECLARE_MODULE(Input, Client)
    BEGIN_MODULE()
    MODULE_FUNCTION(InjectKeyPress)
    MODULE_FUNCTION(InjectKeyDown)
    MODULE_FUNCTION(InjectKeyUp)
    MODULE_FUNCTION(InjectRawInput)
    MODULE_FUNCTION(FireInputEvent)
    MODULE_FUNCTION(RestCursor)
#if defined(__APPLE__)
    MODULE_FUNCTION(GetKeyLabel)
#endif
    MODULE_FUNCTION(GetInputManager)
    MODULE_FUNCTION(GetBindings)
    MODULE_FUNCTION(AddBinding)
    MODULE_FUNCTION(RemoveBinding)
    END_MODULE()
}

END_NS()
