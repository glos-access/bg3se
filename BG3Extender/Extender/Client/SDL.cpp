#include <stdafx.h>
#if !defined(__APPLE__) // macOS: macos/Input.mm
#include <Extender/ScriptExtender.h>
#include <Extender/Client/ExtensionStateClient.h>
#include <Extender/Client/SDLManager.h>
#include <Extender/Client/GraphInput.h>
#include <Extender/Client/NavigationInput.h>
#include <Extender/Client/PadInput.h>
#include <Extender/Client/NavigationAudio.h>
#include <CoreLib/Wrappers.h>
#include <imgui.h>
#include <backends/imgui_impl_sdl2.h>
#include <detours.h>

BEGIN_SE()

SDLManager::SDLManager()
{}

SDLManager::~SDLManager()
{
    DestroyUI();
    DisableHooks();
}

void SDLManager::EnableHooks()
{
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    CreateWindowHook_.Wrap(ResolveFunctionTrampoline(&SDL_CreateWindow));
    PollEventHook_.Wrap(ResolveFunctionTrampoline(&SDL_PollEvent));
    IsTextInputActiveHook_.Wrap(ResolveFunctionTrampoline(&SDL_IsTextInputActive));
    StartTextInputHook_.Wrap(ResolveFunctionTrampoline(&SDL_StartTextInput));
    StopTextInputHook_.Wrap(ResolveFunctionTrampoline(&SDL_StopTextInput));
    DetourTransactionCommit();

    CreateWindowHook_.SetPostHook(&SDLManager::SDLCreateWindowHooked, this);
    PollEventHook_.SetWrapper(&SDLManager::SDLPollEventHooked, this);
    IsTextInputActiveHook_.SetPostHook(&SDLManager::SDLIsTextInputActiveHooked, this);
    StartTextInputHook_.SetWrapper(&SDLManager::SDLStartTextInputHooked, this);
    StopTextInputHook_.SetWrapper(&SDLManager::SDLStopTextInputHooked, this);
}

void SDLManager::DisableHooks()
{
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    CreateWindowHook_.Unwrap();
    PollEventHook_.Unwrap();
    StartTextInputHook_.Unwrap();
    StopTextInputHook_.Unwrap();
    DetourTransactionCommit();
}

void SDLManager::InitializeUI()
{
    if (enableUI_) return;

    ImGui_ImplSDL2_InitForVulkan(window_);
    enableUI_ = true;
}

void SDLManager::DestroyUI()
{
    if (!enableUI_) return;

    enableUI_ = false;
    ImGui_ImplSDL2_Shutdown();
}

void SDLManager::NewFrame()
{
    ImGui_ImplSDL2_NewFrame();
}

void SDLManager::InjectEvent(SDL_Event const& evt)
{
    std::lock_guard _(injectedEventMutex_);
    injectedEvents_.push_back(evt);
}

void SDLManager::SDLCreateWindowHooked(const char* title,
    int x, int y, int w,
    int h, uint32_t flags,
    SDL_Window* window)
{
    window_ = window;
}

int SDLManager::SDLPollEventHooked(SDLPollEventProc* wrapped, SDL_Event* event)
{
    // A lone chord modifier tap, given back to the game: press now, release a
    // few frames later. Injected events skip the hook body, so a replay never
    // re-enters the chord logic.
    if (auto replay = pad::GetInput().TakeReplay()) {
        SDL_Event evt;
        memset(&evt, 0, sizeof(evt));
        evt.type = replay->Pressed ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
        evt.cbutton.timestamp = SDL_GetTicks();
        evt.cbutton.which = replay->Which;
        evt.cbutton.button = static_cast<Uint8>(replay->Button);
        evt.cbutton.state = replay->Pressed ? SDL_PRESSED : SDL_RELEASED;
        InjectEvent(evt);
    }
    // The left stick as the game must now see it, when a modifier took it or gave it back.
    if (auto stick = pad::GetInput().TakeStick()) {
        for (auto [axis, value] : {std::pair{SDL_CONTROLLER_AXIS_LEFTX, stick->X}, std::pair{SDL_CONTROLLER_AXIS_LEFTY, stick->Y}}) {
            SDL_Event evt;
            memset(&evt, 0, sizeof(evt));
            evt.type = SDL_CONTROLLERAXISMOTION;
            evt.caxis.timestamp = SDL_GetTicks();
            evt.caxis.which = stick->Which;
            evt.caxis.axis = static_cast<Uint8>(axis);
            evt.caxis.value = static_cast<Sint16>(value);
            InjectEvent(evt);
        }
    }
    if (!injectedEvents_.empty()) {
        std::lock_guard _(injectedEventMutex_);
        *event = *injectedEvents_.begin();
        injectedEvents_.ordered_remove_at(0);
        return 1;
    }

    int result = wrapped(event);
    result = SDLPollEventSEH(event, result);

    return result;
}

