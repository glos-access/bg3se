// The game's functions and variables by name, and the few calls whose form differs on the Mac.
#include <stdafx.h>
#include <GameDefinitions/Symbols.h>
#include <GameDefinitions/RootTemplates.h>
#include <GameDefinitions/EntitySystem.h>
#include <GameDefinitions/Level.h>
#include <GameDefinitions/Ai.h>
#include <GameDefinitions/Input.h>
#include <GameDefinitions/Stats/Stats.h>
#include <GameDefinitions/Stats/Prototype.h>
#include <macos/Pad.h>
#include <macos/Symbols.h>
#include <cxxabi.h>
#include <deque>

namespace bg3se::macos {
namespace {

// The compiler dropped the parameters the game's allocator does not use: of (size, kind, int, alignment)
// the program passes the size and the alignment. Up to 16 it is malloc, and giving back is free.
using AllocateProc = void* (std::size_t size, std::size_t alignment);
using DeallocateProc = void (void* ptr);
AllocateProc* Allocate{ nullptr };
DeallocateProc* Deallocate{ nullptr };

using CreateStringProc = void (uint32_t* self, char const* text, int length);
using DestroyStringProc = void (uint32_t* self);
using AcquireStringProc = void (uint32_t index);
struct StringText { char const* Text; uint32_t Length; };
using ReadStringProc = StringText (uint32_t index);
CreateStringProc* CreateGameString{ nullptr };
DestroyStringProc* DestroyGameString{ nullptr };
AcquireStringProc* AcquireString{ nullptr };
ReadStringProc* ReadString{ nullptr };

uint32_t CreateString(LSStringView const& text)
{
    uint32_t index{ FixedStringBase::NullIndex };
    CreateGameString(&index, text.data(), text.size());
    return index;
}

void ReleaseString(uint32_t index) { DestroyGameString(&index); }

LSStringView* GetString(FixedStringBase const* self, LSStringView& view)
{
    if (self->Index == FixedStringBase::NullIndex) {
        view = LSStringView();
    } else {
        auto text = ReadString(self->Index);
        view = LSStringView(text.Text, (int32_t)text.Length);
    }
    return &view;
}

// The place for the result comes first there, the manager after it.
using FireInputEventsProc = void (void* result, void* manager, void* range, bool debug);
FireInputEventsProc* FireInputEvents{ nullptr };

void* DispatchInput(void* manager, void* result, void* range, bool debug)
{
    FireInputEvents(result, manager, range, debug);
    return result;
}

// The factory wants two values more there; the extender sets the first of them itself afterwards.
using CreateActionProc = esv::SurfaceAction* (void* factory, uint32_t type, uint32_t storyAction, void* classDescriptions, uint64_t handle);
CreateActionProc* CreateSurfaceAction{ nullptr };

esv::SurfaceAction* CreateAction(void* factory, SurfaceActionType type, uint64_t handle)
{
    using ClassesProc = void* (void* resources);
    auto& symbols = GetStaticSymbols();
    auto classes = ((ClassesProc*)symbols.eoc__GuidResources__GetClassDescriptions)(*symbols.eoc__gGuidResourceManager);
    return CreateSurfaceAction(factory, (uint32_t)type, 0, classes, handle);
}

// The parameter's name travels as its number there, and the second function does not need the material.
using OverrideTextureProc = bool (AppliedMaterial* self, uint32_t name, FixedString const* texture);
using LoadVirtualTextureProc = void* (FixedString const* texture);
OverrideTextureProc* OverrideTexture2D{ nullptr };
LoadVirtualTextureProc* LoadVirtualTexture{ nullptr };

bool OverrideTexture(AppliedMaterial* self, FixedString const& name, FixedString const& texture) { return OverrideTexture2D(self, name.Index, &texture); }
void* VirtualTexture(AppliedMaterial*, FixedString const& texture) { return LoadVirtualTexture(&texture); }

#include <macos/TargetChecks.inl>
#include <macos/FlightPath.inl>
#include <macos/InputBindings.inl>

// 0 for the client's templates, 1 for the server's; with 2 every thread says for itself.
uint8_t const* TemplateBankType{ nullptr };
struct ThreadVariable { void* (*Address)(ThreadVariable*); uint64_t Key, Offset; };
ThreadVariable* ThreadBankType{ nullptr };

}

void* UnlockAchievementTarget{ nullptr };
void* IsStandardModuleTarget{ nullptr };

void* GameAllocate(std::size_t size) { return Allocate(size, 0); }
void GameRelease(void* ptr) noexcept { if (ptr) Deallocate(ptr); }

void BindGame(StaticSymbols& symbols, std::vector<std::string>& missing)
{
    auto find = [&](char const* name) {
        auto address = Symbol(name);
        if (!address) missing.push_back(name);
        return address;
    };
#define BIND(field, name) symbols.field = reinterpret_cast<decltype(symbols.field)>(find(name));
#define CALL(variable, name) variable = reinterpret_cast<decltype(variable)>(find(name));
#include <macos/Bindings.inl>
#undef CALL
#undef BIND

    // The start checks these fields for null; the calls themselves go through the functions above.
    symbols.ls__GlobalAllocator__Alloc = reinterpret_cast<decltype(symbols.ls__GlobalAllocator__Alloc)>(Allocate);
    symbols.ls__GlobalAllocator__Free = reinterpret_cast<decltype(symbols.ls__GlobalAllocator__Free)>(Deallocate);
    auto& core = gCoreLibPlatformInterface;
    if (CreateGameString) core.ls__FixedString__CreateFromString = &CreateString;
    if (DestroyGameString) core.ls__FixedString__DecRef = &ReleaseString;
    if (ReadString) symbols.ls__FixedString__GetString = &GetString;
    symbols.ls__FixedString__IncRef = AcquireString;
    if (FireInputEvents) symbols.ls__InputManager__DispatchEvent = (void*)&DispatchInput;
    if (CreateSurfaceAction && symbols.eoc__GuidResources__GetClassDescriptions && symbols.eoc__gGuidResourceManager)
        symbols.esv__SurfaceActionFactory__DoCreateAction = reinterpret_cast<decltype(symbols.esv__SurfaceActionFactory__DoCreateAction)>(&CreateAction);
    if (OverrideTexture2D) symbols.ls__AppliedMaterial__TryOverrideTexture2DParameter = &OverrideTexture;
    if (LoadVirtualTexture) symbols.ls__AppliedMaterial__LoadVirtualTexture = &VirtualTexture;
    BindTargetChecks(symbols);
    BindFlightPath(symbols);
    BindInputBindings(symbols);
}

// Every component, system and static data class has a variable of its own that holds its number:
//   ls::TypeId<eoc::HealthComponent, ecs::ComponentTypeIdContext>::m_TypeIndex
void BindComponentIndices(StaticSymbols& symbols)
{
    static std::deque<std::string> names; // the maps keep pointers to them
    static std::unordered_map<std::string, int32_t*> contexts;
    static std::deque<int32_t> marks;
    EachSymbol("__ZN2ls6TypeIdI", [](std::string_view mangled, void* address, void* context) {
        auto& symbols = *static_cast<StaticSymbols*>(context);
        if (!mangled.ends_with("11m_TypeIndexE")) return;
        int status = 0;
        auto plain = abi::__cxa_demangle(mangled.data() + 1, nullptr, nullptr, &status);
        if (status != 0 || !plain) return;
        std::string_view text(plain);
        constexpr std::string_view Before = "ls::TypeId<", After = ">::m_TypeIndex";
        if (text.starts_with(Before) && text.ends_with(After)) {
            text = text.substr(Before.size(), text.size() - Before.size() - After.size());
            // The last comma outside of any brackets parts the class from its context.
            int depth = 0;
            size_t comma = std::string_view::npos;
            for (size_t i = 0; i < text.size(); ++i) {
                if (text[i] == '<' || text[i] == '(') ++depth;
                else if (text[i] == '>' || text[i] == ')') --depth;
                else if (text[i] == ',' && depth == 0) comma = i;
            }
            if (comma != std::string_view::npos) {
                std::string kind(text.substr(comma + 2));
                if (kind == "ecs::SystemsContext") kind = "ecs::EntityWorld::SystemsContext"; // its name on Windows
                auto [known, added] = contexts.try_emplace(kind, nullptr);
                if (added) {
                    known->second = &marks.emplace_back(0);
                    symbols.IndexSymbolToContextMaps.insert({ known->second, names.emplace_back(kind).c_str() });
                }
                symbols.IndexSymbolToNameMaps.insert({ static_cast<int32_t*>(address),
                    IndexSymbolInfo{ names.emplace_back(text.substr(0, comma)).c_str(), known->second } });
            }
        }
        free(plain);
    }, &symbols);
}

GlobalTemplateBank* CurrentTemplateBank(GlobalTemplateManager const* manager)
{
    auto type = TemplateBankType ? *TemplateBankType : 0;
    if (type == 2) type = ThreadBankType ? *static_cast<uint8_t const*>(ThreadBankType->Address(ThreadBankType)) : 0;
    return manager->Banks[type & 1];
}

}
