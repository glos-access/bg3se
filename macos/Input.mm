// Keys on macOS (stands in for Extender/Client/SDL.cpp). The game's own view, LSMTLView, gets every
// key press from the system; its methods are replaced, so a key our layer owns never reaches the game.
// No event tap and no permission is needed. The events go through the same code as SDL's on Windows.
#define Ptr MacTypesPtr // an old system name that Noesis uses for its own pointer
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#undef Ptr
#import <objc/runtime.h>
#include <stdafx.h>
#include <Extender/ScriptExtender.h>
#include <Extender/Client/ExtensionStateClient.h>
#include <Extender/Client/SDLManager.h>
#include <Extender/Client/GraphInput.h>
#include <Extender/Client/NavigationInput.h>
#include <Extender/Client/PadInput.h>
#include <Extender/Client/NavigationAudio.h>
#include <Extender/Client/Speech.h>
#include <imgui.h>
#include <macos/Keys.h>
#include <macos/Modifiers.h>
#include <macos/Pad.h>
#include <macos/ConsoleSocket.h>

using namespace bg3se;
namespace modifiers = bg3se::macos::modifiers;

namespace {

using KeyMethod = void (*)(id, SEL, NSEvent*);
KeyMethod OriginalKeyDown, OriginalKeyUp, OriginalFlagsChanged;
__weak NSView* GameView = nil;

// Sides of the modifier keys, as the keyboard driver reports them (IOLLEvent.h, NX_DEVICE...KEYMASK).
struct Side { uint16_t Key; NSUInteger Device; Uint16 Sdl; };
constexpr Side Sides[] = {
    {0x38, 0x0002, KMOD_LSHIFT}, {0x3c, 0x0004, KMOD_RSHIFT}, {0x3b, 0x0001, KMOD_LCTRL}, {0x3e, 0x2000, KMOD_RCTRL},
    {0x3a, 0x0020, KMOD_LALT}, {0x3d, 0x0040, KMOD_RALT}, {0x37, 0x0008, KMOD_LGUI}, {0x36, 0x0010, KMOD_RGUI},
};

Uint16 Modifiers(NSEventModifierFlags flags)
{
    Uint16 mod = 0;
    for (auto const& side : Sides) if (flags & side.Device) mod |= side.Sdl;
    // Events made by programs (VoiceOver, remappers) can carry only the general flag.
    if ((flags & NSEventModifierFlagShift) && !(mod & KMOD_SHIFT)) mod |= KMOD_LSHIFT;
    if ((flags & NSEventModifierFlagControl) && !(mod & KMOD_CTRL)) mod |= KMOD_LCTRL;
    if ((flags & NSEventModifierFlagOption) && !(mod & KMOD_ALT)) mod |= KMOD_LALT;
    if ((flags & NSEventModifierFlagCommand) && !(mod & KMOD_GUI)) mod |= KMOD_LGUI;
    if (flags & NSEventModifierFlagCapsLock) mod |= KMOD_CAPS;
    return mod;
}

// Whether the key stays with us. The same steps as SDLPollEventInternal on Windows.
bool Take(SDL_Scancode code, bool pressed, bool repeat, Uint16 modifiers, NSTimeInterval time)
{
    if (!gExtender || code == SDL_SCANCODE_UNKNOWN) return false;
    SDL_Event event;
    memset(&event, 0, sizeof(event));
    event.type = pressed ? SDL_KEYDOWN : SDL_KEYUP;
    event.key.timestamp = (Uint32)(time * 1000);
    event.key.state = pressed ? SDL_PRESSED : SDL_RELEASED;
    event.key.repeat = repeat ? 1 : 0;
    event.key.keysym.scancode = code;
    event.key.keysym.sym = SDL_SCANCODE_TO_KEYCODE(code);
    event.key.keysym.mod = modifiers;

    auto otherModifier = (modifiers & (KMOD_ALT | KMOD_GUI)) != 0;
    // The letter counts only for a fresh press while a screen of ours searches by typing.
    auto typed = pressed && !repeat && !otherModifier && !(modifiers & KMOD_CTRL) && graph::GetInput().WantsText() ? macos::TypedLetter(code) : 0;
    if (graph::GetInput().Process(code, pressed, repeat, (modifiers & KMOD_SHIFT) != 0, (modifiers & KMOD_CTRL) != 0, otherModifier, typed)) {
        // Observe the edge even when a UI graph owns it: a held menu key
        // must never become a fresh world command after the menu closes.
        navigation::GetInput().Reset();
        navigation::GetInput().Process(code, pressed, repeat, 8);
        navigation::audio::Stop();
        return true;
    }
    int chord = ((modifiers & KMOD_SHIFT) ? 1 : 0) | ((modifiers & KMOD_CTRL) ? 2 : 0) | ((modifiers & KMOD_ALT) ? 4 : 0);
    if (modifiers & KMOD_GUI) chord = 8;
    if (navigation::GetInput().Process(code, pressed, repeat, chord)) return true;

    int result = 1;
    if (gExtender->GetClient().HasExtensionState()) ecl::ExtensionState::Get().OnInputEvent(&event, result);
    return result == 0;
}

// What the game was told of the modifier keys. Only the main thread uses it.
modifiers::Ledger Told;

// The game looks at the key's number and at the general flag, nothing else.
void Tell(NSView* view, int key, bool down)
{
    auto event = [NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:down ? modifiers::Keys[key].Both : 0
        timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber context:nil
        characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:modifiers::Keys[key].Code];
    OriginalFlagsChanged(view, @selector(flagsChanged:), event);
}

void LetGo(NSView* view, int key, char const* how)
{
    auto now = NSProcessInfo.processInfo.systemUptime;
    WARN("[keys] the game still held %s, let go (%s). Reports: %s", modifiers::Keys[key].Name, how, Told.Reports(now).c_str());
    Told.LetGo(key);
    if (view) Tell(view, key, false);
}

// A key event tells of every modifier. One that is up there and that the game still holds has lost its release.
void MakeUp(NSView* view, NSEvent* event)
{
    if (!Told.Any()) return;
    for (int key = 0; key < modifiers::Count; ++key)
        if (Told.Lost(key, event.modifierFlags)) LetGo(view, key, "seen at the next key");
}

void KeyDown(id self, SEL command, NSEvent* event)
{
    GameView = self;
    if (!event.isARepeat) Told.Other(event.keyCode, true, event.timestamp);
    MakeUp(self, event);
    if (!Take(macos::KeyToScancode(event.keyCode), true, event.isARepeat, Modifiers(event.modifierFlags), event.timestamp))
        OriginalKeyDown(self, command, event);
}

void KeyUp(id self, SEL command, NSEvent* event)
{
    GameView = self;
    Told.Other(event.keyCode, false, event.timestamp);
    MakeUp(self, event);
    if (!Take(macos::KeyToScancode(event.keyCode), false, false, Modifiers(event.modifierFlags), event.timestamp))
        OriginalKeyUp(self, command, event);
}

void FlagsChanged(id self, SEL command, NSEvent* event)
{
    GameView = self;
    // The Control key silences VoiceOver: lines that wait behind the one it was saying must not follow.
    if ((event.keyCode == 0x3b || event.keyCode == 0x3e) && (event.modifierFlags & NSEventModifierFlagControl)) speech::DropWaiting();
    // One modifier went down or up. The game sees them all: our layer reads them, it never owns them.
    for (auto const& side : Sides)
        if (side.Key == event.keyCode)
            Take(macos::KeyToScancode(event.keyCode), (event.modifierFlags & side.Device) != 0, false, Modifiers(event.modifierFlags), event.timestamp);
    auto key = modifiers::Find(event.keyCode);
    if (key < 0) {
        OriginalFlagsChanged(self, command, event);
    } else {
        // The event itself wherever the game reads it right; else one that says of this key what is true.
        auto down = Told.Changed(key, event.modifierFlags, event.timestamp);
        if (down == ((event.modifierFlags & modifiers::Keys[key].Both) != 0)) OriginalFlagsChanged(self, command, event);
        else Tell(self, key, down);
    }
    MakeUp(self, event);
}

void Focus(bool focused)
{
    graph::GetInput().WindowFocus(focused);
    navigation::GetInput().WindowFocus(focused);
    pad::GetInput().WindowFocus(focused);
    if (!focused) navigation::audio::Renew(false);
    // What is let go while another program is in front is not reported to us.
    if (!focused) for (int key = 0; key < modifiers::Count; ++key)
        if (Told.Down(key)) { Told.LetGo(key); if (GameView) Tell(GameView, key, false); }
}

KeyMethod Replace(Class type, SEL selector, KeyMethod method)
{
    auto old = class_getInstanceMethod(type, selector);
    if (!old) return nullptr;
    auto original = (KeyMethod)method_getImplementation(old);
    // Only for this class: a method it inherits stays as it is for every other view.
    if (!class_addMethod(type, selector, (IMP)method, method_getTypeEncoding(old))) method_setImplementation(old, (IMP)method);
    return original;
}

void Install()
{
    auto type = objc_getClass("LSMTLView");
    if (!type) {
        ERR("The game has no view class LSMTLView; keys cannot be taken from it");
        return;
    }
    OriginalKeyDown = Replace(type, @selector(keyDown:), KeyDown);
    OriginalKeyUp = Replace(type, @selector(keyUp:), KeyUp);
    OriginalFlagsChanged = Replace(type, @selector(flagsChanged:), FlagsChanged);
    if (!OriginalKeyDown || !OriginalKeyUp || !OriginalFlagsChanged) ERR("LSMTLView does not take keys the way it is expected to");
    dispatch_async(dispatch_get_main_queue(), ^{ macos::ReadKeyLabels(); });
    [NSDistributedNotificationCenter.defaultCenter addObserverForName:(__bridge NSString*)kTISNotifySelectedKeyboardInputSourceChanged
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification*) { macos::ReadKeyLabels(); }];
    auto center = NSNotificationCenter.defaultCenter;
    // The name is GCControllerDidDisconnectNotification of Apple's GameController framework, which the game loads.
    [center addObserverForName:@"GCControllerDidDisconnectNotification" object:nil queue:nil usingBlock:^(NSNotification*) { macos::PadDisconnected(); }];
    if (macos::TestMode()) {
        Focus(true);
        // Without this the system slows the game down as soon as it is not in front, writing files included.
        static id activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated | NSActivityLatencyCritical reason:@"BG3Access test"];
        INFO("Keys are read at LSMTLView, test mode");
        return;
    }
    [center addObserverForName:NSApplicationDidBecomeActiveNotification object:nil queue:nil usingBlock:^(NSNotification*) { Focus(true); }];
    [center addObserverForName:NSApplicationWillResignActiveNotification object:nil queue:nil usingBlock:^(NSNotification*) { Focus(false); }];
    INFO("Keys are read at LSMTLView");
}

