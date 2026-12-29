#include "stdafx.h"
#include <CoreLib/Base/Base.h>
#include <Shlwapi.h>
#include <filesystem>
#if defined(__APPLE__)
#include <mach-o/getsect.h>
#endif

BEGIN_SE()

STDString ToUTF8(WStringView s)
{
    int size = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0, NULL, NULL);
    STDString converted;
    converted.resize(size);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), converted.data(), (int)converted.size(), NULL, NULL);
    return converted;
}

STDWString FromUTF8(StringView s)
{
    int size = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    STDWString converted;
    converted.resize(size);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), converted.data(), (int)converted.size());
    return converted;
}

std::string ToStdUTF8(std::wstring_view s)
{
    int size = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0, NULL, NULL);
    std::string converted;
    converted.resize(size);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), converted.data(), (int)converted.size(), NULL, NULL);
    return converted;
}

std::wstring FromStdUTF8(std::string_view s)
{
    int size = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    std::wstring converted;
    converted.resize(size);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), converted.data(), (int)converted.size());
    return converted;
}

#if defined(__APPLE__)
// The built-in Lua files, linked into the library as a section of their own.
std::optional<std::string> GetExeResource(int)
{
    unsigned long size{ 0 };
    auto data = getsectiondata((mach_header_64 const*)gCoreLibPlatformInterface.ThisModule, "__DATA", "__luabundle", &size);
    return data ? std::string((char const*)data, size) : std::optional<std::string>{};
}
#else
std::optional<std::string> GetExeResource(int resourceId)
{
    auto hResource = FindResource(gCoreLibPlatformInterface.ThisModule, MAKEINTRESOURCE(resourceId), L"SCRIPT_EXTENDER");

    if (hResource) {
        auto hGlobal = LoadResource(gCoreLibPlatformInterface.ThisModule, hResource);
        if (hGlobal) {
            auto resourceData = LockResource(hGlobal);
            if (resourceData) {
                DWORD resourceSize = SizeofResource(gCoreLibPlatformInterface.ThisModule, hResource);
                std::string contents;
                contents.resize(resourceSize);
                memcpy(contents.data(), resourceData, resourceSize);
                return contents;
            }
        }
    }

    return {};
}
#endif

void Debug(DebugMessageType type, _In_z_ _Printf_format_string_ char const* fmt, ...)
{
    if (gCoreLibPlatformInterface.GlobalConsole) {
        va_list args;
        va_start(args, fmt);
        char buf[1024];
        _vsnprintf_s(buf, std::size(buf), _TRUNCATE, fmt, args);
        va_end(args);
        gCoreLibPlatformInterface.GlobalConsole->Print(type, buf);
    }
}

void DebugLocal(DebugMessageType type, _In_z_ _Printf_format_string_ char const* fmt, ...)
{
    if (gCoreLibPlatformInterface.GlobalConsole) {
        va_list args;
        va_start(args, fmt);
        char buf[1024];
        _vsnprintf_s(buf, std::size(buf), _TRUNCATE, fmt, args);
        va_end(args);
        gCoreLibPlatformInterface.GlobalConsole->LocalPrint(type, buf);
    }
}

void TryDebugBreak()
{
#if defined(_DEBUG)
    if (IsDebuggerPresent() && gCoreLibPlatformInterface.EnableDebugBreak) {
        DebugBreak();
    }
#endif
}

[[noreturn]]
void Fail(char const * reason)
{
    ERR("%s", reason);
    TryDebugBreak();
    MessageBoxA(NULL, reason, "BG3 Script Extender Error", MB_OK | MB_ICONERROR);
    TerminateProcess(GetCurrentProcess(), 1);
}

bool TryCreateDirectory(std::wstring const& path)
{
    if (!PathFileExistsW(path.c_str())) {
        return CreateDirectoryW(path.c_str(), NULL) == TRUE;
    } else {
        return true;
    }
}

bool SaveFile(std::wstring const& path, std::vector<uint8_t> const& body)
{
    std::ofstream f(std::filesystem::path(path), std::ios::binary | std::ios::out);
    if (!f.good()) {
        return false;
    }

    f.write(reinterpret_cast<char const*>(body.data()), body.size());
    return f.good();
}

bool SaveFile(std::wstring const& path, std::string_view body)
{
    std::ofstream f(std::filesystem::path(path), std::ios::binary | std::ios::out);
    if (!f.good()) {
        return false;
    }

    f.write(body.data(), body.size());
    return f.good();
}

bool LoadFile(std::wstring const& path, std::vector<uint8_t>& body)
{
    std::ifstream f(std::filesystem::path(path), std::ios::in | std::ios::binary);
    if (f.good()) {
        f.seekg(0, std::ios::end);
        auto size = f.tellg();
        f.seekg(0, std::ios::beg);

        body.resize(size);
        f.read(reinterpret_cast<char*>(body.data()), size);
        return f.good();
    }

    return false;
}

bool LoadFile(std::wstring const& path, std::string& body)
{
    std::ifstream f(std::filesystem::path(path), std::ios::in | std::ios::binary);
    if (f.good()) {
        f.seekg(0, std::ios::end);
        auto size = f.tellg();
        f.seekg(0, std::ios::beg);

        body.resize(size);
        f.read(body.data(), size);
        return f.good();
    }

    return false;
}

void const* ResolveRealFunctionAddress(void const * ptr)
{
#if defined(__APPLE__)
    return ptr;
#else
    auto p = (uint8_t const*)ptr;

    // Unconditional jump
    if (p[0] == 0xE9) {
        int32_t relOffset = *reinterpret_cast<int32_t const *>(p + 1);
        return p + relOffset + 5;
    }

    // Resolve function pointer through relocations
    auto end = p + 64;
    for (; p < end; p++)
    {
        // Look for the instruction "cmp qword ptr [rip+xxxxxx], 0"
        if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0x3d && p[6] == 0x00 &&
            // Look for the instruction "jmp xxxx"
            p[13] == 0xe9)
        {
            int32_t relOffset = *reinterpret_cast<int32_t const *>(p + 14);
            return p + relOffset + 18;
        }
    }

    // Could not find any relocations
    return ptr;
#endif
}

END_SE()
