#pragma once
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

namespace bg3se::pad {
// Pad chords, owned the way the keyboard tables own keys: SDL holds no Lua or
// game objects, the client update renews a short lease, a captured release stays
// consumed. A chord is a held modifier (any button published as one) plus a
// button; a bare owned button has no modifier. Encoded chord: button +
// (modifier + 1) * 32, so modifier part 0 means bare.
// A modifier's press is held back. Released with no chord, it is replayed to
// the game as a press and, ReplayHold later, a release, unless the context
// binds the modifier alone: then the lone tap is the layer's command. Every press while a
// modifier is down belongs to the layer, bound or not, so a chord button can
// never reach the game (Y must not end the turn), even after the context ended.
// Left stick flicks: while the held modifier has a flick bound, the left stick is the
// layer's and the game is shown it centred. A push out past FlickOut that comes back
// inside FlickIn is one flick, given when the stick comes back, in the direction it was
// pushed furthest (SDL sends x and y apart, so a diagonal passes a straight direction on
// its way back). Held out, it repeats as a held key does on the keyboard's step cursor, in
// the direction it points now: the first after FlickDelay, then one every FlickEvery, and
// nothing more when it comes back. Its chord's button is virtual: FlickFirst plus one of
// eight directions, clockwise from up. A stick already pushed when the modifier went down must come back to
// the middle first, so a walk interrupted by the modifier is not a flick. The game is shown the
// stick centred the moment the modifier takes it, so that walk stops at once, and shown where
// it really is the moment the hold ends (TakeStick), not at the stick's next movement.
// Triggers: SDL sends them as axes, so each is a virtual button, TriggerFirst for the left and
// one more for the right, pressed once pulled past TriggerDown and released once back under
// TriggerUp. They then take part in chords like any button. A trigger the layer captured is
// shown to the game at rest until it is back near rest (TriggerRest), so the game never sees a
// pull that made a chord, nor the tail of its release.
// Both triggers together are one more virtual button, TriggerPair, bare or under a held modifier.
// Nothing is held back for it: the second trigger pulled while the first is still down makes
// the pair, and from the moment both are off rest both are shown to the game at rest, until
// each is back at rest. A first trigger pulled alone stays the game's until the second moves.
// Under a held modifier whose context binds the pair, a trigger's own chord is given when the
// trigger comes back without the other, so the pair is never also the single chord.
class Input {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    static constexpr int Buttons = 32;
    static constexpr int Chords = Buttons * (Buttons + 1);
    using Bindings = std::array<bool, Chords>;
    struct Event { std::string Context; int Chord; };
    struct Replay { int Button; bool Pressed; int Which; Time Due; };
    struct Stick { int X; int Y; int Which; };
    enum class Action { Pass, Consume, Replay };
    static constexpr auto Lease = std::chrono::milliseconds(500);
    static constexpr auto ReplayHold = std::chrono::milliseconds(80);
    static constexpr size_t Capacity = 32;
    static constexpr size_t ReplayCapacity = 8;
    static constexpr int Chord(int button, int modifier = -1) { return button + (modifier + 1) * Buttons; }
    static constexpr int FlickFirst = 24, Directions = 8;
    static constexpr int FlickOut = 16000, FlickIn = 8000;
    static constexpr auto FlickDelay = std::chrono::milliseconds(350);
    static constexpr auto FlickEvery = std::chrono::milliseconds(100);
    static constexpr int TriggerFirst = 22, TriggerDown = 16000, TriggerUp = 8000, TriggerRest = 1000;
    static constexpr bool IsTrigger(int button) { return button == TriggerFirst || button == TriggerFirst + 1; }
    static constexpr int TriggerPair = 21;