NSView* FindView()
{
    NSView* view = GameView;
    if (!view) for (NSWindow* window in NSApp.windows) if ([window.contentView isKindOfClass:objc_getClass("LSMTLView")]) view = window.contentView;
    return view;
}

// A key press for the game, as if it came from the keyboard; our layer does not see it again.
void Inject(SDL_KeyboardEvent key)
{
    auto view = FindView();
    auto code = macos::ScancodeToKey(key.keysym.scancode);
    if (!view || code == 0xffff || !OriginalKeyDown) return;
    NSEventModifierFlags flags = 0;
    if (key.keysym.mod & KMOD_SHIFT) flags |= NSEventModifierFlagShift;
    if (key.keysym.mod & KMOD_CTRL) flags |= NSEventModifierFlagControl;
    if (key.keysym.mod & KMOD_ALT) flags |= NSEventModifierFlagOption;
    if (key.keysym.mod & KMOD_GUI) flags |= NSEventModifierFlagCommand;
    auto pressed = key.type == SDL_KEYDOWN;
    auto event = [NSEvent keyEventWithType:pressed ? NSEventTypeKeyDown : NSEventTypeKeyUp location:NSZeroPoint modifierFlags:flags
        timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber context:nil
        characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:code];
    if (pressed) OriginalKeyDown(view, @selector(keyDown:), event);
    else OriginalKeyUp(view, @selector(keyUp:), event);
}

}

