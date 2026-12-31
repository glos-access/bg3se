#pragma once
#include "NavigationAudio.h"
#include <array>
#include <atomic>

namespace bg3se::navigation::audio {

// One serialized control side and one device callback. Each ring slot carries a
// new voice to the callback and takes the displaced clip back to the producer.
// Only the producer overwrites shared_ptrs, so freeing a WAV never stalls audio.
class Mixer {
public:
    static constexpr int LoopCount = 8;
    static constexpr int Shot = -1;
    static constexpr int64_t LeaseMs = 500;

    unsigned Renew(bool active, int64_t now) {
        auto previous = deadline_.load();
        if (previous && (!active || previous <= now)) {
            if (previous <= now) ++expiries_;
            ++generation_;
        }
        deadline_.store(active ? now + LeaseMs : 0);
        return generation_.load();
    }

    void Invalidate() { ++generation_; }
    bool Active(int64_t now) const { return deadline_.load() > now; }
    unsigned Expiries() const { return expiries_.load(); }
    unsigned Dropped() const { return dropped_.load(); }

    bool Submit(int slot, Voice voice, int64_t now) {
        if (slot < Shot || slot >= LoopCount || !Active(now)) return false;
        auto write = write_.load(std::memory_order_relaxed);
        if (write - read_.load(std::memory_order_acquire) == commands_.size()) {
            ++dropped_;
            return false;
        }
        commands_[write % commands_.size()] = {std::move(voice), slot, generation_.load(), now};
        write_.store(write + 1, std::memory_order_release);
        return true;
    }

    // Consume a bounded snapshot. Later changes are picked up on the next callback.
    void Render(float* stereo, size_t frames, int64_t now) {
        std::fill_n(stereo, frames * 2, 0.f);
        auto end = write_.load(std::memory_order_acquire);
        bool active = Active(now);
        auto generation = generation_.load();
        if (generation != renderedGeneration_) {
            for (auto& voice : loops_) voice.Gain = 0;
            for (auto& voice : shots_) voice.Gain = 0;
            renderedGeneration_ = generation;
        }
        auto read = read_.load(std::memory_order_relaxed);
        while (read != end) {
            auto& cmd = commands_[read++ % commands_.size()];
            if (!active || cmd.Generation != generation) continue;
            if (cmd.Slot == Shot) {
                if (now - cmd.At >= LeaseMs) { ++dropped_; continue; }
                // Use a free slot first, otherwise replace the oldest live cue.
                size_t index = 0;
                for (size_t i = 0; i < shots_.size(); ++i) {
                    if (shots_[i].Gain <= 0) { index = i; break; }
                    if (order_[i] < order_[index]) index = i;
                }
                if (shots_[index].Gain > 0) ++dropped_;
                order_[index] = ++sequence_;
                std::swap(shots_[index], cmd.Value);
            } else {
                auto& voice = loops_[cmd.Slot];
                if (voice.Sound == cmd.Value.Sound) {
                    cmd.Value.Position = voice.Position;
                    cmd.Value.Phase = voice.Phase;
                }
                std::swap(voice, cmd.Value);
            }
        }
        read_.store(read, std::memory_order_release);
        if (!active) return;
        for (auto& voice : loops_) if (voice.Gain > 0) Mix(voice, stereo, frames);
        for (auto& voice : shots_)
            if (voice.Gain > 0 && !Mix(voice, stereo, frames)) voice.Gain = 0;
        for (size_t i = 0; i < frames * 2; ++i)
            stereo[i] = std::clamp(stereo[i], -0.95f, 0.95f);
    }

private:
    struct Command { Voice Value; int Slot; unsigned Generation; int64_t At; };
    std::array<Command, 128> commands_{};
    std::atomic<size_t> read_{}, write_{};
    std::atomic<int64_t> deadline_{};
    std::atomic<unsigned> generation_{}, expiries_{}, dropped_{};

    // Callback-owned, including between successive device instances.
    unsigned renderedGeneration_{};
    std::array<Voice, LoopCount> loops_{};
    std::array<Voice, 24> shots_{};
    std::array<uint64_t, 24> order_{};
    uint64_t sequence_{};
};
}
