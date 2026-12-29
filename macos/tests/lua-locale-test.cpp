// Offline test of compat/lua-locale.h: Lua behaves as in the "C" locale although the program has another one.
// Build: D=<deps>/lua-dos/src; L="clang++ -w -O1 -DLUA_USE_MACOSX -I $D"
//   for f in $(ls $D/*.c | grep -vE '/(lua|luac)\.c$'); do $L -x c++ -include ../compat/lua-locale.h -c $f -o $(basename $f).o; done
//   $L -std=c++20 lua-locale-test.cpp *.c.o -o lua-locale-test
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include <initializer_list>
#include <clocale>
#include <cstdio>
#include <cstdlib>
// What the extender supplies to its Lua.
void nse_lua_report_handled_error(lua_State*) {}
void NoStringCache(lua_State*, TString*) {}
int main()
{
    int failed = 0;
    for (auto name : { "C", "en_US.UTF-8", "de_DE.UTF-8", "ru_RU.UTF-8", "fr_FR.UTF-8" }) {
        if (!std::setlocale(LC_ALL, name)) { printf("no locale %s here\n", name); continue; }
        auto L = luaL_newstate();
        lua_setup_strcache(L, NoStringCache, NoStringCache);
        luaL_openlibs(L);
        auto bad = luaL_dostring(L, R"(
            local nbsp, r, a = "\xC2\xA0", "\xD0\xA0", "\xC3\xA0"
            assert(("des 1." .. nbsp .. "Grades"):gsub("%s+", " ") == "des 1." .. nbsp .. "Grades", "no-break space")
            assert((r .. "ука"):gsub("%s+", " ") == r .. "ука", "Russian R")
            assert(("voil" .. a .. " !"):gsub("^%s+", ""):gsub("%s+$", "") == "voil" .. a .. " !", "French a")
            assert((" \t\r\nx "):gsub("%s", "") == "x", "plain spaces")
            assert(("ÄÖÜ GROSS"):lower() == "ÄÖÜ gross" and ("äöü klein"):upper() == "äöü KLEIN", "letters")
            for i = 128, 255 do local c = string.char(i); for k in ("acdglpsuwx"):gmatch(".") do assert(not c:find("%" .. k), i .. k) end end
            for i = 0, 127 do local c = string.char(i); assert((c:find("%w") ~= nil) == (c:find("[0-9A-Za-z]") ~= nil), i); assert((c:find("%p") ~= nil) == (i > 32 and i < 127 and not c:find("%w")), i) end
            assert(string.format("%.1f", 3) == "3.0" and tostring(2.5) == "2.5" and tonumber("2.5") == 2.5 and tonumber("2,5") == nil, "numbers")
            assert(load("return 0.25")() == 0.25 and #string.format("%5.2f|%d|%s", 1.5, 7, "ä") == 10, "source and formats")
            assert(("a" < "b") and not ("b" < "B") and ("z" < "ä"), "order")
        )");
        if (bad) { printf("FAIL %s: %s\n", name, lua_tostring(L, -1)); ++failed; } else printf("ok   %s\n", name);
        lua_close(L);
    }
    printf("%s\n", failed ? "failed" : "all passed");
    return failed != 0;
}
