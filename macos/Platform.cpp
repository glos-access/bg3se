// The Windows functions the extender calls, for macOS (declared in compat/windows.h).
#include <windows.h>
#include <crt_externs.h>
#include <cerrno>
#include <copyfile.h>
#include <filesystem>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/semaphore.h>
#include <macos/Symbols.h>
#include <mach/mach_vm.h>
#include <string>
#include <sys/stat.h>
#include <uuid/uuid.h>

namespace {

std::string Narrow(wchar_t const* s, size_t length)
{
    std::string out;
    for (size_t i = 0; i < length; ++i) {
        auto c = (uint32_t)s[i];
        if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xc0 | (c >> 6)); out += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { out += (char)(0xe0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 63)); out += (char)(0x80 | (c & 63)); }
        else { out += (char)(0xf0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 63)); out += (char)(0x80 | ((c >> 6) & 63)); out += (char)(0x80 | (c & 63)); }
    }
    return out;
}

std::string Narrow(wchar_t const* s) { return Narrow(s, wcslen(s)); }

std::wstring Wide(char const* s, size_t length)
{
    std::wstring out;
    for (size_t i = 0; i < length;) {
        auto c = (uint8_t)s[i];
        unsigned more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 4;
        if (more == 4 || i + more >= length + (more == 0)) { out += L'\ufffd'; ++i; continue; }
        uint32_t value = more == 0 ? c : c & (0x3f >> more);
        bool good = true;
        for (unsigned k = 1; k <= more; ++k) {
            auto next = (uint8_t)s[i + k];
            if ((next & 0xc0) != 0x80) { good = false; break; }
            value = (value << 6) | (next & 0x3f);
        }
        if (!good) { out += L'\ufffd'; ++i; continue; }
        out += (wchar_t)value;
        i += more + 1;
    }
    return out;
}

thread_local DWORD LastError = 0;
int Result(bool ok)
{
    LastError = ok ? 0 : errno == EEXIST ? ERROR_ALREADY_EXISTS : (DWORD)errno;
    return ok ? TRUE : FALSE;
}


}

int WideCharToMultiByte(UINT, DWORD, wchar_t const* s, int length, char* out, int size, char const*, int*)
{
    auto text = Narrow(s, length < 0 ? wcslen(s) + 1 : (size_t)length);
    if (size == 0) return (int)text.size();
    if ((int)text.size() > size) return 0;
    memcpy(out, text.data(), text.size());
    return (int)text.size();
}

int MultiByteToWideChar(UINT, DWORD, char const* s, int length, wchar_t* out, int size)
{
    auto text = Wide(s, length < 0 ? strlen(s) + 1 : (size_t)length);
    if (size == 0) return (int)text.size();
    if ((int)text.size() > size) return 0;
    wmemcpy(out, text.data(), text.size());
    return (int)text.size();
}

int CreateDirectoryW(wchar_t const* path, void*) { return Result(mkdir(Narrow(path).c_str(), 0755) == 0); }
int RemoveDirectoryW(wchar_t const* path) { return Result(rmdir(Narrow(path).c_str()) == 0); }
int DeleteFileW(wchar_t const* path) { return Result(unlink(Narrow(path).c_str()) == 0); }
int CopyFileW(wchar_t const* from, wchar_t const* to, int failIfExists)
{
    return Result(copyfile(Narrow(from).c_str(), Narrow(to).c_str(), nullptr, COPYFILE_DATA | (failIfExists ? COPYFILE_EXCL : 0)) == 0);
}
int PathFileExistsW(wchar_t const* path) { struct stat info; return stat(Narrow(path).c_str(), &info) == 0; }
int PathIsDirectoryW(wchar_t const* path) { struct stat info; return stat(Narrow(path).c_str(), &info) == 0 && S_ISDIR(info.st_mode); }
DWORD GetLastError() { return LastError; }

bool IsBadReadPtr(void const* at, size_t size)
{
    if (!at) return true;
    if (!size) return false;
    auto start = (mach_vm_address_t)at, end = start + size;
    if (end < start || start < 0x10000 || end > 0x800000000000ull) return true;
    while (start < end) {
        mach_vm_address_t region = start;
        mach_vm_size_t length{};
        natural_t depth = 0;
        vm_region_submap_short_info_data_64_t info{};
        mach_msg_type_number_t count = VM_REGION_SUBMAP_SHORT_INFO_COUNT_64;
        do {
            count = VM_REGION_SUBMAP_SHORT_INFO_COUNT_64;
            if (mach_vm_region_recurse(mach_task_self(), &region, &length, &depth, (vm_region_recurse_info_t)&info, &count) != KERN_SUCCESS)
                return true;
        } while (info.is_submap && ++depth);
        if (region > start || !(info.protection & VM_PROT_READ)) return true;
        start = region + length;
    }
    return false;
}

bool TryCopyMemory(void const* from, void* to, size_t size)
{
    mach_vm_size_t copied{};
    return from && mach_vm_read_overwrite(mach_task_self(), (mach_vm_address_t)from, size, (mach_vm_address_t)to, &copied) == KERN_SUCCESS
        && copied == size;
}

