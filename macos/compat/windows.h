#pragma once
// The Windows names the extender uses, for macOS. Types only have to exist where the code is
// compiled out; the lock functions are real.
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>

#define _Post_writable_byte_size_(x)
#define _Post_writable_size_(x)
#define _Pre_writable_size_(x)
#define _Post_ptr_invalid_
#define _Pre_valid_
#define _In_
#define _Out_
#define _In_opt_
#define _Out_opt_
#define _Inout_
#define _Printf_format_string_
#define WINAPI
#define WINBASEAPI
#define _In_z_
#define _Outptr_
#define _Success_(x)
#define _Ret_maybenull_
#define _Must_inspect_result_
#define CALLBACK
#define APIENTRY
#define _TRUNCATE ((size_t)-1)
#define MAX_PATH 1024
#define TRUE 1
#define FALSE 0
#define INFINITE 0xffffffffu
#define __forceinline inline __attribute__((always_inline))
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))

using BYTE = unsigned char;
using WORD = unsigned short;
using DWORD = uint32_t;
using DWORD64 = uint64_t;
using ULONG = uint32_t;
using LONG = int32_t;
using LONG64 = int64_t;
using LONGLONG = int64_t;
using UINT = unsigned int;
#if !defined(__OBJC__) // Objective-C has its own
using BOOL = int;
#endif
using HANDLE = void*;
using HMODULE = void*;
using HINSTANCE = void*;
using HWND = void*;
using LPVOID = void*;
using PVOID = void*;
using LPCWSTR = wchar_t const*;
using LPWSTR = wchar_t*;
using LPCSTR = char const*;
using SIZE_T = size_t;
using ULONG_PTR = uintptr_t;
using ULONGLONG = uint64_t;
using WPARAM = uintptr_t;
using LPARAM = intptr_t;
using LRESULT = intptr_t;
using HRESULT = int32_t;
using FARPROC = void*;
using nullptr_t = std::nullptr_t;
struct EXCEPTION_POINTERS;
struct SECURITY_ATTRIBUTES;
using LPSECURITY_ATTRIBUTES = SECURITY_ATTRIBUTES*;
struct WIN32_FIND_DATAW;
using LPWIN32_FIND_DATAW = WIN32_FIND_DATAW*;
struct LARGE_INTEGER { int64_t QuadPart; };
struct FILETIME { DWORD Low, High; };

// The game's own locks, ls::SRWKernelLock and ls::CriticalSection: Windows' ones rebuilt on the system's
// semaphores, read out of their code in the program (4.1.1.7854485). Members of the game's classes have
// these types, so size and meaning must stay; the functions are in Platform.cpp.
struct SRWLOCK
{
    uint32_t ReadersEvent{ 0 };
    uint32_t WritersEvent{ 0 };
    std::atomic<uint32_t> State{ 0 }; // held by a writer: bit 31; writers: bits 16 to 30; readers below
};
using PSRWLOCK = SRWLOCK*;
struct CRITICAL_SECTION
{
    uint32_t Event{ 0 };
    std::atomic<int32_t> LockCount{ -1 };
    uint32_t Recursion{ 0 };
    uint32_t Owner{ 0 }; // the number the kernel gives the thread
    uint32_t SpinCount{ 4000 };
};
static_assert(sizeof(SRWLOCK) == 12 && sizeof(CRITICAL_SECTION) == 20);
using LPCRITICAL_SECTION = CRITICAL_SECTION*;

void AcquireSRWLockExclusive(PSRWLOCK);
void ReleaseSRWLockExclusive(PSRWLOCK);
void AcquireSRWLockShared(PSRWLOCK);
void ReleaseSRWLockShared(PSRWLOCK);
bool TryAcquireSRWLockExclusive(PSRWLOCK);
bool TryAcquireSRWLockShared(PSRWLOCK);
void InitializeCriticalSection(CRITICAL_SECTION* c);
void DeleteCriticalSection(CRITICAL_SECTION* c);
void EnterCriticalSection(CRITICAL_SECTION* c);
bool TryEnterCriticalSection(CRITICAL_SECTION* c);
void LeaveCriticalSection(CRITICAL_SECTION* c);