    bool Publish(std::string context, Bindings bindings, Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now);
        if (!focused_ || !enabled_) return false;
        if (context != context_ || bindings != bindings_) {
            Clear(); context_ = std::move(context); bindings_ = bindings;
            // A trigger is never a modifier: its lone tap could not be replayed as a button.
            for (int chord = Buttons; chord < Chords; ++chord)
                if (bindings_[chord] && !IsTrigger(chord / Buttons - 1)) modifiers_[chord / Buttons - 1] = true;
            // A chord's command often publishes a new context while its modifier is still
            // down. A context that still holds that modifier keeps the hold, so the next
            // chord and the stick under it work; any other context leaves it swallowed.
            if (held_ >= 0 && modifiers_[held_]) holdSerial_ = serial_;
        }
        deadline_ = now + Lease;
        Sync();
        return !context_.empty();
    }
    void Reset() { std::lock_guard lock(mutex_); Clear(); Sync(); }
    // The off switch: everything passes to the game while it is off.
    void SetEnabled(bool enabled) { std::lock_guard lock(mutex_); enabled_ = enabled; Clear(); Sync(); }
    bool Enabled() { std::lock_guard lock(mutex_); return enabled_; }
    bool Available() { std::lock_guard lock(mutex_); return focused_ && enabled_; }
    // A live, unexpired context: the layer is acting for a pad player right now.
    bool Owned(Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now); return focused_ && !context_.empty();
    }
    void WindowFocus(bool focused) { std::lock_guard lock(mutex_); focused_ = focused; Forget(); }
    // A removed controller sends no releases; nothing it held may stay captured.
    void Disconnect() { std::lock_guard lock(mutex_); Forget(); }

    // Give the game a press and release of a button it never saw, such as its own
    // d-pad up (Jump) from a chord. Sent the way a lone modifier tap is replayed.
    bool Tap(int button, Time now = Clock::now()) {
        std::lock_guard lock(mutex_);
        if (button < 0 || button >= Buttons || replay_.size() + 2 > ReplayCapacity) return false;
        replay_.push_back({button, true, which_, now});
        replay_.push_back({button, false, which_, now + ReplayHold});
        return true;
    }

    Action Process(int button, bool pressed, int which = 0, Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now);
        if (button < 0 || button >= Buttons) return Action::Pass;
        which_ = which;
        auto action = Handle(button, pressed, which, now);
        Sync();
        return action;
    }
    // An SDL left stick axis (0 x, 1 y; y grows downward). True: the game must see it centred.
    bool Axis(int axis, int value, Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now);
        if (axis != 0 && axis != 1) return false;
        stick_[axis] = value;
        Sync();
        if (!hidden_) { flick_ = -1; return false; }
        long long x = stick_[0], y = stick_[1], length = x * x + y * y;
        if (!ready_) { ready_ = length <= Square(FlickIn); return true; }
        if (length >= Square(FlickOut)) {
            if (flick_ < 0) { repeated_ = false; repeatAt_ = now + FlickDelay; peak_ = 0; }
            pointing_ = Direction(x, y);
            if (length > peak_) { peak_ = length; flick_ = pointing_; }
            used_ = true;
        } else if (flick_ >= 0 && length <= Square(FlickIn)) {
            int chord = Chord(FlickFirst + flick_, held_);
            flick_ = -1;
            if (!repeated_ && bindings_[chord]) Enqueue(chord);
        }
        return true;
    }
    // An SDL trigger axis (4 left, 5 right; 0 at rest, 32767 pulled fully). True: the game must
    // see it at rest.
    bool Trigger(int axis, int value, int which = 0, Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now);
        if (axis != 4 && axis != 5) return false;
        int button = TriggerFirst + axis - 4, index = axis - 4, other = 1 - index;
        triggerValue_[index] = value;
        bool hold = held_ >= 0 && holdSerial_ == serial_ && !context_.empty();
        // Under a live hold the trigger is the layer's from its first movement, as every button
        // pressed under a modifier is: a half pull must not reach the game either.
        if (hold && value > TriggerRest) triggerHidden_[index] = true;
        int pair = Chord(TriggerPair, hold ? held_ : -1);
        bool pairBound = focused_ && !context_.empty() && bindings_[pair];
        if (pairBound && value > TriggerRest && triggerValue_[other] > TriggerRest) triggerHidden_ = {true, true};
        bool pressed = down_[button] ? value > TriggerUp : value >= TriggerDown;
        if (pressed != down_[button]) {
            which_ = which;
            if (pressed && pairBound && down_[TriggerFirst + other] && !pairTaken_) {
                down_[button] = captured_[button] = captured_[TriggerFirst + other] = true;
                if (hold) used_ = true;
                pairTaken_ = true; pending_ = {-1, -1};
                Enqueue(pair);
            } else if (pressed) {
                if (Handle(button, true, which, now) != Action::Pass) triggerHidden_[index] = true;
                // The chord this pull made under the hold waits for the trigger to come back alone.
                if (hold && bindings_[pair] && !queue_.empty() && queue_.back().Chord == Chord(button, held_)) {
                    pending_[index] = queue_.back().Chord; queue_.pop_back();
                }
            } else {
                Handle(button, false, which, now);
                if (pending_[index] >= 0 && !pairTaken_ && !context_.empty()) Enqueue(pending_[index]);
                pending_[index] = -1;
                if (!down_[TriggerFirst] && !down_[TriggerFirst + 1]) pairTaken_ = false;
            }
            Sync();
        }
        bool hide = triggerHidden_[index];
        if (hide && !down_[button] && value <= TriggerRest) triggerHidden_[index] = false;
        return hide;
    }
    std::optional<Event> Poll(Time now = Clock::now()) {
        std::lock_guard lock(mutex_); Expire(now);
        // A stick held out sends no events: its repeats are counted here, where the layer asks.
        if (flick_ >= 0 && held_ >= 0 && holdSerial_ == serial_ && !context_.empty() && now >= repeatAt_) {
            int chord = Chord(FlickFirst + pointing_, held_);
            if (bindings_[chord]) Enqueue(chord);
            repeated_ = true; repeatAt_ = now + FlickEvery;
        }
        if (queue_.empty()) return {};
        auto event = std::move(queue_.front()); queue_.pop_front(); return event;
    }
    // The next replayed edge once it is due. Replays outlive contexts and focus:
    // a press already given back to the game always gets its release.
    std::optional<Replay> TakeReplay(Time now = Clock::now()) {
        std::lock_guard lock(mutex_);
        if (replay_.empty() || replay_.front().Due > now) return {};
        auto replay = replay_.front(); replay_.pop_front(); return replay;
    }
    // Where the game must now be shown the left stick, both axes, when the modifier took it
    // or gave it back while the stick was out of the middle; once.
    std::optional<Stick> TakeStick() {
        std::lock_guard lock(mutex_);
        auto stick = showStick_; showStick_.reset(); return stick;
    }

