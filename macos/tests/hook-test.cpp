// Offline test of Hook.cpp: every kind of instruction that computes from its own address, a running
// second thread, a detach. Build: clang++ -std=c++20 -O2 hook-test.cpp ../Hook.cpp -o hook-test
#include "../Hook.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
using namespace bg3se::macos;

int Data = 41;
extern "C" int Helper(int x) { return x * 3; }
extern "C" {
int StartsWithAdrp(int);
int StartsWithBranch(int);
int StartsWithCompare(int);
int StartsWithTest(int);
int StartsWithCondition(int, int);
int StartsWithCall(int);
int UsesSeventeen(int);
int TooShort(int);
}
asm(R"(
.text
.p2align 2
.globl _StartsWithAdrp
_StartsWithAdrp:
    adrp x8, _Data@PAGE
    ldr w8, [x8, _Data@PAGEOFF]
    add w0, w0, w8
    add w0, w0, #1
    ret
.globl _StartsWithBranch
_StartsWithBranch:
    b 1f
    nop
    nop
    nop
1:  add w0, w0, #7
    ret
.globl _StartsWithCompare
_StartsWithCompare:
    cbz w0, 2f
    add w0, w0, #1
    add w0, w0, #1
    ret
2:  mov w0, #99
    ret
.globl _StartsWithTest
_StartsWithTest:
    tbnz w0, #3, 3f
    add w0, w0, #1
    add w0, w0, #1
    ret
3:  mov w0, #77
    ret
.globl _StartsWithCondition
_StartsWithCondition:
    cmp w0, w1
    b.lt 4f
    mov w0, #1
    ret
4:  mov w0, #2
    ret
.globl _StartsWithCall
_StartsWithCall:
    stp x29, x30, [sp, #-16]!
    bl _Helper
    add w0, w0, #5
    ldp x29, x30, [sp], #16
    ret
.globl _UsesSeventeen
_UsesSeventeen:
    mov w17, #30
    add w0, w0, #1
    add w0, w0, #1
    add w0, w0, w17
    ret
.globl _TooShort
_TooShort:
    add w0, w0, #1
    ret
    nop
    nop
)");
__attribute__((noinline)) extern "C" long Busy(long x) { asm volatile("nop\nnop\nnop\nnop"); return x + 1; }

int Failed = 0;
void Check(char const* what, bool ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++Failed; }

int (*Old1)(int);
int (*Old2)(int, int);
int New1(int x) { return Old1(x) + 1000; }
int New2(int x, int y) { return Old2(x, y) + 1000; }
long (*OldBusy)(long);
std::atomic<long> Hooked{ 0 };
long NewBusy(long x) { ++Hooked; return OldBusy(x); }

void One(char const* name, int (*f)(int), int in, int out, int in2, int out2)
{
    int (*volatile call)(int) = f; // not folded by the compiler
    Check((std::string(name) + " before").c_str(), call(in) == out && call(in2) == out2);
    bool on = AttachHook((void*)f, (void*)New1, (void**)&Old1);
    if (!on) printf("     %s\n", HookError().c_str());
    Check((std::string(name) + " hooked").c_str(), on && call(in) == out + 1000 && call(in2) == out2 + 1000);
    Check((std::string(name) + " detached").c_str(), DetachHook((void*)f) && call(in) == out && call(in2) == out2);
}

int main()
{
    One("adrp", StartsWithAdrp, 1, 43, -5, 37);
    One("branch", StartsWithBranch, 1, 8, 2, 9);
    One("compare", StartsWithCompare, 0, 99, 5, 7);
    One("test bit", StartsWithTest, 8, 77, 1, 3);
    One("call", StartsWithCall, 2, 11, 3, 14);
    One("x17 in use", UsesSeventeen, 1, 33, 2, 34);

    int (*volatile condition)(int, int) = StartsWithCondition;
    Check("condition hooked", AttachHook((void*)StartsWithCondition, (void*)New2, (void**)&Old2)
        && condition(1, 2) == 1002 && condition(2, 1) == 1001);
    Check("condition detached", DetachHook((void*)StartsWithCondition) && condition(1, 2) == 2);

    Check("too short is refused", !AttachHook((void*)TooShort, (void*)New1, (void**)&Old1) && TooShort(1) == 2);
    Check("a second hook is refused", AttachHook((void*)StartsWithAdrp, (void*)New1, (void**)&Old1)
        && !AttachHook((void*)StartsWithAdrp, (void*)New1, (void**)&Old1) && DetachHook((void*)StartsWithAdrp));

    // Hooked and unhooked while another thread runs the function without pause.
    std::atomic<bool> stop{ false };
    std::atomic<long> calls{ 0 }, wrong{ 0 };
    long (*volatile busy)(long) = Busy;
    std::thread runner([&] { while (!stop) { long n = calls++; if (busy(n) != n + 1) ++wrong; } });
    bool ok = true;
    for (int i = 0; i < 200; ++i) {
        ok = ok && AttachHook((void*)Busy, (void*)NewBusy, (void**)&OldBusy);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        ok = ok && DetachHook((void*)Busy);
    }
    if (!ok) printf("     %s\n", HookError().c_str());
    stop = true;
    runner.join();
    Check("200 switches under a running thread", ok && wrong == 0 && Hooked > 0);
    printf("     %ld calls, %ld through the hook\n", calls.load(), Hooked.load());
    printf(Failed ? "%d FAILED\n" : "all passed\n", Failed);
    return Failed != 0;
}