inline uint64_t GetTickCount64() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000; }
// The kernel's number of the thread, the one the game writes into its locks.
inline DWORD GetCurrentThreadId() { static thread_local DWORD id = pthread_mach_thread_np(pthread_self()); return id; }
inline void Sleep(DWORD ms) { if (ms) usleep(ms * 1000); else sched_yield(); }
inline void SwitchToThread() { sched_yield(); }
inline void OutputDebugStringA(char const* s) { fputs(s, stderr); }
inline bool IsDebuggerPresent() { return false; }
inline void DebugBreak() { __builtin_trap(); } // the place goes to the log: macos/CrashReporting.cpp
inline void TerminateProcess(HANDLE, int code) { _exit(code); }
inline HANDLE GetCurrentProcess() { return nullptr; }
inline LONG InterlockedIncrement(LONG volatile* v) { return __atomic_add_fetch(v, 1, __ATOMIC_SEQ_CST); }
inline LONG InterlockedDecrement(LONG volatile* v) { return __atomic_sub_fetch(v, 1, __ATOMIC_SEQ_CST); }
inline int64_t InterlockedOr64(int64_t volatile* v, int64_t m) { return __atomic_fetch_or(v, m, __ATOMIC_SEQ_CST); }
inline void InitializeSRWLock(PSRWLOCK l) { new (l) SRWLOCK(); }
inline void _mm_pause() { __builtin_arm_yield(); }
template <class I> inline bool se_BitScanForward64(I* index, uint64_t mask)
{
    if (!mask) return false;
    *index = (I)__builtin_ctzll(mask);
    return true;
}
template <class I> inline bool se_BitScanReverse64(I* index, uint64_t mask)
{
    if (!mask) return false;
    *index = (I)(63 - __builtin_clzll(mask));
    return true;
}
#define _BitScanForward64 se_BitScanForward64
#define _BitScanReverse64 se_BitScanReverse64
#define _BitScanForward se_BitScanForward64
#define _BitScanReverse se_BitScanReverse64
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define strcpy_s(d, ...) bg3se_strcpy_s(d, __VA_ARGS__)
template <size_t N> inline int bg3se_strcpy_s(char (&d)[N], char const* s) { strlcpy(d, s, N); return 0; }
inline int bg3se_strcpy_s(char* d, size_t n, char const* s) { strlcpy(d, s, n); return 0; }
template <size_t N, class... A> inline int sprintf_s(char (&d)[N], char const* f, A... a) { return snprintf(d, N, f, a...); }
template <class... A> inline int sprintf_s(char* d, size_t n, char const* f, A... a) { return snprintf(d, n, f, a...); }

#define NO_ERROR 0
#define ERROR_ALREADY_EXISTS 183
#define PAGE_READONLY 2
#define PAGE_READWRITE 4
#define PAGE_EXECUTE_READWRITE 0x40
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define CP_UTF8 65001
#define gmtime_s(tm, t) gmtime_r(t, tm)
#define localtime_s(tm, t) localtime_r(t, tm)
#define _vsnprintf_s(buf, size, count, fmt, args) vsnprintf(buf, size, fmt, args)
#define _wcsicmp wcscasecmp
#include <wchar.h>

// Implemented in macos/Platform.cpp.
int WideCharToMultiByte(UINT, DWORD, wchar_t const* s, int length, char* out, int size, char const*, int*);
int MultiByteToWideChar(UINT, DWORD, char const* s, int length, wchar_t* out, int size);
int CreateDirectoryW(wchar_t const* path, void*);
int RemoveDirectoryW(wchar_t const* path);
int PathFileExistsW(wchar_t const* path);
int PathIsDirectoryW(wchar_t const* path);
DWORD GetLastError();
// Data pages only: the old protection goes back as it was. Code is changed through Hook.h.
int VirtualProtect(void* at, SIZE_T size, DWORD protect, DWORD* old);
// True when the range is not readable; one system call per page.
bool IsBadReadPtr(void const* at, size_t size);
// Copies, or says that there is nothing to read. One system call.
bool TryCopyMemory(void const* from, void* to, size_t size);
struct UUID { uint8_t Bytes[16]; };
void UuidCreate(UUID*);

#include <dlfcn.h>
int DeleteFileW(wchar_t const* path);
int CopyFileW(wchar_t const* from, wchar_t const* to, int failIfExists);
HMODULE GetModuleHandleW(wchar_t const* name);
wchar_t const* GetCommandLineW();
#define MB_OK 0
#define MB_ICONERROR 0x10
#define MB_TASKMODAL 0x2000
#define MB_SETFOREGROUND 0x10000
int MessageBoxA(HWND, char const* text, char const* title, UINT);
#define GENERIC_WRITE 0x40000000
inline FARPROC GetProcAddress(HMODULE module, char const* name) { return dlsym(module, name); }
inline DWORD GetCurrentProcessId() { return (DWORD)getpid(); }
inline void QueryPerformanceCounter(LARGE_INTEGER* v) { v->QuadPart = (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
inline void QueryPerformanceFrequency(LARGE_INTEGER* v) { v->QuadPart = 1000000000; }
inline int64_t InterlockedExchangeAdd64(int64_t volatile* v, int64_t n) { return __atomic_fetch_add(v, n, __ATOMIC_SEQ_CST); }
#define _byteswap_ulong __builtin_bswap32
#define _mm_popcnt_u64 __builtin_popcountll
#define _strdup strdup
template <size_t N> inline int wcscpy_s(wchar_t (&d)[N], wchar_t const* s) { wcslcpy(d, s, N); return 0; }
inline int strncpy_s(char* d, size_t size, char const* s, size_t count)
{
    auto n = count < size - 1 ? count : size - 1;
    memcpy(d, s, n);
    d[n] = 0;
    return 0;
}
// Both forms the extender uses: with _TRUNCATE before the format, and without.
template <class... A> inline int _snprintf_s(char* d, size_t size, size_t, char const* f, A... a) { return snprintf(d, size, f, a...); }
template <class... A> inline int _snprintf_s(char* d, size_t size, char const* f, A... a) { return snprintf(d, size, f, a...); }