int VirtualProtect(void* at, SIZE_T size, DWORD protect, DWORD* old)
{
    auto page = (uintptr_t)getpagesize();
    auto start = (uintptr_t)at & ~(page - 1), end = ((uintptr_t)at + size + page - 1) & ~(page - 1);
    // A page with code on it would stop being executable while it is written: Hook.h is for those.
    mach_vm_address_t region = start;
    mach_vm_size_t length{};
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object{};
    if (mach_vm_region(mach_task_self(), &region, &length, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &count, &object) != KERN_SUCCESS
        || region > start || (info.protection & VM_PROT_EXECUTE)) return FALSE;
    // "old" carries our own value back in: anything but PAGE_READWRITE means read-only data.
    auto writable = protect == PAGE_READWRITE || protect == PAGE_EXECUTE_READWRITE;
    if (old) *old = writable ? PAGE_READONLY : PAGE_READWRITE;
    return mach_vm_protect(mach_task_self(), start, end - start, false,
        writable ? VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY : VM_PROT_READ) == KERN_SUCCESS;
}

void UuidCreate(UUID* uuid) { uuid_generate(uuid->Bytes); }

HMODULE GetModuleHandleW(wchar_t const* name)
{
    // The program itself. No Windows library is ever loaded here.
    return name ? nullptr : (HMODULE)_dyld_get_image_header(0);
}

wchar_t const* GetCommandLineW()
{
    static std::wstring line = [] {
        std::string all;
        auto argv = *_NSGetArgv();
        for (int i = 0; i < *_NSGetArgc(); ++i) { if (i) all += ' '; all += argv[i]; }
        return Wide(all.data(), all.size());
    }();
    return line.c_str();
}

int MessageBoxA(HWND, char const* text, char const* title, UINT)
{
    fprintf(stderr, "[BG3SE] %s: %s\n", title, text);
    return 0;
}

// The game's own functions for its two kinds of lock, set as soon as its addresses are known. Until then,
// and in the tests without the game, a thread that finds a lock taken tries again; the words of the lock
// mean the same in both cases, so it does not matter who took it.
namespace bg3se::macos {
LockProc* LockForReading{ nullptr };
LockProc* UnlockForReading{ nullptr };
LockProc* LockForWriting{ nullptr };
LockProc* UnlockForWriting{ nullptr };
LockProc* LockSection{ nullptr };
LockProc* UnlockSection{ nullptr };
}

namespace {
using namespace bg3se::macos;
constexpr uint32_t WriterInside = 0x80000000, OneWriter = 0x00010000, Writers = 0x7fff0000;

template <class Try> void Repeat(Try take)
{
    for (unsigned n = 0; !take(); ++n) if (n > 64) sched_yield(); else _mm_pause();
}

uint32_t ThisThread() { static thread_local uint32_t id = pthread_mach_thread_np(pthread_self()); return id; }
}

bool TryAcquireSRWLockExclusive(PSRWLOCK lock)
{
    uint32_t free = 0;
    return lock->State.compare_exchange_strong(free, WriterInside | OneWriter, std::memory_order_acquire);
}

bool TryAcquireSRWLockShared(PSRWLOCK lock)
{
    auto state = lock->State.load(std::memory_order_relaxed);
    while (!(state & Writers))
        if (lock->State.compare_exchange_weak(state, state + 1, std::memory_order_acquire)) return true;
    return false;
}

void AcquireSRWLockExclusive(PSRWLOCK lock) { if (LockForWriting) LockForWriting(lock); else Repeat([=] { return TryAcquireSRWLockExclusive(lock); }); }
void AcquireSRWLockShared(PSRWLOCK lock) { if (LockForReading) LockForReading(lock); else Repeat([=] { return TryAcquireSRWLockShared(lock); }); }
void ReleaseSRWLockExclusive(PSRWLOCK lock) { if (UnlockForWriting) UnlockForWriting(lock); else lock->State.store(0, std::memory_order_release); }
void ReleaseSRWLockShared(PSRWLOCK lock) { if (UnlockForReading) UnlockForReading(lock); else lock->State.fetch_sub(1, std::memory_order_release); }

void InitializeCriticalSection(CRITICAL_SECTION* c) { new (c) CRITICAL_SECTION(); }
void DeleteCriticalSection(CRITICAL_SECTION* c) { if (c->Event) semaphore_destroy(mach_task_self(), c->Event); c->Event = 0; }

bool TryEnterCriticalSection(CRITICAL_SECTION* c)
{
    int32_t free = -1;
    if (c->LockCount.compare_exchange_strong(free, 0)) {
        c->Owner = ThisThread();
        c->Recursion = 1;
        return true;
    }
    if (c->Owner != ThisThread()) return false;
    c->LockCount.fetch_add(1);
    ++c->Recursion;
    return true;
}

void EnterCriticalSection(CRITICAL_SECTION* c)
{
    if (LockSection) LockSection(c); else Repeat([=] { return TryEnterCriticalSection(c); });
}

void LeaveCriticalSection(CRITICAL_SECTION* c)
{
    if (UnlockSection) return UnlockSection(c);
    if (--c->Recursion == 0) c->Owner = 0;
    c->LockCount.fetch_sub(1);
}
