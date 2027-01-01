#include "NavigationMixer.h"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_GENERATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#ifdef BG3ACCESS_AUDIO_TEST
#define MA_ENABLE_NULL
#else
#define MA_ENABLE_WASAPI
#define MA_ENABLE_WINMM
#endif
#define MINIAUDIO_IMPLEMENTATION
#include <External/miniaudio/miniaudio.h>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace bg3se::navigation::audio {
namespace {
using namespace std::chrono_literals;

int64_t Now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

class Engine {
public:
    bool Submit(int slot, Voice voice) {
        if (!std::isfinite(voice.Gain) || !std::isfinite(voice.Pan)
            || !std::isfinite(voice.Pitch) || !std::isfinite(voice.Frequency)) return false;
        std::lock_guard lock(control_);
        auto now = Now();
        if (!mixer_.Active(now)) return false;
        if (!worker_.joinable()) {
            if (voice.Gain <= 0) return true;
            worker_ = std::jthread([this](std::stop_token stop) { Run(stop); });
        }
        return mixer_.Submit(slot, std::move(voice), now);
    }

    unsigned Renew(bool active) {
        std::lock_guard lock(control_);
        return mixer_.Renew(active, Now());
    }

    void Close() {
        std::lock_guard lock(control_);
        mixer_.Renew(false, Now());
        if (worker_.joinable()) {
            worker_.request_stop();
            worker_.join();
        }
    }

    ~Engine() { Close(); }
    bool Running() const { return running_.load(); }
    int Error() const { return error_.load(); }
    Diagnostics Status() {
        std::lock_guard lock(infoLock_);
        auto result = info_;
        result.Callbacks = callbacks_.load();
        result.MaxGapMs = maxGap_.load();
        result.Reroutes = reroutes_.load();
        result.Expiries = mixer_.Expiries();
        result.Dropped = mixer_.Dropped();
        return result;
    }

private:
    static void Render(ma_device* device, void* output, void const*, ma_uint32 frames) {
        auto& self = *static_cast<Engine*>(device->pUserData);
        auto now = Now();
        auto previous = self.lastCallback_.exchange(now);
        if (previous && now - previous > self.maxGap_.load())
            self.maxGap_.store(static_cast<unsigned>(now - previous));
        ++self.callbacks_;
        self.mixer_.Render(static_cast<float*>(output), frames, now);
    }

    static void Notify(ma_device_notification const* event) {
        auto& self = *static_cast<Engine*>(event->pDevice->pUserData);
        if (event->type == ma_device_notification_type_stopped) self.stopped_.store(true);
        if (event->type == ma_device_notification_type_rerouted) ++self.reroutes_;
    }

    void Describe(ma_device& device, ma_backend backend) {
        char name[256]{};
        ma_device_get_name(&device, ma_device_type_playback, name, sizeof(name), nullptr);
        std::lock_guard lock(infoLock_);
        info_.Backend = ma_get_backend_name(backend);
        info_.Device = name;
        info_.Rate = device.playback.internalSampleRate;
        info_.Period = device.playback.internalPeriodSizeInFrames;
    }

    void Failed(ma_result result) {
        error_.store(result);
        std::lock_guard lock(infoLock_);
        info_.LastError = result;
    }

