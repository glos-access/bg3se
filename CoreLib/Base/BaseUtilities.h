#pragma once

#include <cstdint>
#include <cassert>
#include <type_traits>
#include <iostream>
#include <chrono>

// The game keeps data of different threads on lines of their own: 64 bytes on Windows, 128 on Apple silicon.
#if defined(__APPLE__)
#define SE_CACHE_LINE 128
#else
#define SE_CACHE_LINE 64
#endif

// A listener class of the game has a second table of functions on Windows, for its base class; the
// Mac's compiler lets both share the first one.
#if defined(__APPLE__)
#define SE_LISTENER_BASE(name)
#else
#define SE_LISTENER_BASE(name) void* name;
#endif

#define BEGIN_SE() namespace bg3se {
#define END_SE() }

#define BEGIN_NS(ns) namespace bg3se::ns {
#define END_NS() }

#define BEGIN_BARE_NS(ns) namespace ns {
#define END_BARE_NS() }

#if defined(NDEBUG)
#if defined(SE_RELEASE_ASSERTS)
#define se_assert(x) if (!(x)) [[unlikely]] { bg3se::AssertionFailed(#x); }
#else
#define se_assert(x)
#endif
#else
#define se_assert(x) assert(x)
#endif

BEGIN_SE()

__declspec(noinline) void AssertionFailed(char const* expr);

template <class>
// false value attached to a dependent name (for static_assert)
constexpr bool AlwaysFalse = false;


// Helper struct to allow function overloading without (real) template-dependent parameters
template <class>
struct Overload {};

// Base class for game objects that cannot be copied.
template <class T>
class Noncopyable
{
public:
    inline Noncopyable() = default;

    Noncopyable(const Noncopyable&) = delete;
    T& operator = (const T&) = delete;
    Noncopyable(Noncopyable&&) = delete;
    T& operator = (T&&) = delete;
};

class ProtectedGameObjectBase {};

// Base class for game objects that are managed entirely
// by the game and we cannot create/copy them.
template <class T>
#if defined(__APPLE__)
// No base of one type for all: two of them cannot lie at one address there, which would move the
// first member of a class when it is such an object too.
class ProtectedGameObject
#else
class ProtectedGameObject : public ProtectedGameObjectBase
#endif
{
public:
    ProtectedGameObject(const ProtectedGameObject&) = delete;
    T& operator = (const T&) = delete;
    ProtectedGameObject(ProtectedGameObject&&) = delete;
    T& operator = (T&&) = delete;

protected:
    ProtectedGameObject() = delete;
    //~ProtectedGameObject() = delete;
};


inline constexpr uint64_t Hash(uint8_t v)
{
    return v;
}

inline constexpr uint64_t Hash(uint16_t v)
{
    return v;
}

inline constexpr uint64_t Hash(uint32_t v)
{
    return v;
}

inline constexpr uint64_t Hash(int32_t v)
{
    return v;
}

inline constexpr uint64_t Hash(uint64_t v)
{
    return v;
}

inline constexpr uint64_t Hash(int64_t v)
{
    return (uint64_t)v;
}

#if defined(__APPLE__)
// size_t and uintptr_t are "long" types of their own there, next to the 64-bit "long long".
inline constexpr uint64_t Hash(unsigned long v)
{
    return v;
}

inline constexpr uint64_t Hash(long v)
{
    return (uint64_t)v;
}
#endif

inline constexpr uint64_t Hash(float v)
{
    if (v >= 9.223372e18f) {
        v -= 9.223372e18f;
        if (v < 9.223372e18f) {
            return 0x8000000000000000ull | (uint32_t)(int32_t)v;
        }
    }
    
    return (uint32_t)(int32_t)v;
}

template <class T> requires std::is_enum_v<T>
inline uint64_t Hash(T v)
{
    return Hash(std::underlying_type_t<T>(v));
}

template <class T> requires std::is_pointer_v<T>
inline uint64_t Hash(T v)
{
    return Hash(std::uintptr_t(v));
}

// See https://github.com/google/cityhash/blob/master/src/city.h#L101
inline constexpr uint64_t HashMix(uint64_t x, uint64_t y)
{
    constexpr uint64_t K = 0x9ddfea08eb382d69ull;

    uint64_t r1 = K * (x ^ y);
    uint64_t r2 = r1 ^ (r1 >> 47);
    uint64_t r3 = (y ^ r2) * K;
    return K * (r3 ^ (r3 >> 47));
}

template <class T1, class T2>
inline uint64_t HashMulti(T1 const& a, T2 const& b)
{
    return HashMix(Hash(a), Hash(b));
}

template <class T1, class T2, class T3>
inline uint64_t HashMulti(T1 const& a, T2 const& b, T3 const& c)
{
    auto h1 = HashMix(Hash(a), Hash(b));
    return HashMix(h1, Hash(c));
}

template <class T1, class T2, class T3, class T4>
inline uint64_t HashMulti(T1 const& a, T2 const& b, T3 const& c, T4 const& d)
{
    auto h1 = HashMix(Hash(a), Hash(b));
    auto h2 = HashMix(h1, Hash(c));
    return HashMix(h2, Hash(d));
}

template <class T>
struct OverrideableProperty
{
    using Type = T;

    T Value;
    bool IsOverridden;
};

enum PropertyOperationResult
{
    Success,
    NoSuchProperty,
    ReadOnly,
    UnsupportedType,
    Unknown
};

enum class DebugMessageType
{
    Debug,
    Info,
    Osiris,
    Warning,
    Error
};

void LSAcquireSRWLockExclusive(PSRWLOCK SRWLock);

struct SRWLockPin
{
    inline SRWLockPin(PSRWLOCK SRWLock)
        : Lock(SRWLock)
    {
        LSAcquireSRWLockExclusive(Lock);
    }
    
    inline ~SRWLockPin()
    {
        ReleaseSRWLockExclusive(Lock);
    }

    PSRWLOCK Lock;
};

class PerfTimer
{
public:
    inline PerfTimer()
    {
        start_ = std::chrono::high_resolution_clock::now();
    }
    
    inline long long time() const
    {
        auto now = std::chrono::high_resolution_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(now - start_).count();
    }

private:
    std::chrono::high_resolution_clock::time_point start_;
};

END_SE()
