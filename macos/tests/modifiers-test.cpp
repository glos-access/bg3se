// Offline test of Modifiers.h: what the game is told of the Shift, Control, Option and Command keys.
// Build: clang++ -std=c++20 -I ../.. modifiers-test.cpp -o modifiers-test
#include <macos/Modifiers.h>
#include <cstdio>
using namespace bg3se::macos::modifiers;

int Failed = 0;
void Check(char const* what, bool ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++Failed; }

constexpr uint64_t Plain = 0x100, LeftShift = 0x20102, RightShift = 0x20104, BothShifts = 0x20106, LeftControl = 0x40101, RightControl = 0x42100;

int main()
{
    int left = Find(0x38), right = Find(0x3c), control = Find(0x3b), other = Find(0x3e);
    Check("keys are found by their number", left == 0 && right == 1 && control == 2 && other == 3 && Find(0x00) == -1 && Find(0x39) == -1);
    {
        Ledger told;
        Check("one Shift key goes down and up", told.Changed(left, LeftShift, 1) && told.Down(left) && !told.Changed(left, Plain, 1.1) && !told.Any());
    }
    {
        // The game itself reads the general flag, which stands until the last of the two is up.
        Ledger told;
        told.Changed(left, LeftShift, 1); told.Changed(right, BothShifts, 1.1);
        Check("of two Shift keys the first one let go is let go", !told.Changed(left, RightShift, 1.2) && !told.Down(left) && told.Down(right));
        Check("and the second after it", !told.Changed(right, Plain, 1.3) && !told.Any());
        told.Changed(control, LeftControl, 2); told.Changed(other, LeftControl | RightControl, 2.1);
        Check("the same with the Control keys, the later one first", !told.Changed(other, LeftControl, 2.2) && told.Down(control) && !told.Down(other));
    }
    {
        Ledger told;
        told.Changed(control, LeftControl, 1);
        Check("a key that is still down is not lost", !told.Lost(control, LeftControl | LeftShift));
        Check("a program's event with the general flag alone says nothing against it", !told.Lost(control, 0x40000));
        Check("the next key without Control shows that its release was missed", told.Lost(control, Plain) && told.Lost(control, LeftShift));
        Check("so does one with the other Control key only", told.Lost(control, RightControl));
        told.LetGo(control);
        Check("once let go nothing is lost any more", !told.Any() && !told.Lost(control, Plain));
    }
    {
        Ledger told;
        told.Changed(left, 0x20000, 1);
        Check("a program's own report of a key is taken as the game takes it", told.Down(left) && !told.Changed(left, 0, 1.1));
    }
    {
        Ledger told;
        told.Changed(left, LeftShift, 1);
        Check("held for a long time, and the system agrees", !told.Stuck(left, true, 60) && told.Down(left));
        Check("the system says it is up: not at once", !told.Stuck(left, false, 60.1) && !told.Stuck(left, false, 60.3));
        Check("then it is let go", told.Stuck(left, false, 60.41));
        Check("one look at a key that is down again begins anew", !told.Stuck(left, true, 60.5) && !told.Stuck(left, false, 60.9) && !told.Stuck(left, false, 61.1));
        told.LetGo(left);
        Check("a key the game does not hold is never stuck", !told.Stuck(left, false, 70) && !told.Stuck(left, false, 80));
    }
    {
        Ledger told;
        Check("nothing reported yet", told.Reports(1) == "none");
        for (int i = 0; i < 16; ++i) told.Changed(left, i % 2 ? Plain : LeftShift, i);
        auto text = told.Reports(16);
        Check("the log names the last reports only", text.find("left Shift 020102 2.00 s ago") != std::string::npos && text.find("13.00 s ago") == std::string::npos);
    }
    {
        Ledger told;
        told.Other(116, true, 1);
        Check("a key alone is not noted", told.Reports(2) == "none");
        told.Changed(left, LeftShift, 2); told.Other(116, true, 2.1); told.Other(116, false, 2.2);
        Check("those of a chord are", told.Reports(3) == "left Shift 020102 1.00 s ago, key 116 down 0.90 s ago, key 116 up 0.80 s ago");
    }
    printf(Failed ? "%d FAILED\n" : "all passed\n", Failed);
    return Failed ? 1 : 0;
}
