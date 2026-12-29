// What is printed on the keys of four of the system's own keyboard layouts, whatever layout this Mac uses.
#import <Carbon/Carbon.h>
#import <Foundation/Foundation.h>
#include <SDL_scancode.h>
#include <macos/KeyLabels.h>
#include <cstdio>
#include <cstdlib>
#if __has_include(<Extender/Client/KeySign.h>)
#include <Extender/Client/KeySign.h>
#endif

using namespace bg3se;

static int Checks = 0;
static void Check(bool ok, char const* what) { ++Checks; if (!ok) { printf("FAILED: %s\n", what); exit(1); } }

static void Use(NSString* name)
{
    auto list = (NSArray*)CFBridgingRelease(TISCreateInputSourceList(
        (__bridge CFDictionaryRef)@{ (__bridge id)kTISPropertyInputSourceID: [@"com.apple.keylayout." stringByAppendingString:name] }, true));
    Check(list.count == 1, name.UTF8String);
    auto data = (CFDataRef)TISGetInputSourceProperty((__bridge TISInputSourceRef)list[0], kTISPropertyUnicodeKeyLayoutData);
    Check(data != nullptr, "the layout has data");
    macos::ReadKeyLabels(CFDataGetBytePtr(data));
}

static bool Label(int key, char const* sign) { return macos::KeyLabel(key) == sign; }

int main()
{
    Use(@"German");
    Check(Label(SDL_SCANCODE_Y, "Z") && Label(SDL_SCANCODE_Z, "Y"), "Y and Z change places on a German keyboard");
    Check(Label(SDL_SCANCODE_LEFTBRACKET, "Ü") && Label(SDL_SCANCODE_MINUS, "ß") && Label(SDL_SCANCODE_SLASH, "-"), "umlaut, sharp s and hyphen");
    Check(Label(SDL_SCANCODE_1, "1") && Label(SDL_SCANCODE_RETURN, "") && Label(SDL_SCANCODE_F1, "") && Label(0, "") && Label(500, ""), "digits have a sign, Return and F1 none");
    Check(macos::TypedLetter(SDL_SCANCODE_LEFTBRACKET) == U'ü' && macos::TypedLetter(SDL_SCANCODE_Y) == U'z'
        && !macos::TypedLetter(SDL_SCANCODE_SLASH) && !macos::TypedLetter(SDL_SCANCODE_1), "a search by typing gets small letters only");
#if __has_include(<Extender/Client/KeySign.h>)
    auto sign = [](int key, wchar_t unit, bool letter) { auto found = keyboard::SignOn(key); return found && found->Unit == unit && found->Letter == letter; };
    Check(sign(SDL_SCANCODE_Y, L'Z', true) && sign(SDL_SCANCODE_LEFTBRACKET, L'Ü', true), "GetKeySign: letters as capitals");
    Check(sign(SDL_SCANCODE_MINUS, L'ß', true) && sign(SDL_SCANCODE_SLASH, L'-', false), "GetKeySign: the sharp s has no capital, the hyphen is no letter");
    Check(sign(SDL_SCANCODE_EQUALS, L'´', false), "GetKeySign: a dead key by its accent");
    Check(!keyboard::SignOn(SDL_SCANCODE_RETURN) && !keyboard::SignOn(SDL_SCANCODE_1), "GetKeySign: nothing for Return and the digits");
#endif
    Use(@"French");
    Check(Label(SDL_SCANCODE_Q, "A") && Label(SDL_SCANCODE_A, "Q") && Label(SDL_SCANCODE_SEMICOLON, "M"), "a French keyboard");
#if __has_include(<Extender/Client/KeySign.h>)
    Check(sign(SDL_SCANCODE_Q, L'A', true) && sign(SDL_SCANCODE_APOSTROPHE, L'ù', true), "GetKeySign: an accented letter as it is printed");
#endif
    Use(@"US");
    Check(Label(SDL_SCANCODE_Y, "Y") && Label(SDL_SCANCODE_LEFTBRACKET, "[") && Label(SDL_SCANCODE_SEMICOLON, ";"), "an American keyboard");
    Use(@"Russian");
    Check(Label(SDL_SCANCODE_Q, "Й") && macos::TypedLetter(SDL_SCANCODE_Q) == U'й', "a Russian keyboard");
#if __has_include(<Extender/Client/KeySign.h>)
    Check(!keyboard::SignOn(SDL_SCANCODE_Q), "GetKeySign: nothing without Latin letters, those keys keep their Latin names");
#endif
    macos::ReadKeyLabels(nullptr);
    Check(Label(SDL_SCANCODE_Q, ""), "no layout, no signs");
    macos::ReadKeyLabels();
#if __has_include(<Extender/Client/KeySign.h>)
    printf("%d checks passed, GetKeySign among them\n", Checks);
#else
    printf("%d checks passed; GetKeySign not there yet\n", Checks);
#endif
}
