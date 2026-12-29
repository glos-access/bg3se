// The calls behind Ext.Input.AddBinding and RemoveBinding, in the form Lua/Libs/ClientInput.inl makes them on Windows.
// Read in ls::InputManager::LoadInputScheme and ecl::KeybindingOptionsManager::ApplyBinding (4.1.1.7854485). Part of Bindings.cpp.

using RawTypeProc = uint16_t (char const* name, int32_t device);
RawTypeProc* RawTypeFromString{ nullptr };

// The reader of a binding text ("ctrl+key:m") is part of the loader there. Words have at most nine letters, in any case.
input::InputBinding* ParseInputBinding(input::InputBinding* out, char const* text)
{
    struct Word { char const* Text; uint16_t Value; };
    static constexpr Word Modifiers[] = { { "alt", 1 }, { "ctrl", 2 }, { "shift", 4 }, { "gui", 8 } };
    static constexpr Word Devices[] = { { "key", 0 }, { "mouse", 1 }, { "touchbar", 11 }, { "c", 0xfffe } };
    auto find = [](auto const& words, char const* from, char const* to) -> Word const* {
        if (to - from > 9) return nullptr;
        for (auto const& word : words)
            if (strlen(word.Text) == (size_t)(to - from) && strncasecmp(word.Text, from, to - from) == 0) return &word;
        return nullptr;
    };
    struct { uint16_t Input{ 0xffff }, Device{ 0xffff }; uint8_t Modifiers{ 0 }, Unused{ 0 }; } read;
    static_assert(sizeof(read) == sizeof(input::InputBinding));
    if (auto colon = strchr(text, ':')) {
        bool known = true;
        for (auto plus = strchr(text, '+'); plus && plus < colon && known; plus = strchr(text, '+')) {
            auto word = find(Modifiers, text, plus);
            if (word) read.Modifiers |= (uint8_t)word->Value; else known = false;
            text = plus + 1;
        }
        auto device = known ? find(Devices, text, colon) : nullptr;
        if (device) {
            read.Input = RawTypeFromString(colon + 1, (int16_t)device->Value);
            read.Device = device->Value;
        }
    }
    memcpy(out, &read, sizeof(read));
    return out;
}

using AddInputBindingProc = void (void* scheme, int32_t player, void const* event, int32_t slot, void* binding, bool isDefault, bool unused);
AddInputBindingProc* AddInputBinding{ nullptr };

void SetInputBinding(void* scheme, int8_t player, void const* event, int32_t slot, input::InputBinding const* binding, bool isDefault, uint64_t)
{
    // It writes into what it is given: the player's own controller for the device "c".
    struct { input::InputBinding Binding; uint8_t Spare[2]; } own{ *binding, {} };
    AddInputBinding(scheme, player, event, slot, &own.Binding, isDefault, false);
}

using RemoveInputBindingProc = void (void* scheme, int32_t player, void const* event, uint64_t slot);
RemoveInputBindingProc* RemoveInputBinding{ nullptr };

// Says nothing of a slot that is not there, and marks the event as the player's all the same.
bool ClearInputBinding(input::InputScheme* scheme, int8_t player, input::InputEventId const* event, int64_t slot)
{
    auto& lists = scheme->InputBindings[player];
    for (auto it = lists.begin(); it != lists.end(); ++it) {
        if (it.Key() != *event) continue;
        if (slot < 0 || slot >= (int64_t)it.Value().size()) return false;
        RemoveInputBinding(scheme, player, event, (uint64_t)slot);
        return true;
    }
    return false;
}

void BindInputBindings(StaticSymbols& symbols)
{
    if (RawTypeFromString) symbols.ls__InputScheme__ParseBinding = (void*)&ParseInputBinding;
    if (AddInputBinding) symbols.ls__InputScheme__SetBinding = (void*)&SetInputBinding;
    if (RemoveInputBinding) symbols.ls__InputScheme__ClearBinding = (void*)&ClearInputBinding;
}
