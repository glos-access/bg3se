// Offline test of Platform.cpp.
// Build: clang++ -std=c++20 -fms-extensions -I ../compat -I ../.. platform-test.cpp ../Platform.cpp -o platform-test
#include <windows.h>
#include <string>
#include <sys/mman.h>
#include <thread>
#include <vector>
int Failed = 0;
void Check(char const* what, bool ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++Failed; }
std::string Back(std::wstring const& w)
{
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}
std::wstring There(std::string const& s)
{
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}
const int InText[4] = { 1, 2, 3, 4 };
int A = 1, B = 2;
int* const Constant[2] = { &A, &B }; // needs an address at load time, so it lies in __DATA_CONST like the game's vtables
int main_()
{
    for (std::string s : { "", "plain", "Größe", "основная", "日本", "a😀b" }) Check(("round trip " + s).c_str(), Back(There(s)) == s);
    Check("four letters", There("Größ").size() == 4 && There("a😀b").size() == 3);
    Check("broken text ends", There("a\xe2\x82").size() == 3 && There("\xff").size() == 1);
    auto page = (size_t)getpagesize();
    auto memory = (char*)mmap(nullptr, page * 3, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    mprotect(memory + page, page, PROT_NONE);
    Check("readable", !IsBadReadPtr(memory, page) && !IsBadReadPtr(memory + page - 1, 1));
    Check("not readable", IsBadReadPtr(memory + page - 1, 2) && IsBadReadPtr(memory + page, 1) && IsBadReadPtr(nullptr, 1) && IsBadReadPtr((void*)0x1234, 4));
    munmap(memory + page * 2, page);
    Check("unmapped", IsBadReadPtr(memory + page * 2, 1));
    char copy[4]{};
    Check("copied", TryCopyMemory(memory, copy, sizeof(copy)) && memcmp(memory, copy, sizeof(copy)) == 0);
    Check("not copied", !TryCopyMemory(memory + page - 1, copy, 2) && !TryCopyMemory(nullptr, copy, 1) && !TryCopyMemory((void*)0x1234, copy, 4));
    DWORD old{};
    Check("constant data opened", VirtualProtect((void*)Constant, sizeof(Constant), PAGE_READWRITE, &old));
    *(int* volatile*)&Constant[1] = &A;
    Check("and written", *(int* const volatile*)&Constant[1] == &A && VirtualProtect((void*)Constant, sizeof(Constant), old, &old));
    Check("a page with code is refused", !VirtualProtect((void*)InText, sizeof(InText), PAGE_READWRITE, &old));
    SRWLOCK lock{};
    long total = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) threads.emplace_back([&] { for (int i = 0; i < 100000; ++i) { AcquireSRWLockExclusive(&lock); ++total; ReleaseSRWLockExclusive(&lock); AcquireSRWLockShared(&lock); ReleaseSRWLockShared(&lock); } });
    for (auto& thread : threads) thread.join();
    Check("lock under four threads", total == 400000 && lock.State == 0);
    Check("shared twice, then not exclusive", TryAcquireSRWLockShared(&lock) && TryAcquireSRWLockShared(&lock) && !TryAcquireSRWLockExclusive(&lock));
    Check("directory", CreateDirectoryW(L"/tmp/bg3se-platform-test", nullptr) && !CreateDirectoryW(L"/tmp/bg3se-platform-test", nullptr)
        && GetLastError() == ERROR_ALREADY_EXISTS && PathIsDirectoryW(L"/tmp/bg3se-platform-test") && RemoveDirectoryW(L"/tmp/bg3se-platform-test"));
    Check("command line", std::wstring(GetCommandLineW()).find(L"platform-test") != std::wstring::npos);
    printf(Failed ? "%d FAILED\n" : "all passed\n", Failed);
    return Failed != 0;
}
int main() { setvbuf(stdout, nullptr, _IONBF, 0); return main_(); }
