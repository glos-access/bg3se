#pragma once
// For Lua's own sources alone; CMakeLists.txt puts it in front of each of them.
//
// The game calls setlocale(LC_ALL, ""). In a UTF-8 locale macOS counts the bytes from 0x80 on among the letters and spaces:
// A0 is a space there, and it is the second byte of the no-break space, of "à" and of the Russian "Р". "%s" in a Lua
// pattern then cut such a character in half, and string.lower changed bytes in the middle of one. With a German locale
// numbers were written with a comma, which nothing that reads them back expects. On Windows the extender stays in the
// "C" locale. So Lua here has the rules of that locale, whatever the game sets.
#include <ctype.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlocale.h>

static inline int bg3_isdigit(int c) { return c >= '0' && c <= '9'; }
static inline int bg3_islower(int c) { return c >= 'a' && c <= 'z'; }
static inline int bg3_isupper(int c) { return c >= 'A' && c <= 'Z'; }
static inline int bg3_isalpha(int c) { return bg3_islower(c) || bg3_isupper(c); }
static inline int bg3_isalnum(int c) { return bg3_isalpha(c) || bg3_isdigit(c); }
static inline int bg3_isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static inline int bg3_iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7f; }
static inline int bg3_isgraph(int c) { return c > 0x20 && c < 0x7f; }
static inline int bg3_ispunct(int c) { return bg3_isgraph(c) && !bg3_isalnum(c); }
static inline int bg3_isxdigit(int c) { return bg3_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline int bg3_tolower(int c) { return bg3_isupper(c) ? c + ('a' - 'A') : c; }
static inline int bg3_toupper(int c) { return bg3_islower(c) ? c - ('a' - 'A') : c; }

#undef isdigit
#undef islower
#undef isupper
#undef isalpha
#undef isalnum
#undef isspace
#undef iscntrl
#undef isgraph
#undef ispunct
#undef isxdigit
#undef tolower
#undef toupper
#define isdigit bg3_isdigit
#define islower bg3_islower
#define isupper bg3_isupper
#define isalpha bg3_isalpha
#define isalnum bg3_isalnum
#define isspace bg3_isspace
#define iscntrl bg3_iscntrl
#define isgraph bg3_isgraph
#define ispunct bg3_ispunct
#define isxdigit bg3_isxdigit
#define tolower bg3_tolower
#define toupper bg3_toupper

// No locale at all is the "C" locale in these functions (man xlocale).
#undef snprintf
#undef strtod
#define snprintf(text, size, ...) snprintf_l(text, size, NULL, __VA_ARGS__)
#define strtod(text, end) strtod_l(text, end, NULL)
#define strcoll(a, b) strcmp(a, b)
#define lua_getlocaledecpoint() '.'
