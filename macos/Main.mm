// Start of the extender inside the Mac game: runs when the library is loaded, before the game's main().
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <crt_externs.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdafx.h>
#include <Extender/ScriptExtender.h>
#include <Extender/Shared/ExtenderConfig.h>
#include <CoreLib/JsonLibs.h>
#include <filesystem>
#include <fstream>
#include <macos/ConsoleSocket.h>
#include <macos/ExtenderFolder.h>
#include <Extender/Shared/ExtenderConfig.inl>

namespace bg3se { void InitCrashReporting(); }

namespace {

// The crash reporter runs the same program file again with "-crash", and other programs could load
// this library by mistake. Nothing of ours may start there.
bool IsGame()
{
    if (getenv("BG3ACCESS_DISABLE")) return false;
    for (int i = 1; i < *_NSGetArgc(); ++i)
        if (strcmp((*_NSGetArgv())[i], "-crash") == 0) return false;
    char path[4096];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0) return false;
    auto name = strrchr(path, '/');
    return name && strcmp(name + 1, "Baldur's Gate 3") == 0;
}

__attribute__((constructor)) void Start()
{
    if (!IsGame()) return;
    // One copy per process, whatever ways of loading are set up.
    if (auto loaded = getenv("BG3ACCESS_PID"); loaded && atoi(loaded) == getpid()) return;
    setenv("BG3ACCESS_PID", std::to_string(getpid()).c_str(), 1);

    using namespace bg3se;
    Dl_info own{};
    dladdr((void const*)&Start, &own);
    gCoreLibPlatformInterface.ThisModule = own.dli_fbase;

    // The game's crash reporter starts the game once more to show a window and offers to send Larian a
    // report. Of a game that ran with us it would be useless to them, and the window has no speech; without
    // it macOS writes its own report to ~/Library/Logs/DiagnosticReports.
    if (auto app = objc_getClass("AppDelegate"))
        class_replaceMethod(app, sel_registerName("enableCrashReporting"), imp_implementationWithBlock(^(id) {}), "v@:");

    gExtender = std::make_unique<ScriptExtender>();
    auto& config = gExtender->GetConfig();
    auto folder = macos::SupportFolder();
    // For the mod every player installs: messages to the log, no debuggers, no crash reports of ours.
    config.CreateConsole = true;
    config.DefaultToClientConsole = true;
    config.EnableDebugger = false;
    config.EnableLuaDebugger = false;
    config.SendCrashReports = false;
    config.InsanityCheck = true;
    // The time a callback took, written from 2 ms on, was three quarters of the log; 40 ms are felt.
    config.ProfilerClientCallbackThreshold.Error = config.ProfilerCallbackThreshold.Error = 40000;
    LoadConfig(FromStdUTF8(folder + "/ScriptExtenderSettings.json"), config);

    // The game marks its start with an empty folder and takes it away in the main menu. When it finds the
    // mark at the next start it leaves every mod out, and a blind player would sit before a silent game.
    if (config.InsanityCheck)
        rmdir((std::string(NSHomeDirectory().UTF8String) + "/Documents/Larian Studios/Baldur's Gate 3/ModCrashSanityCheck").c_str());

    // The logs of the last six starts: a player starts again after a crash, perhaps more than once, before telling of it.
    auto log = folder + "/extender.log";
    auto older = [&](int n) { return folder + "/extender-previous" + (n > 1 ? "-" + std::to_string(n) : "") + ".log"; };
    for (int n = 5; n > 1; --n) rename(older(n - 1).c_str(), older(n).c_str());
    rename(log.c_str(), older(1).c_str());
    gCoreLibPlatformInterface.GlobalConsole->OpenLogFile(FromStdUTF8(log));
    if (config.CreateConsole) gCoreLibPlatformInterface.GlobalConsole->Create();
    if (config.DebugFlags == 0) config.DebugFlags = DF_DebugTrace | DF_SuppressInitLog;
    if (auto told = macos::TakeOverExtenderFolder(std::string(NSHomeDirectory().UTF8String) + "/Documents/Larian Studios/Baldur's Gate 3/Script Extender",
        macos::ExtenderFolder()); !told.empty()) INFO("%s", told.c_str());
    InitCrashReporting();
    gExtender->Initialize();
}

}
