#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace Noesis { class BaseObject; }

namespace bg3se::graph {

// SDL capture contains no Lua or game objects. The client update renews a short
// lease; a failed/reloaded script cannot leave a permanent keyboard grab.
class Input {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Keys = std::array<bool, 512>;
    // Text is the letter the key types in the player's keyboard layout, when the graph asked
    // for typed letters and took the key for its letter; 0 for a key it owns by position.
    struct Event { std::string Context; int Key; bool Shift; bool Ctrl; char32_t Text{}; };
    static constexpr auto Lease = std::chrono::milliseconds(500);
    static constexpr size_t Capacity = 32;

    bool Publish(std::string context, Keys keys, Time now = Clock::now()) {
        return Publish(std::move(context), keys, Keys{}, now);
    }
    // ctrlKeys are the keys the graph also owns with Ctrl held (zone jumps).
    // Every other Ctrl, Alt or GUI chord still belongs to BG3.
    bool Publish(std::string context, Keys keys, Keys ctrlKeys, Time now = Clock::now()) {
        return Publish(std::move(context), keys, ctrlKeys, false, now);
    }
    // text: the graph also takes every key that types a letter (a search by typing). A key that
    // types none in the player's layout, and every Ctrl, Alt or GUI chord, still belongs to BG3.
    bool Publish(std::string context, Keys keys, Keys ctrlKeys, bool text, Time now = Clock::now()) {
        std::lock_guard lock(mutex_);
        Expire(now);
        if (!focused_ || !keyboardMode_) return false;
        if (context != context_ || text != text_) {
            queue_.clear();
            ++generation_;
            context_ = std::move(context);
            keys_ = keys;
            ctrlKeys_ = ctrlKeys;
            text_ = text;
        } else if (keys != keys_ || ctrlKeys != ctrlKeys_) {
            // A key queued under the old set must not act under the new one (the difficulty's
            // arrows). A typed letter on the same screen is still a letter: a search that begins
            // or ends changes the owned keys (Escape, Backspace), and the letters typed after
            // the first stay queued.
            queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                [](Event const& event) { return event.Text == 0; }), queue_.end());
            ++generation_;
            keys_ = keys;
            ctrlKeys_ = ctrlKeys;
        }
        deadline_ = now + Lease;
        return !context_.empty();
    }

    void Reset() {
        std::lock_guard lock(mutex_);
        Clear(); // retain pressed-key ownership until the matching release
    }

    void WindowFocus(bool focused) {
        std::lock_guard lock(mutex_);
        focused_ = focused;
        Clear();
        down_.fill(false);
        captured_.fill(false);
    }

    void ControllerInput() {
        std::lock_guard lock(mutex_);
        keyboardMode_ = false;
        Clear();
    }
    bool KeyboardMode() {
        std::lock_guard lock(mutex_);
        return keyboardMode_;
    }
    bool Available() {
        std::lock_guard lock(mutex_);
        return focused_ && keyboardMode_;
    }
    bool Focused() {
        std::lock_guard lock(mutex_);
        return focused_;
    }

    // The graph asked for typed letters: the caller then says which letter each press types.
    bool WantsText(Time now = Clock::now()) {
        std::lock_guard lock(mutex_);
        Expire(now);
        return text_ && focused_ && !context_.empty();
    }

    bool Process(int key, bool pressed, bool repeat, bool shift, bool ctrl, bool otherModifier,
        Time now = Clock::now()) {
        return Process(key, pressed, repeat, shift, ctrl, otherModifier, char32_t{}, now);
    }
    // typed: the letter this press types in the player's layout, or 0.
    bool Process(int key, bool pressed, bool repeat, bool shift, bool ctrl, bool otherModifier,
        char32_t typed, Time now = Clock::now()) {
        std::lock_guard lock(mutex_);
        Expire(now);
        if (key < 0 || key >= static_cast<int>(keys_.size())) return false;
        if (!pressed) {
            bool consume = captured_[key];
            down_[key] = captured_[key] = false;
            return consume;
        }
        bool alreadyDown = down_[key];
        down_[key] = true;
        if (!alreadyDown && !repeat && !ctrl && !otherModifier
            && (Repeatable(key) || key == 40 || key == 43 || key == 44 || key == 88))
            keyboardMode_ = true;
        if (alreadyDown || repeat) {
            // Never capture a repeat of a key whose initial press went to BG3.
            if (!captured_[key]) return false;
            if (!context_.empty() && heldGeneration_[key] == generation_
                && Owned(key, ctrl) && !otherModifier && Repeatable(key))
                Enqueue(key, shift, ctrl);
            return true;
        }
        if (!focused_ || context_.empty() || otherModifier) return false;
        // A key owned by its position keeps that meaning; a letter is taken only where the
        // graph asked for letters, and never with Ctrl.
        bool owned = Owned(key, ctrl);
        bool letter = !owned && text_ && typed != 0 && !ctrl;
        if (!owned && !letter) return false;
        captured_[key] = true;
        heldGeneration_[key] = generation_;
        Enqueue(key, shift, ctrl, letter ? typed : char32_t{});
        return true;
    }

    std::optional<Event> Poll(Time now = Clock::now()) {
        std::lock_guard lock(mutex_);
        Expire(now);
        if (queue_.empty()) return {};
        auto result = std::move(queue_.front());
        queue_.pop_front();
        return result;
    }

