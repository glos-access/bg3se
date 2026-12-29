#pragma once
// Which Shift, Control, Option and Command keys the game was told are down (for Input.mm). Nothing here calls the system;
// tests/modifiers-test.cpp runs it.
//
// The game takes the state of such a key from the general flag alone (-[LSMTLView flagsChanged:]: 0x20000 for either Shift).
// Of two Shift keys held together the one that is let go first still counted as pressed, and a release that never came,
// for whatever reason, was never made up for. The left Shift is the game's climbing mode and the left Control its attack
// mode, both for as long as they are held: with one of them stuck the player's "interact" only walked, or was refused,
// until the same key was tapped again (three times in the player's sessions of 27 and 28 December 2026).
// So the game is told of each key by the keyboard's own report, which keeps the sides apart, and every later key press,
// and the system itself, are asked whether what the game holds is still true.
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>

namespace bg3se::macos::modifiers {

struct Key { uint16_t Code; uint32_t Device; uint32_t Both; char const* Name; };

// The Mac's key number, the keyboard driver's flag for this side (IOLLEvent.h, NX_DEVICE...KEYMASK), the flag for either side.
inline constexpr std::array<Key, 8> Keys{ {
    { 0x38, 0x0002, 0x020000, "left Shift" }, { 0x3c, 0x0004, 0x020000, "right Shift" },
    { 0x3b, 0x0001, 0x040000, "left Control" }, { 0x3e, 0x2000, 0x040000, "right Control" },
    { 0x3a, 0x0020, 0x080000, "left Option" }, { 0x3d, 0x0040, 0x080000, "right Option" },
    { 0x37, 0x0008, 0x100000, "left Command" }, { 0x36, 0x0010, 0x100000, "right Command" },
} };
inline constexpr int Count = (int)Keys.size();

inline int Find(uint16_t code)
{
    for (int i = 0; i < Count; ++i) if (Keys[i].Code == code) return i;
    return -1;
}

enum class State { Up, Down, Unknown };

// What an event's flags say about one key. Events made by programs carry the general flag only: that does not tell which
// side is meant, but without it neither is down.
inline State Read(int key, uint64_t flags)
{
    if (!(flags & Keys[key].Both)) return State::Up;
    uint32_t sides = 0;
    for (auto const& other : Keys) if (other.Both == Keys[key].Both) sides |= other.Device;
    if (!(flags & sides)) return State::Unknown;
    return flags & Keys[key].Device ? State::Down : State::Up;
}

class Ledger {
public:
    // Seconds the system must keep saying that a key is up before the game is made to let go of it. The event of a real
    // release is on its way for a few milliseconds, longer when the game stood still.
    static constexpr double Patience = 0.3;

    // The system reports a key that went down or up; the answer is what the game must be told.
    bool Changed(int key, uint64_t flags, double now)
    {
        // Without the sides the event's own key is the one that is meant, as the game takes it.
        auto down = Read(key, flags) != State::Up;
        Note(key, flags, now);
        down_[key] = down;
        up_[key] = -1;
        return down;
    }
    // Any other key event: whether the game holds a key that this event says is up.
    bool Lost(int key, uint64_t flags) const { return down_[key] && Read(key, flags) == State::Up; }
    // Once per frame while the game holds a key, with the system's own answer: whether it must let go of it now.
    bool Stuck(int key, bool systemDown, double now)
    {
        if (!down_[key] || systemDown) { up_[key] = -1; return false; }
        if (up_[key] < 0) { up_[key] = now; return false; }
        return now - up_[key] >= Patience;
    }
    bool Down(int key) const { return down_[key]; }
    bool Any() const { for (auto down : down_) if (down) return true; return false; }
    void LetGo(int key) { down_[key] = false; up_[key] = -1; }

    // Another key that goes down or up while the game holds one of the eight. In the player's sessions of 28 December 2026 the
    // report of the press was there 21 times and that of the release never, with no second modifier held: these show the chord.
    void Other(uint16_t code, bool down, double now) { if (Any()) Note(-1 - code, down, now); }

    // The last reports, oldest first, for the log: which one was missing is what we want to learn.
    std::string Reports(double now) const
    {
        std::string text;
        for (auto const& report : reports_) {
            char line[96];
            if (report.Key < 0) snprintf(line, sizeof(line), "%skey %d %s %.2f s ago", text.empty() ? "" : ", ", -1 - report.Key,
                report.Flags ? "down" : "up", now - report.At);
            else snprintf(line, sizeof(line), "%s%s %06x %.2f s ago", text.empty() ? "" : ", ",
                Keys[report.Key].Name, (unsigned)(report.Flags & 0xffffff), now - report.At);
            text += line;
        }
        return text.empty() ? "none" : text;
    }

private:
    struct Report { int Key; uint64_t Flags; double At; };
    void Note(int key, uint64_t flags, double now)
    {
        reports_.push_back({ key, flags, now });
        if (reports_.size() > 12) reports_.pop_front();
    }
    std::array<bool, Keys.size()> down_{};
    std::array<double, Keys.size()> up_{ -1, -1, -1, -1, -1, -1, -1, -1 }; // since when the system says it is up
    std::deque<Report> reports_;
};

}