int SDLManager::SDLPollEventSEH(SDL_Event* event, int result)
{
    BEGIN_GUARDED()
    return SDLPollEventInternal(event, result);
    END_GUARDED()
    return 0;
}

namespace {
// The letter a key types in the player's keyboard layout, lower case, or 0 when it types none
// there (a digit, a sign, a dead key). SDL names a key by its place on the board, the same on
// every layout; a search by typing needs what the key says: Cyrillic on a Russian layout,
// an umlaut on a German one. Windows is asked for it in the layout of this thread, the one that
// pumps SDL's events for the game's window (GetKeyboardLayout(0)), and told to leave its own
// dead-key state alone (ToUnicodeEx, flag 4). A dead key followed by a letter it does not
// combine with gives both characters; the letter is the last.
char32_t TypedLetter(SDL_Scancode key)
{
    // SDL scancode to the keyboard's own scan code (set 1), for the typing block only.
    static constexpr struct { int sdl; unsigned scan; } Typing[] = {
        {SDL_SCANCODE_A, 0x1E}, {SDL_SCANCODE_B, 0x30}, {SDL_SCANCODE_C, 0x2E}, {SDL_SCANCODE_D, 0x20},
        {SDL_SCANCODE_E, 0x12}, {SDL_SCANCODE_F, 0x21}, {SDL_SCANCODE_G, 0x22}, {SDL_SCANCODE_H, 0x23},
        {SDL_SCANCODE_I, 0x17}, {SDL_SCANCODE_J, 0x24}, {SDL_SCANCODE_K, 0x25}, {SDL_SCANCODE_L, 0x26},
        {SDL_SCANCODE_M, 0x32}, {SDL_SCANCODE_N, 0x31}, {SDL_SCANCODE_O, 0x18}, {SDL_SCANCODE_P, 0x19},
        {SDL_SCANCODE_Q, 0x10}, {SDL_SCANCODE_R, 0x13}, {SDL_SCANCODE_S, 0x1F}, {SDL_SCANCODE_T, 0x14},
        {SDL_SCANCODE_U, 0x16}, {SDL_SCANCODE_V, 0x2F}, {SDL_SCANCODE_W, 0x11}, {SDL_SCANCODE_X, 0x2D},
        {SDL_SCANCODE_Y, 0x15}, {SDL_SCANCODE_Z, 0x2C},
        {SDL_SCANCODE_MINUS, 0x0C}, {SDL_SCANCODE_EQUALS, 0x0D}, {SDL_SCANCODE_LEFTBRACKET, 0x1A},
        {SDL_SCANCODE_RIGHTBRACKET, 0x1B}, {SDL_SCANCODE_BACKSLASH, 0x2B}, {SDL_SCANCODE_NONUSHASH, 0x2B},
        {SDL_SCANCODE_SEMICOLON, 0x27}, {SDL_SCANCODE_APOSTROPHE, 0x28}, {SDL_SCANCODE_GRAVE, 0x29},
        {SDL_SCANCODE_COMMA, 0x33}, {SDL_SCANCODE_PERIOD, 0x34}, {SDL_SCANCODE_SLASH, 0x35},
        {SDL_SCANCODE_NONUSBACKSLASH, 0x56},
    };
    unsigned scan = 0;
    for (auto const& entry : Typing) {
        if (entry.sdl == static_cast<int>(key)) { scan = entry.scan; break; }
    }
    if (scan == 0) return 0;
    HKL layout = GetKeyboardLayout(0);
    UINT virtualKey = MapVirtualKeyExW(scan, MAPVK_VSC_TO_VK, layout);
    if (virtualKey == 0) return 0;
    BYTE state[256]{};
    WCHAR typed[8]{};
    int count = ToUnicodeEx(virtualKey, scan, state, typed, static_cast<int>(std::size(typed)), 4, layout);
    if (count < 1 || count > 2 || !IsCharAlphaW(typed[count - 1])) return 0;
    WCHAR lower[2]{ typed[count - 1], 0 };
    CharLowerW(lower);
    // One UTF-16 unit that is a letter is never half of a pair.
    return static_cast<char32_t>(lower[0]);
}
}

