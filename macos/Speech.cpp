// Ext.Speech for macOS: the service of Extender/Client/Speech.cpp over Prism's Mac library, with a queue of its own,
// because VoiceOver has none (SpeechPacing.h).
#include <dlfcn.h>
#include <prism.h>
#include <Extender/Client/Speech.h>
#include <Extender/Client/SpeechQueue.h>
#include <macos/ConsoleSocket.h>
#include <macos/SpeechPacing.h>
#include <macos/VoiceOver.h>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <utility>

namespace bg3se::speech {
namespace {

#define PRISM_FUNCTIONS(X) X(init) X(shutdown) X(registry_create_best) X(backend_free) X(backend_name) \
    X(backend_get_features) X(backend_speak) X(backend_braille) X(backend_output) X(backend_stop) X(error_string)

struct PrismApi {
#define X(name) decltype(&prism_##name) name{};
    PRISM_FUNCTIONS(X)
#undef X

    bool Load(std::string& error)
    {
        Dl_info own{};
        dladdr((void const*)&GetStatus, &own);
        std::string path = own.dli_fname ? own.dli_fname : "";
        path.resize(path.find_last_of('/') + 1);
        auto module = dlopen((path + "libprism.dylib").c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!module) { error = std::string("Cannot load libprism.dylib next to the extender: ") + dlerror(); return false; }
#define X(name) name = reinterpret_cast<decltype(name)>(dlsym(module, "prism_" #name)); \
        if (!name) { error = "libprism.dylib has no prism_" #name; return false; }
        PRISM_FUNCTIONS(X)
#undef X
        return true;
    }
};

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

class Service {
public:
    bool Submit(Command command)
    {
        std::lock_guard lock(mutex_);
        if (closing_) return false;
        if (!started_) {
            // Stop on an unused service must not start speech during loading.
            if (command.Type == CommandType::Stop) return true;
            state_ = "initializing";
            started_ = true;
            // Detached: Prism's VoiceOver backend speaks on the main thread, so the main thread must
            // never wait for this worker, not even at exit.
            std::thread([this] { Run(); }).detach();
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

    void DropWaiting()
    {
        std::lock_guard lock(mutex_);
        while (auto next = queue_.Front()) {
            if (next->Type != CommandType::Speak || next->Interrupt) break;
            Command dropped;
            queue_.Pop(dropped);
        }
    }

    void Close()
    {
        std::lock_guard lock(mutex_);
        closing_ = true;
        queue_.Clear();
        changed_.notify_one();
    }

private:
    void StatusChanged(std::string state, std::string backend = {}, std::string error = {})
    {
        std::unique_lock lock(mutex_);
        auto news = error != error_ ? error : std::string();
        state_ = std::move(state);
        backend_ = std::move(backend);
        error_ = std::move(error);
        lock.unlock();
        if (!news.empty()) macos::SpeechNote(true, news);
    }

    // Whether the voice is still busy with the line before. Prism's own voice, without VoiceOver, keeps a queue itself.
    bool Busy()
    {
        if (test_) {
            if (testUntil_ > 0 && Now() >= testUntil_) { testUntil_ = 0; Ended("silent test"); }
            return testUntil_ > 0;
        }
        if (!paced_) return false;
        auto look = macos::LookAtVoiceOver();
        if (!look.Alive) { end_.Reset(); return false; }
        auto given = end_.Given();
        auto speaking = end_.Speaking(Now(), look.Running, look.Changes);
        if (given && !end_.Given()) Ended(end_.Reason());
        return speaking;
    }

    void Ended(char const* reason)
    {
        char text[160];
        snprintf(text, sizeof(text), "%d letters, %d line%s: %.2f s, %s (%.0f)", (int)letters_, (int)lines_, lines_ == 1 ? "" : "s",
            Now() - said_, reason, test_ ? 0 : end_.Middle());
        macos::SpeechNote(false, text);
    }

    // The next thing to do; lines that waited come joined. False when the game is leaving.
    bool Next(Command& command)
    {
        std::unique_lock lock(mutex_);
        for (;;) {
            if (closing_) return false;
            auto next = queue_.Front();
            // A key press, a stop: at once.
            if (next && (next->Type != CommandType::Speak || next->Interrupt)) break;
            if (!next && !end_.Given() && testUntil_ == 0) { changed_.wait(lock); continue; }
            lock.unlock();
            auto busy = Busy();
            lock.lock();
            next = queue_.Front();
            if (next && (!busy || next->Type != CommandType::Speak || next->Interrupt)) break;
            changed_.wait_for(lock, std::chrono::duration<double>(EndOfSpeech::Step));
        }
        queue_.Pop(command);
        lines_ = 1;
        if (command.Type != CommandType::Speak || command.Interrupt || !(paced_ || test_)) return true;
        for (auto next = queue_.Front(); next && next->Type == CommandType::Speak && !next->Interrupt; next = queue_.Front()) {
            Command more;
            queue_.Pop(more);
            Join(command.Text, more.Text);
            ++lines_;
        }
        return true;
    }

    // Letters, not bytes: a Russian one takes two.
    void Said(std::string const& text)
    {
        said_ = Now();
        letters_ = 0;
        for (auto c : text) letters_ += ((uint8_t)c & 0xc0) != 0x80;
    }

    void Silent() // the test mode: nothing is heard, the lines take the time they would
    {
        test_ = true;
        StatusChanged("ready", "test");
        for (Command command; Next(command);) {
            testUntil_ = 0;
            if (command.Type != CommandType::Speak) continue;
            Said(command.Text);
            testUntil_ = said_ + 0.2 + (double)letters_ * 0.05;
            if (lines_ > 1) macos::SpeechNote(false, "joined: " + command.Text);
        }
        StatusChanged("stopped");
    }

    void Run()
    {
        pthread_setname_np("BG3Access speech");
        if (macos::TestMode()) return Silent();
        PrismApi api;
        std::string failure;
        bool loaded = api.Load(failure);
        PrismContext* context = loaded ? api.init(nullptr) : nullptr;
        PrismBackend* backend{};
        std::string backendName;
        uint64_t features{};
        auto discardBackend = [&] {
            if (backend) {
                (void)api.backend_stop(backend);
                api.backend_free(backend);
                backend = nullptr;
            }
            end_.Reset();
        };
        if (!loaded) StatusChanged("error", {}, failure);
        else if (!context) StatusChanged("error", {}, "prism_init failed");

        for (Command command; Next(command);) {
            if (command.Type == CommandType::Stop) {
                end_.Reset();
                if (backend) {
                    auto result = api.backend_stop(backend);
                    if (result != PRISM_OK) StatusChanged("error", backendName, api.error_string(result));
                }
                continue;
            }
            if (!context) continue;
            if (command.Type == CommandType::Refresh) discardBackend();
            auto const whole = WholeCharacters(command.Text);
            if (whole.size() != command.Text.size()) macos::SpeechNote(true, "a line with broken characters, spoken without them: " + whole);
            if (command.Type == CommandType::Speak && whole.empty()) continue;
            // A second try: VoiceOver may have been switched off or on since the last line, and this one shall be heard too.
            for (int attempt = 0; attempt < 2; ++attempt) {
                if (!backend) {
                    backend = api.registry_create_best(context); // Already initialized by Prism.
                    if (!backend) { StatusChanged("error", {}, "No speech backend could initialize"); break; }
                    backendName = api.backend_name(backend);
                    features = api.backend_get_features(backend);
                    paced_ = backendName.starts_with("VoiceOver");
                    StatusChanged("ready", backendName);
                }
                if (command.Type == CommandType::Refresh) break;
                // As on Windows: speech alone decides the backend's health, braille is best effort.
                auto const text = whole.c_str();
                bool const output = (features & PRISM_BACKEND_SUPPORTS_OUTPUT) != 0;
                bool const speak = (features & PRISM_BACKEND_SUPPORTS_SPEAK) != 0;
                // What waited has waited long enough by now: with VoiceOver every line is the only one.
                bool const interrupt = command.Interrupt || paced_;
                auto const result = output && !speak
                    ? api.backend_output(backend, text, interrupt)
                    : api.backend_speak(backend, text, interrupt);
                if (result != PRISM_OK) {
                    StatusChanged("error", backendName, api.error_string(result));
                    discardBackend(); // Allow recovery / backend reselection.
                    continue;
                }
                Said(whole);
                if (paced_) end_.Begin(said_, letters_);
                if (output && speak && (features & PRISM_BACKEND_SUPPORTS_BRAILLE)) (void)api.backend_braille(backend, text);
                break;
            }
        }
        // The game is leaving: the process ends with everything Prism holds.
        StatusChanged("stopped");
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    Queue queue_;
    bool started_{};
    bool closing_{};
    std::string state_{"idle"};
    std::string backend_;
    std::string error_;
    // The worker's own.
    EndOfSpeech end_;
    bool paced_{};
    bool test_{};
    double testUntil_{};
    double said_{};
    size_t letters_{};
    size_t lines_{};
};

Service& GetService()
{
    static auto* service = new Service(); // never destroyed: the worker outlives static destruction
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
void DropWaiting() { GetService().DropWaiting(); }
Status GetStatus() { return GetService().Snapshot(); }
void Shutdown() { GetService().Close(); }

}
