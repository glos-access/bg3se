#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace bg3se::navigation {
// Exact chords, not bare-key grabs. SDL owns neither Lua nor game pointers.
// Shift=1, Ctrl=2, Alt=4; an encoded chord is scancode + modifiers*512.
class Input {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Bindings = std::array<bool, 4096>;
    struct Event { std::string Context; int Chord; bool Repeat; };
    static constexpr auto Lease = std::chrono::milliseconds(500);
    static constexpr size_t Capacity = 96;
    bool Publish(std::string context, Bindings bindings, Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now);
        if (!focused_ || !keyboard_) return false;
        if (context != context_ || bindings != bindings_) {
            Clear(); context_ = std::move(context); bindings_ = bindings;
        }
        deadline_ = now + Lease;
        return !context_.empty();
    }
    void Reset() { std::lock_guard lock(mutex_); Clear(); }
    void WindowFocus(bool value) {
        std::lock_guard lock(mutex_); focused_ = value; Clear();
        down_.fill(false); captured_.fill(false);
    }
    void ControllerInput() { std::lock_guard lock(mutex_); keyboard_ = false; Clear(); }
    bool Available() { std::lock_guard lock(mutex_); return focused_ && keyboard_; }
    // Navigation audio needs only a focused window: the world layer is heard on the pad too.
    bool Focused() { std::lock_guard lock(mutex_); return focused_; }
    bool Process(int key, bool pressed, bool repeat, int modifiers, Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now); modifiers_ = modifiers;
        if (key < 0 || key >= 512) return false;
        if (!pressed) {
            bool consume = captured_[key]; down_[key] = captured_[key] = false; return consume;
        }
        bool wasDown = down_[key]; down_[key] = true;
        if (!wasDown && !repeat && key < 224) keyboard_ = true;
        int chord = key + modifiers * 512;
        if (wasDown || repeat) {
            if (!captured_[key]) return false;
            if (generation_[key] == serial_ && chord == chord_[key]
                && chord >= 0 && chord < 4096 && bindings_[chord]) Enqueue(chord, true);
            return true;
        }
        if (!focused_ || context_.empty() || chord < 0 || chord >= 4096 || !bindings_[chord]) return false;
        captured_[key] = true; generation_[key] = serial_; chord_[key] = chord;
        Enqueue(chord, false); return true;
    }
    std::optional<Event> Poll(Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now);
        if (queue_.empty()) return {};
        auto event = std::move(queue_.front()); queue_.pop_front(); return event;
    }
    std::vector<int> Held(Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now); std::vector<int> held;
        if (context_.empty()) return held;
        for (int key = 0; key < 512; ++key)
            if (down_[key] && captured_[key] && generation_[key] == serial_
                && modifiers_ >= 0 && modifiers_ < 8 && chord_[key] == key + modifiers_*512)
                held.push_back(chord_[key]);
        return held;
    }
private:
    void Clear() { ++serial_; context_.clear(); bindings_.fill(false); queue_.clear(); }
    void Expire(Time now) { if (!context_.empty() && now >= deadline_) Clear(); }
    void Enqueue(int chord, bool repeat) {
        if (queue_.size() >= Capacity) { Clear(); return; }
        queue_.push_back({context_, chord, repeat});
    }
    std::mutex mutex_;
    Bindings bindings_{};
    std::array<bool, 512> down_{}, captured_{};
    std::array<uint64_t, 512> generation_{};
    std::array<int, 512> chord_{};
    std::deque<Event> queue_;
    std::string context_;
    uint64_t serial_{};
    Time deadline_{};
    int modifiers_{};
    bool focused_{true}, keyboard_{true};
};
inline Input& GetInput() { static Input input; return input; }
}