void bg3se::macos::MovePointer(float x, float y, float width, float height)
{
    if (width <= 0 || height <= 0) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        auto view = FindView();
        if (!view) return;
        auto size = view.frame.size;
        auto place = NSMakePoint(x / width * size.width, size.height - y / height * size.height);
        [view mouseMoved:[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:place modifierFlags:0
            timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber context:nil
            eventNumber:0 clickCount:0 pressure:0]];
    });
}

// The way of a real key press: first our layer, then the game.
void bg3se::macos::PressKey(std::string const& words)
{
    unsigned code = 0;
    char held[8]{};
    if (sscanf(words.c_str(), "%u %7s", &code, held) < 1) return;
    NSEventModifierFlags flags = 0;
    if (strchr(held, 's')) flags |= NSEventModifierFlagShift | 0x0002;
    if (strchr(held, 'c')) flags |= NSEventModifierFlagControl | 0x0001;
    if (strchr(held, 'a')) flags |= NSEventModifierFlagOption | 0x0020;
    if (strchr(held, 'g')) flags |= NSEventModifierFlagCommand | 0x0008;
    auto send = ^(NSEventType type) {
        auto view = FindView();
        if (!view) { ERR("There is no game window for a key yet"); return; }
        auto event = [NSEvent keyEventWithType:type location:NSZeroPoint modifierFlags:flags
            timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber context:nil
            characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:(unsigned short)code];
        if (type == NSEventTypeKeyDown) [view keyDown:event]; else [view keyUp:event];
    };
    // The game keeps its own count of the modifier keys, so they go down before the key and up after it.
    auto hold = ^(bool down) {
        auto view = FindView();
        NSEventModifierFlags held = 0;
        struct { NSEventModifierFlags Both; unsigned short Key; } const modifiers[] = {
            { NSEventModifierFlagShift | 0x0002, 0x38 }, { NSEventModifierFlagControl | 0x0001, 0x3b },
            { NSEventModifierFlagOption | 0x0020, 0x3a }, { NSEventModifierFlagCommand | 0x0008, 0x37 } };
        if (!down) held = flags;
        if (view) for (auto const& modifier : modifiers) {
            if ((flags & modifier.Both) != modifier.Both) continue;
            held = down ? held | modifier.Both : held & ~modifier.Both;
            [view flagsChanged:[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:held
                timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber context:nil
                characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:modifier.Key]];
        }
    };
    dispatch_async(dispatch_get_main_queue(), ^{ hold(true); send(NSEventTypeKeyDown); });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 90 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ send(NSEventTypeKeyUp); hold(false); });
}

