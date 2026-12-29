// Offline test of Symbols.cpp on its own program.
// Build: clang++ -std=c++20 -O2 symbols-test.cpp ../Symbols.cpp -o symbols-test
#include "../Symbols.h"
#include <cstdio>
namespace sample {
struct Thing { static int s_value; __attribute__((noinline)) int Method(int x) const; };
int Thing::s_value = 7;
int Thing::Method(int x) const { return x + s_value; }
__attribute__((noinline, used)) static int Local(int x) { asm volatile(""); return x * 2; }
}
int main()
{
    using namespace bg3se::macos;
    int failed = 0;
    auto check = [&](char const* what, bool ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); failed += !ok; };
    check("nothing before loading", !Symbol("_main"));
    check("loaded", LoadSymbols() && SymbolCount() > 4);
    check("a variable", Symbol("__ZN6sample5Thing7s_valueE") == &sample::Thing::s_value);
    auto method = (int (*)(void const*, int))Symbol("__ZNK6sample5Thing6MethodEi");
    sample::Thing thing;
    check("a method", method && method(&thing, 1) == 8);
    auto local = (int (*)(int))Symbol("__ZN6sampleL5LocalEi");
    check("a local function", local && local(4) == sample::Local(4));
    check("a missing name", !Symbol("__ZNK6sample5Thing6MethodEii") && !Symbol("__ZNK6sample5Thing6Metho") && !Symbol(""));
    int count = 0;
    EachSymbol("__ZN6sample", [](std::string_view, void*, void* n) { ++*(int*)n; }, &count);
    check("a prefix", count >= 2);
    printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    return failed != 0;
}