int SDLManager::SDLPollEventInternal(SDL_Event* event, int result)
{
    if (result != 1 || event == nullptr) return result;
    // A held modifier with a stick flick bound takes the left stick: the game sees it centred
    // and the flick becomes the layer's chord (PadInput.h).
    if (event->type == SDL_CONTROLLERAXISMOTION
        && (event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX || event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)
        && pad::GetInput().Axis(event->caxis.axis, event->caxis.value)) event->caxis.value = 0;
    // The triggers are chord buttons too; one the layer took is shown to the game at rest.
    if (event->type == SDL_CONTROLLERAXISMOTION
        && (event->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || event->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
        && pad::GetInput().Trigger(event->caxis.axis, event->caxis.value, event->caxis.which)) event->caxis.value = 0;
    if (event->type == SDL_CONTROLLERBUTTONDOWN
        || (event->type == SDL_CONTROLLERAXISMOTION
            && (event->caxis.value > 16000 || event->caxis.value < -16000))) {
        graph::GetInput().ControllerInput();
        navigation::GetInput().ControllerInput();
        // Pad input no longer silences navigation audio: the world layer decides, and a lost
        // window focus still stops it below.
    }
    if (event->type == SDL_WINDOWEVENT) {
        if (event->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            graph::GetInput().WindowFocus(false);
            navigation::GetInput().WindowFocus(false);
            pad::GetInput().WindowFocus(false);
            navigation::audio::Renew(false);
        } else if (event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
            graph::GetInput().WindowFocus(true);
            navigation::GetInput().WindowFocus(true);
            pad::GetInput().WindowFocus(true);
        }
    }
    if (event->type == SDL_CONTROLLERDEVICEREMOVED) pad::GetInput().Disconnect();
    gExtender->OnSDLEvent(event);

    if (enableUI_ && result == 1) {
        {
            std::lock_guard _(mutex_);
            ImGui_ImplSDL2_ProcessEvent(event);
        }

        ImGuiIO& io = ImGui::GetIO();
        if (io.WantTextInput
            && (event->type == SDL_KEYDOWN || event->type == SDL_KEYUP || event->type == SDL_TEXTEDITING || event->type == SDL_TEXTINPUT)) {
            result = 0;
        }

        if (io.WantCaptureMouse
            && (event->type == SDL_MOUSEMOTION || event->type == SDL_MOUSEBUTTONDOWN || event->type == SDL_MOUSEBUTTONUP || event->type == SDL_MOUSEWHEEL)) {
            result = 0;
        }
    }

    if (result == 0) {
        graph::GetInput().Reset(); // SE console/ImGui owns input
        navigation::GetInput().Reset();
        navigation::audio::Renew(false);
    }
    if (event->type == SDL_KEYDOWN || event->type == SDL_KEYUP) {
        auto modifiers = event->key.keysym.mod;
        bool otherModifier = (modifiers & (KMOD_ALT | KMOD_GUI | KMOD_MODE)) != 0;
        // Windows is asked for the letter only on a fresh press, and only while a graph screen
        // searches by typing.
        char32_t typed = 0;
        if (event->type == SDL_KEYDOWN && event->key.repeat == 0 && !otherModifier
            && (modifiers & KMOD_CTRL) == 0 && graph::GetInput().WantsText()) {
            typed = TypedLetter(event->key.keysym.scancode);
        }
        bool graphOwned = graph::GetInput().Process(event->key.keysym.scancode,
            event->type == SDL_KEYDOWN, event->key.repeat != 0,
            (modifiers & KMOD_SHIFT) != 0, (modifiers & KMOD_CTRL) != 0,
            otherModifier, typed);
        if (graphOwned) {
            // Observe the edge even when a UI graph owns it: a held menu key
            // must never become a fresh world command after the menu closes.
            navigation::GetInput().Reset();
            navigation::GetInput().Process(event->key.keysym.scancode,
                event->type == SDL_KEYDOWN,event->key.repeat != 0,8);
            navigation::audio::Stop();
            result = 0;
        } else {
            int chordModifiers = ((modifiers & KMOD_SHIFT) ? 1 : 0)
                | ((modifiers & KMOD_CTRL) ? 2 : 0) | ((modifiers & KMOD_ALT) ? 4 : 0);
            if (modifiers & (KMOD_GUI | KMOD_MODE)) chordModifiers = 8;
            if (navigation::GetInput().Process(event->key.keysym.scancode,
                event->type == SDL_KEYDOWN, event->key.repeat != 0, chordModifiers)) result = 0;
        }
    }

    if (event->type == SDL_CONTROLLERBUTTONDOWN || event->type == SDL_CONTROLLERBUTTONUP) {
        // Press and release of a chord both stay here; a lone modifier tap
        // comes back through TakeReplay above.
        if (pad::GetInput().Process(event->cbutton.button, event->type == SDL_CONTROLLERBUTTONDOWN,
            event->cbutton.which) != pad::Input::Action::Pass) result = 0;
    }

    if (result == 1 && gExtender->GetClient().HasExtensionState()) {
        ecl::ExtensionState::Get().OnInputEvent(event, result);
    }

    return result;
}

void SDLManager::SDLIsTextInputActiveHooked(SDL_bool active)
{
    if (enableUI_ && ImGui::GetIO().WantTextInput && !active) {
        SDL_StartTextInput();
    }
}

void SDLManager::SDLStartTextInputHooked(SDLStartTextInputProc* wrapped)
{
    wrapped();
}

void SDLManager::SDLStopTextInputHooked(SDLStartTextInputProc* wrapped)
{
    if (enableUI_ && ImGui::GetIO().WantTextInput) {
        if (!SDL_IsTextInputActive()) {
            SDL_StartTextInput();
        }
    } else {
        wrapped();
    }
}

END_SE()
#endif