private:
    static bool Repeatable(int key) { return key >= 79 && key <= 82; } // SDL arrows
    bool Owned(int key, bool ctrl) const { return ctrl ? ctrlKeys_[key] : keys_[key]; }
    void Enqueue(int key, bool shift, bool ctrl, char32_t text = {}) {
        if (queue_.size() == Capacity) {
            // Cancel the whole burst, including actions; never replay a partial
            // navigation sequence followed by activation on the wrong control.
            Clear();
            return;
        }
        queue_.push_back({context_, key, shift, ctrl, text});
    }
    void Clear() { ++generation_; context_.clear(); keys_.fill(false); ctrlKeys_.fill(false); text_ = false; queue_.clear(); }
    void Expire(Time now) { if (!context_.empty() && now >= deadline_) Clear(); }
    std::mutex mutex_;
    std::string context_;
    Keys keys_{}, ctrlKeys_{}, down_{}, captured_{};
    std::array<uint64_t, 512> heldGeneration_{};
    uint64_t generation_{};
    std::deque<Event> queue_;
    Time deadline_{};
    bool focused_{true};
    bool keyboardMode_{true};
    bool text_{false};
};

inline Input& GetInput() { static Input input; return input; }
inline thread_local bool InClientUpdate = false;

// A UI element handed to Lua during the client update is held until the update ends. Every Lua
// reference made in the update expires by then, so none outlives what it points at. Without
// this an element pressed away in the middle of a callback was freed under Lua's feet: Escape
// twice on the game menu closed it inside the Resume press, the next read of an element of the
// old menu went into freed memory, and the game ended (2026-12-10).
void HoldHandedOut(Noesis::BaseObject const* object);
void ReleaseHandedOut();

// The game changes its interface on worker threads (the UI manager's frame update, under its own
// lock, NoesisUIManager::CS_), while the client update runs Lua on the main thread. Both ran at
// once: eight times in one session, once right on the press of "All eye colours", whose update
// tore down the colour rows the graph was walking and counting; a row was destroyed twice and the
// game ended (2026-12-11). From the first touch of the interface in the update until every
// element is let go, the update holds the game's lock, so its frame update waits as the game's
// own input path makes it wait.
bool LockInterface();
void UnlockInterface();
// After a bounded wait gave up, the rest of the update leaves the interface alone; cleared as it ends.
void ClearInterfaceBusy();

// Lets the interface lock go around a call into the game's input dispatch, whose listeners may
// wait on the UI manager's other lock while its frame update, holding that one, waits on this.
struct InterfaceUnlocked {
    bool wasLocked;
    InterfaceUnlocked();
    ~InterfaceUnlocked();
};

struct UpdateScope {
    bool previous{InClientUpdate};
    UpdateScope() { InClientUpdate = true; }
    ~UpdateScope()
    {
        InClientUpdate = previous;
        if (!previous) {
            ReleaseHandedOut();
            UnlockInterface();
            ClearInterfaceBusy();
        }
    }
};

}