    // Only this thread opens, restarts or closes devices. It never feeds samples.
    void Run(std::stop_token stop) {
        auto config = ma_device_config_init(ma_device_type_playback);
        config.playback.format = ma_format_f32;
        config.playback.channels = 2;
        config.playback.shareMode = ma_share_mode_shared;
        config.sampleRate = Rate;
        config.noFixedSizedCallback = MA_TRUE;
        config.wasapi.noAutoConvertSRC = MA_TRUE; // Convert from our 24 kHz mix to the endpoint rate.
        config.wasapi.usage = ma_wasapi_usage_games;
        config.dataCallback = Render;
        config.notificationCallback = Notify;
        config.pUserData = this;
#ifdef BG3ACCESS_AUDIO_TEST
        constexpr ma_backend backends[] = {ma_backend_null};
#else
        constexpr ma_backend backends[] = {ma_backend_wasapi, ma_backend_winmm};
#endif
        while (!stop.stop_requested()) {
            if (!mixer_.Active(Now())) {
                std::this_thread::sleep_for(50ms);
                continue;
            }
            for (auto backend : backends) {
                if (stop.stop_requested()) return;
                ma_device device{};
                stopped_.store(false);
                auto result = ma_device_init_ex(&backend, 1, nullptr, &config, &device);
                if (result != MA_SUCCESS) { Failed(result); continue; }
                auto routes = reroutes_.load();
                Describe(device, backend);
                lastCallback_.store(0);
                result = ma_device_start(&device);
                if (result != MA_SUCCESS) {
                    Failed(result);
                    ma_device_uninit(&device);
                    continue;
                }
                auto started = Now();
                error_.store(0);
                running_.store(true);
                while (!stop.stop_requested() && !stopped_.load()) {
                    auto last = lastCallback_.load();
                    if (Now() - (last ? last : started) > 2000) break;
                    if (routes != reroutes_.load()) {
                        routes = reroutes_.load();
                        Describe(device, backend);
                    }
                    std::this_thread::sleep_for(50ms);
                }
                running_.store(false);
                bool stopped = stopped_.load();
                ma_device_uninit(&device);
                if (stop.stop_requested()) return;
                Failed(stopped ? MA_DEVICE_NOT_STARTED : MA_TIMEOUT);
                mixer_.Invalidate();
                std::lock_guard lock(infoLock_);
                ++info_.Restarts;
                break;
            }
            // Avoid spinning on missing or unplugged devices.
            for (int i = 0; i < 20 && !stop.stop_requested(); ++i)
                std::this_thread::sleep_for(50ms);
        }
    }

    Mixer mixer_;
    std::mutex control_, infoLock_;
    Diagnostics info_;
    std::atomic<int64_t> lastCallback_{};
    std::atomic<unsigned> callbacks_{}, maxGap_{}, reroutes_{};
    std::atomic<int> error_{};
    std::atomic<bool> running_{}, stopped_{};
    std::jthread worker_;
};

Engine& GetEngine() { static Engine engine; return engine; }
std::shared_ptr<Clip> Cached(std::string_view bytes) {
    // Lua calls on the update thread; the mixer retains shared clips, not this cache.
    static std::unordered_map<std::string,std::shared_ptr<Clip>> cache;
    auto key=std::string(bytes);
    auto it=cache.find(key); if(it!=cache.end()) return it->second;
    auto clip=Decode(bytes); if(!clip) return {};
    if(cache.size()>=64) cache.clear();
    cache.emplace(std::move(key),clip); return clip;
}
}

bool Play(std::string_view bytes, float gain, float pan, float pitch) {
    Voice voice;
    voice.Sound = Cached(bytes);
    voice.Gain = gain; voice.Pan = pan; voice.Pitch = pitch;
    return voice.Sound && GetEngine().Submit(Mixer::Shot, std::move(voice));
}
bool Tone(int slot, float frequency, float gain, float pan) {
    if (slot < 0 || slot >= Mixer::LoopCount) return false;
    Voice voice;
    voice.Frequency = frequency; voice.Gain = gain; voice.Pan = pan;
    return GetEngine().Submit(slot, std::move(voice));
}
bool Loop(int slot, std::string_view bytes, float gain, float pan, float pitch) {
    if (slot < 0 || slot >= Mixer::LoopCount) return false;
    Voice voice;
    voice.Sound = Cached(bytes); voice.Loop = true;
    voice.Gain = gain; voice.Pan = pan; voice.Pitch = pitch;
    return voice.Sound && GetEngine().Submit(slot, std::move(voice));
}
unsigned Renew(bool active) { return GetEngine().Renew(active); }
void Stop() { Renew(false); }
void Shutdown() { GetEngine().Close(); }
bool Running() { return GetEngine().Running(); }
int Error() { return GetEngine().Error(); }
Diagnostics GetDiagnostics() { return GetEngine().Status(); }
}
