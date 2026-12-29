#if !defined(__APPLE__) // macOS: macos/Speech.cpp
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <objbase.h>
#include <prism.h>
#include "Speech.h"
#include "SpeechQueue.h"
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace bg3se::speech {
namespace {

struct PrismApi {
    HMODULE Module{};
#define PRISM_FUNCTION(name) decltype(&prism_##name) name{};
    PRISM_FUNCTION(init)
    PRISM_FUNCTION(shutdown)
    PRISM_FUNCTION(registry_create_best)
    PRISM_FUNCTION(backend_free)
    PRISM_FUNCTION(backend_name)
    PRISM_FUNCTION(backend_get_features)
    PRISM_FUNCTION(backend_speak)
    PRISM_FUNCTION(backend_braille)
    PRISM_FUNCTION(backend_output)
    PRISM_FUNCTION(backend_stop)
    PRISM_FUNCTION(error_string)
#undef PRISM_FUNCTION

    bool Load(std::wstring const& path)
    {
        Module = LoadLibraryExW(path.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!Module) return false;
#define PRISM_FUNCTION(name) name = reinterpret_cast<decltype(name)>(GetProcAddress(Module, "prism_" #name)); if (!name) return false;
        PRISM_FUNCTION(init)
        PRISM_FUNCTION(shutdown)
        PRISM_FUNCTION(registry_create_best)
        PRISM_FUNCTION(backend_free)
        PRISM_FUNCTION(backend_name)
        PRISM_FUNCTION(backend_get_features)
        PRISM_FUNCTION(backend_speak)
        PRISM_FUNCTION(backend_braille)
        PRISM_FUNCTION(backend_output)
        PRISM_FUNCTION(backend_stop)
        PRISM_FUNCTION(error_string)
#undef PRISM_FUNCTION
        return true;
    }
    ~PrismApi() { if (Module) FreeLibrary(Module); }
};

class Service {
public:
    bool Submit(Command command)
    {
        std::lock_guard lock(mutex_);
        if (closing_) return false;
        if (!worker_.joinable()) {
            // Stop on an unused service must not start speech during loading.
            if (command.Type == CommandType::Stop) return true;
            state_ = "initializing";
            try { worker_ = std::thread([this] { Run(); }); }
            catch (std::exception const& e) { state_ = "error"; error_ = e.what(); return false; }
        }
        if (!queue_.Push(std::move(command))) return false;
        changed_.notify_one();
        return true;
    }

    Status Snapshot()
    {
        std::lock_guard lock(mutex_);
        return {state_, backend_, error_, queue_.Size()};
    }

    void Close()
    {
        {
            std::lock_guard lock(mutex_);
            closing_ = true;
            queue_.Clear();
        }
        changed_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

private:
    void StatusChanged(std::string state, std::string backend = {}, std::string error = {})
    {
        std::lock_guard lock(mutex_);
        state_ = std::move(state);
        backend_ = std::move(backend);
        error_ = std::move(error);
        if (!error_.empty()) {
            auto message = "[BG3Access Speech] " + error_ + "\n";
            OutputDebugStringA(message.c_str());
        }
    }

    static std::wstring LibraryPath()
    {
        HMODULE owner{};
        // The runtime and worker have process lifetime; don't permit a manual unload
        // while the worker owns callbacks. Normal Exit joins before DLL detach.
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&LibraryPath), &owner)) return {};
        std::wstring path(32768, L'\0');
        auto length = GetModuleFileNameW(owner, path.data(), static_cast<DWORD>(path.size()));
        if (!length || length >= path.size()) return {};
        path.resize(length);
        path.resize(path.find_last_of(L"\\/") + 1);
        return path + L"prism.dll";
    }

    void Run()
    {
        // Prism's COM backends and all their calls stay on this apartment/thread.
        auto comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            PrismApi api;
            auto path = LibraryPath();
            bool loaded = !path.empty() && api.Load(path);
            PrismContext* context = loaded ? api.init(nullptr) : nullptr;
            PrismBackend* backend{};
            std::string backendName;
            uint64_t features{};
            bool brailleReported{}; // Log a missing display once per backend selection.
            auto discardBackend = [&] {
                if (backend) {
                    (void)api.backend_stop(backend);
                    api.backend_free(backend);
                    backend = nullptr;
                }
            };
            if (!loaded) StatusChanged("error", {}, "Cannot load the matching prism.dll next to BG3ScriptExtender.dll (Win32 " + std::to_string(GetLastError()) + ")");
            else if (!context) StatusChanged("error", {}, "prism_init failed");

            for (;;) {
                Command command;
                {
                    std::unique_lock lock(mutex_);
                    changed_.wait(lock, [&] { return closing_ || queue_.Size() != 0; });
                    if (closing_) break;
                    queue_.Pop(command);
                }
                if (command.Type == CommandType::Stop) {
                    if (backend) {
                        auto result = api.backend_stop(backend);
                        if (result != PRISM_OK) StatusChanged("error", backendName, api.error_string(result));
                    }
                    continue;
                }
                if (!context) continue;
                if (command.Type == CommandType::Refresh) discardBackend();
                if (!backend) {
                    backend = api.registry_create_best(context); // Already initialized by Prism.
                    if (!backend) { StatusChanged("error", {}, "No speech backend could initialize"); continue; }
                    backendName = api.backend_name(backend);
                    features = api.backend_get_features(backend);
                    brailleReported = false;
                    StatusChanged("ready", backendName);
                }
                if (command.Type == CommandType::Refresh) continue;
                // Prism's output() speaks and then brailles, and it returns the braille
                // error after the speech has started. ZDSR's Braille() fails whenever no
                // display is connected, so every utterance was treated as a backend failure
                // and cut off by the stop in discardBackend(). Speech alone decides the
                // backend's health; braille is sent where output() sent it, as best effort.
                auto const text = command.Text.c_str();
                bool const output = (features & PRISM_BACKEND_SUPPORTS_OUTPUT) != 0;
                bool const speak = (features & PRISM_BACKEND_SUPPORTS_SPEAK) != 0;
                auto const result = output && !speak
                    ? api.backend_output(backend, text, command.Interrupt)
                    : api.backend_speak(backend, text, command.Interrupt);
                if (result != PRISM_OK) {
                    StatusChanged("error", backendName, api.error_string(result));
                    discardBackend(); // Allow recovery / backend reselection on the next request.
                    continue;
                }
                if (output && speak && (features & PRISM_BACKEND_SUPPORTS_BRAILLE)) {
                    auto const braille = api.backend_braille(backend, text);
                    if (braille != PRISM_OK && !brailleReported) {
                        brailleReported = true;
                        auto const message = "[BG3Access Speech] " + backendName + " braille unavailable: "
                            + api.error_string(braille) + "\n";
                        OutputDebugStringA(message.c_str());
                    }
                }
            }
            discardBackend();
            if (context) api.shutdown(context);
        }
        if (SUCCEEDED(comResult)) CoUninitialize();
        StatusChanged("stopped");
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    Queue queue_;
    std::thread worker_;
    bool closing_{};
    std::string state_{"idle"};
    std::string backend_;
    std::string error_;
};

Service& GetService()
{
    // Avoid joining threads or releasing COM/Prism in static destruction/DllMain.
    // The normal game Exit transition performs explicit cleanup.
    static auto* service = new Service();
    return *service;
}
}

bool Speak(std::string_view text, bool interrupt)
{
    if (text.empty() || text.size() > 65536 || text.find('\0') != std::string_view::npos) return false;
    return GetService().Submit({CommandType::Speak, std::string(text), interrupt});
}
void Stop() { GetService().Submit({CommandType::Stop, {}}); }
void Refresh() { GetService().Submit({CommandType::Refresh, {}}); }
Status GetStatus() { return GetService().Snapshot(); }
void Shutdown() { GetService().Close(); }

}
#endif