// Once per frame, on the main thread: what the game holds against what the system says of the keyboard itself.
void bg3se::macos::CheckModifiers()
{
    if (!Told.Any() || !OriginalFlagsChanged) return;
    auto now = NSProcessInfo.processInfo.systemUptime;
    for (int key = 0; key < modifiers::Count; ++key) {
        if (!Told.Down(key)) continue;
        // The first knows the keys themselves, the second also what other programs press.
        auto code = modifiers::Keys[key].Code;
        auto down = CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, code) || CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, code);
        if (Told.Stuck(key, down, now)) LetGo(FindView(), key, "the system says it is up");
    }
}

// One report of a modifier key as the system would send it: the key's number and the event's flags.
void bg3se::macos::ReportModifier(std::string const& words)
{
    unsigned code = 0;
    unsigned long long flags = 0;
    if (sscanf(words.c_str(), "%u %llx", &code, &flags) != 2) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        auto view = FindView();
        if (!view) return;
        [view flagsChanged:[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:flags
            timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber context:nil
            characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:(unsigned short)code]];
    });
}

// Used by Lua/Libs/ClientInput.inl.
extern "C" Uint32 SDL_GetTicks(void) { return (Uint32)(NSProcessInfo.processInfo.systemUptime * 1000); }

BEGIN_SE()

SDLManager::SDLManager() {}
SDLManager::~SDLManager() {}

void SDLManager::EnableHooks()
{
    // The class belongs to the program itself, so it exists before main() runs.
    Install();
    macos::InstallPad();
}

void SDLManager::DisableHooks() {}

void SDLManager::InitializeUI() { enableUI_ = true; }
void SDLManager::DestroyUI() { enableUI_ = false; }

void SDLManager::NewFrame()
{
    // Mod windows are not drawn (NullBackend.inl), they only need the time to go on.
    static NSTimeInterval last = 0;
    auto now = NSProcessInfo.processInfo.systemUptime;
    ImGui::GetIO().DeltaTime = last > 0 && now > last ? (float)std::min(now - last, 0.5) : 1.0f / 60.0f;
    last = now;
}

void SDLManager::InjectEvent(SDL_Event const& event)
{
    if (event.type != SDL_KEYDOWN && event.type != SDL_KEYUP) return;
    auto key = event.key;
    dispatch_async(dispatch_get_main_queue(), ^{ Inject(key); });
}

END_SE()
