// LibraryManager for macOS: every address the extender needs, by its name in the program's symbol
// table (Bindings.inl). Stands in for GameHooks/DataLibraries.cpp and DataLibrariesBG3Game.cpp.
#include <stdafx.h>
#include <GameHooks/DataLibraries.h>
#include <Extender/Shared/ExtensionState.h>
#include <Extender/ScriptExtender.h>
#include <GameDefinitions/Symbols.h>
#include <macos/Hook.h>
#include <macos/Symbols.h>
#include <CoreFoundation/CoreFoundation.h>
#include <chrono>

namespace bg3se::macos {

void BindGame(StaticSymbols& symbols, std::vector<std::string>& missing);
void BindComponentIndices(StaticSymbols& symbols);
void* GameAllocate(std::size_t size);
void GameRelease(void* ptr) noexcept;
extern void* UnlockAchievementTarget;
extern void* IsStandardModuleTarget;

namespace {

// Windows changes one instruction of ls::ModuleSettings::IsModded. Here that function is part of the ones that
// ask, so the answer about a single module is changed, and only while the game gives an achievement.
using UnlockProc = void (void* self, void* name, void* character);
using StandardProc = bool (void* module);
UnlockProc* Unlock{ nullptr };
StandardProc* IsStandard{ nullptr };
thread_local bool Unlocking{ false };

void OnUnlock(void* self, void* name, void* character)
{
    Unlocking = true;
    Unlock(self, name, character);
    Unlocking = false;
}

bool OnIsStandard(void* module) { return Unlocking || IsStandard(module); }

bool AllowAchievements()
{
    static bool const done = UnlockAchievementTarget && IsStandardModuleTarget
        && AttachHook(IsStandardModuleTarget, (void*)&OnIsStandard, (void**)&IsStandard)
        && AttachHook(UnlockAchievementTarget, (void*)&OnUnlock, (void**)&Unlock);
    if (!done) WARN("Achievements stay off while mods are loaded: %s", HookError().c_str());
    return done;
}

}

}

namespace bg3se {

LibraryManager::LibraryManager()
    : symbolMapper_(mappings_)
{}

bool LibraryManager::FindLibraries(uint32_t)
{
    auto start = std::chrono::steady_clock::now();
    if (!macos::LoadSymbols()) {
        ERR("The game's program file carries no symbol table; the extender cannot find anything in it");
        CriticalInitFailed = true;
        return false;
    }

    std::vector<std::string> missing;
    auto& sym = GetStaticSymbols();
    macos::BindGame(sym, missing);
    macos::BindComponentIndices(sym);
    for (auto const& name : missing) WARN("Not in this game version: %s", name.c_str());
    INFO("%zu symbols, %zu component and system names, %zu addresses missing, %lld ms",
        macos::SymbolCount(), sym.IndexSymbolToNameMaps.size(), missing.size(),
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());

    // Without these nothing of the extender can run.
    CriticalInitFailed = !sym.ls__gGlobalStringTable || !sym.ecl__EoCClient || !sym.ls__GlobalAllocator__Alloc
        || !sym.ls__GlobalAllocator__Free || !sym.ls__gGlobalResourceManager || !sym.ecl__GameStateMachine__Update;

    gCoreLibPlatformInterface.Alloc = &macos::GameAllocate;
    gCoreLibPlatformInterface.Free = &macos::GameRelease;
    gCoreLibPlatformInterface.ls__GlobalStringTable__MainTable__CreateFromString = sym.ls__GlobalStringTable__MainTable__CreateFromString;
    gCoreLibPlatformInterface.ls__FixedString__GetString = sym.ls__FixedString__GetString;
    gCoreLibPlatformInterface.ls__FixedString__IncRef = sym.ls__FixedString__IncRef;
    gCoreLibPlatformInterface.ls__GlobalStringTable__MainTable__DecRef = sym.ls__GlobalStringTable__MainTable__DecRef;
    gCoreLibPlatformInterface.ls__gGlobalStringTable = sym.ls__gGlobalStringTable;
    return !CriticalInitFailed;
}

bool LibraryManager::PostStartupFindLibraries()
{
    if (PostLoaded) return !CriticalInitFailed;
    if (!CriticalInitFailed) {
        GFS.Initialize();
        InitializeEnumerations();
    }
    PostLoaded = true;
    return !CriticalInitFailed;
}

void LibraryManager::ApplyCodePatches()
{
    if (gExtender->GetConfig().DisableStoryPatching && GetStaticSymbols().ls__GlobalSwitches)
        (*GetStaticSymbols().ls__GlobalSwitches)->DisableStoryPatching = true;
    if (gExtender->GetConfig().EnableAchievements) macos::AllowAchievements();
    // The game's own option "Edge Panning", which it does not keep (notes/camera-edge-panning.md): with it on, the
    // camera slides away from the party whenever the pointer lies at an edge of the screen. Windows' installer
    // switches it off in the player's settings, here it is done at every start.
    if (auto switches = GetStaticSymbols().GetGlobalSwitches(); switches && !gExtender->GetConfig().AllowEdgePanning)
        switches->DisableEdgePanning = true;
}

// Patches of single instructions are written for the Windows program; AllowAchievements above stands in for them.
bool LibraryManager::WasPatchApplied(std::string const&) { return false; }
bool LibraryManager::ApplyCodePatch(std::string const&) { return false; }
bool LibraryManager::UndoCodePatch(std::string const&) { return false; }

bool LibraryManager::GetGameVersion(GameVersionInfo& version)
{
    auto text = (CFStringRef)CFBundleGetValueForInfoDictionaryKey(CFBundleGetMainBundle(), CFSTR("CFBundleShortVersionString"));
    char buffer[64];
    if (!text || CFGetTypeID(text) != CFStringGetTypeID() || !CFStringGetCString(text, buffer, sizeof(buffer), kCFStringEncodingUTF8)) return false;
    unsigned major{}, minor{}, revision{}, build{};
    if (sscanf(buffer, "%u.%u.%u.%u", &major, &minor, &revision, &build) != 4) return false;
    // The Mac program names its version 4.1.1.7854485, where Windows counts 4.78.54.485: the last
    // number holds the same digits, two for each part and three for the build.
    version.Major = (uint16_t)major;
    version.Minor = (uint16_t)(build / 100000);
    version.Revision = (uint16_t)(build / 1000 % 100);
    version.Build = (uint16_t)(build % 1000);
    return true;
}

HMODULE LibraryManager::GetAppHandle() { return GetModuleHandleW(nullptr); }

void LibraryManager::ShowStartupError(STDString const& msg, bool wait, bool exitGame)
{
    ERR("STARTUP ERROR: %s", msg.c_str());
}

void LibraryManager::ShowStartupError(STDString const& msg, bool exitGame)
{
    ERR("STARTUP ERROR: %s", msg.c_str());
}

}