private:
    Action Handle(int button, bool pressed, int which, Time now) {
        if (!pressed) {
            bool consume = captured_[button];
            down_[button] = captured_[button] = false;
            if (button != held_) return consume ? Action::Consume : Action::Pass;
            held_ = -1; flick_ = -1;
            // A hold that outlived its context, or that made a chord, is the
            // layer's; only a clean lone tap goes back to the game.
            if (used_ || holdSerial_ != serial_ || context_.empty()) return Action::Consume;
            // A context that binds the modifier alone takes its lone tap as a command.
            if (bindings_[Chord(button)]) { Enqueue(Chord(button)); return Action::Consume; }
            if (replay_.size() + 2 > ReplayCapacity) return Action::Consume;
            replay_.push_back({button, true, which, now});
            replay_.push_back({button, false, which, now + ReplayHold});
            return Action::Replay;
        }
        if (down_[button]) return captured_[button] ? Action::Consume : Action::Pass;
        down_[button] = true;
        if (held_ >= 0) {
            captured_[button] = true; used_ = true;
            int chord = Chord(button, held_);
            if (holdSerial_ == serial_ && !context_.empty() && bindings_[chord]) Enqueue(chord);
            return Action::Consume;
        }
        if (!focused_ || context_.empty()) return Action::Pass;
        if (modifiers_[button]) {
            held_ = button; used_ = false; holdSerial_ = serial_; captured_[button] = true;
            flick_ = -1; ready_ = Square(stick_[0]) + Square(stick_[1]) <= Square(FlickIn);
            return Action::Consume;
        }
        if (!bindings_[Chord(button)]) return Action::Pass;
        captured_[button] = true; Enqueue(Chord(button));
        return Action::Consume;
    }
    void Clear() {
        ++serial_; context_.clear(); bindings_.fill(false); modifiers_.fill(false); queue_.clear(); flick_ = -1;
        pending_ = {-1, -1};
    }
    void Forget() {
        Clear(); down_.fill(false); captured_.fill(false); held_ = -1; stick_ = {}; triggerHidden_ = {};
        triggerValue_ = {}; pending_ = {-1, -1}; pairTaken_ = false;
        hidden_ = false; showStick_.reset();
    }
    // The game sees the stick centred exactly while a live hold has a flick bound. On each
    // change, a stick out of the middle is shown to the game at once: centred, or where it is.
    void Sync() {
        bool hide = held_ >= 0 && holdSerial_ == serial_ && !context_.empty() && FlicksBound(held_);
        if (hide == hidden_) return;
        hidden_ = hide;
        if (stick_[0] != 0 || stick_[1] != 0)
            showStick_ = Stick{hide ? 0 : stick_[0], hide ? 0 : stick_[1], which_};
        else showStick_.reset();
    }
    static long long Square(long long value) { return value * value; }
    bool FlicksBound(int modifier) const {
        for (int direction = 0; direction < Directions; ++direction)
            if (bindings_[Chord(FlickFirst + direction, modifier)]) return true;
        return false;
    }
    // Eight directions clockwise from up (SDL's y grows downward).
    static int Direction(long long x, long long y) {
        double sector = std::atan2(double(x), double(-y)) / (3.14159265358979323846 / 4);
        return (int(std::lround(sector)) % Directions + Directions) % Directions;
    }
    void Expire(Time now) { if (!context_.empty() && now >= deadline_) { Clear(); Sync(); } }
    void Enqueue(int chord) {
        if (queue_.size() >= Capacity) { Clear(); return; }
        queue_.push_back({context_, chord});
    }
    std::mutex mutex_;
    std::string context_;
    Bindings bindings_{};
    std::array<bool, Buttons> modifiers_{}, down_{}, captured_{};
    std::deque<Event> queue_;
    std::deque<Replay> replay_;
    std::optional<Stick> showStick_;
    uint64_t serial_{}, holdSerial_{};
    Time deadline_{};
    int held_{-1}, which_{}, flick_{-1}, pointing_{};
    long long peak_{};
    std::array<int, 2> stick_{};
    std::array<bool, 2> triggerHidden_{};
    std::array<int, 2> triggerValue_{}, pending_{-1, -1};
    Time repeatAt_{};
    bool used_{}, ready_{}, repeated_{}, hidden_{}, focused_{true}, enabled_{true}, pairTaken_{};
};
inline Input& GetInput() { static Input input; return input; }
}
