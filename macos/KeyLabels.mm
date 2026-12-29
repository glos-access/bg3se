// What the player's keyboard prints on its keys. The mod knows a key by its place, and named it as an American keyboard does:
// on a German one Y and Z were the wrong way round.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#include <macos/KeyLabels.h>
#include <macos/Keys.h>
#include <iterator>
#include <mutex>
// Comes with glos-access/bg3se#20: the same question from Lua, Ext.Navigation.GetKeySign.
#if __has_include(<Extender/Client/KeySign.h>)
#include <Extender/Client/KeySign.h>
#endif

namespace {

std::mutex LabelLock;
struct Key
{
    std::string Label;
    char32_t Letter;
    char16_t Typed[2]; // without and with Shift; a dead key its accent; 0 for none
} Keys[SDL_SCANCODE_NONUSBACKSLASH + 1]; // by SDL scancode

NSString* Translate(void const* layout, uint16_t key, UInt16 action, UInt32 modifiers)
{
    UInt32 dead = 0;
    UniChar text[8];
    UniCharCount length = 0;
    auto status = UCKeyTranslate((UCKeyboardLayout const*)layout, key, action, modifiers, LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask,
        &dead, std::size(text), &length, text);
    return status == noErr && length > 0 && text[0] > ' ' ? [NSString stringWithCharacters:text length:length] : nil;
}

bool IsLetter(unichar unit) { return [NSCharacterSet.letterCharacterSet characterIsMember:unit]; }

}

void bg3se::macos::ReadKeyLabels(void const* layout)
{
    std::lock_guard lock(LabelLock);
    for (int code = SDL_SCANCODE_A; code < (int)std::size(Keys); ++code) {
        auto& entry = Keys[code] = {};
        if (!layout || code >= SDL_SCANCODE_RETURN && code <= SDL_SCANCODE_SPACE
            || code >= SDL_SCANCODE_CAPSLOCK && code < SDL_SCANCODE_NONUSBACKSLASH) continue;
        auto key = ScancodeToKey((SDL_Scancode)code);
        if (key == 0xffff) continue;
        for (auto shift : { 0, 1 }) {
            auto typed = Translate(layout, key, kUCKeyActionDown, shift ? shiftKey >> 8 : 0);
            if (typed) entry.Typed[shift] = [typed characterAtIndex:typed.length - 1];
        }
        auto sign = Translate(layout, key, kUCKeyActionDisplay, 0);
        if (!sign) continue;
        auto last = [sign.lowercaseString characterAtIndex:sign.lowercaseString.length - 1];
        if (IsLetter(last)) entry.Letter = last;
        if (![sign isEqualToString:@"ß"]) sign = sign.uppercaseString; // would be "SS"
        entry.Label = sign.UTF8String;
    }
}

void bg3se::macos::ReadKeyLabels()
{
    auto source = TISCopyCurrentKeyboardLayoutInputSource();
    auto data = source ? (CFDataRef)TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData) : nullptr;
    ReadKeyLabels(data ? CFDataGetBytePtr(data) : nullptr);
    if (source) CFRelease(source);
}

std::string bg3se::macos::KeyLabel(int scancode)
{
    std::lock_guard lock(LabelLock);
    return scancode > 0 && scancode < (int)std::size(Keys) ? Keys[scancode].Label : std::string();
}

char32_t bg3se::macos::TypedLetter(int scancode)
{
    std::lock_guard lock(LabelLock);
    return scancode > 0 && scancode < (int)std::size(Keys) ? Keys[scancode].Letter : 0;
}

#if __has_include(<Extender/Client/KeySign.h>)
// Stands in for the one in Extender/Client/SDL.cpp, which asks Windows. The rules for what counts are the header's.
std::optional<bg3se::keyboard::Sign> bg3se::keyboard::SignOn(int key)
{
    std::lock_guard lock(LabelLock);
    auto type = [](unsigned scan, bool shift) -> wchar_t {
        for (int code = SDL_SCANCODE_A; code < (int)std::size(Keys); ++code) if (ScanOf(code) == scan) return Keys[code].Typed[shift];
        return 0;
    };
    auto upper = [](wchar_t unit) -> wchar_t {
        auto small = (unichar)unit;
        auto capital = [NSString stringWithCharacters:&small length:1].uppercaseString;
        return capital.length == 1 ? [capital characterAtIndex:0] : unit; // the sharp s would be "SS"
    };
    return PrintedSign(key, type, upper, [](wchar_t unit) { return IsLetter((unichar)unit); });
}
#endif
