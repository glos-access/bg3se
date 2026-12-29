# The extender for macOS: macos/pull-externals.sh once, then cmake -S macos -B <build folder>. Prism lies beside this
# folder, as in BG3Access, whose tools/macos/build-native.sh takes all the steps; see macos/README.md.
cmake_minimum_required(VERSION 3.24)
project(BG3AccessExtender C CXX OBJCXX)
set(CMAKE_OSX_ARCHITECTURES arm64)
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
get_filename_component(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
set(DEPS ${ROOT}/External CACHE PATH "Folder with glm, Noesis, rapidjson and the others")
set(PRISM ${ROOT}/../prism/include ${ROOT}/../../build/macos/prism/generated/include CACHE STRING "Include folders of Prism and of its build")
if(NOT EXISTS ${DEPS}/protobuf-build)
    message(FATAL_ERROR "The outside libraries are not in ${DEPS}: run macos/pull-externals.sh first")
endif()
set(SE ${ROOT}/BG3Extender)

# The same files as the Windows project, without its loader, updater and crash reporter.
file(READ ${SE}/BG3Extender.vcxproj PROJECT_FILE)
string(REGEX MATCHALL "ClCompile Include=\"[^\"]+\"" ENTRIES "${PROJECT_FILE}")
set(SOURCES)
foreach(ENTRY ${ENTRIES})
    string(REGEX REPLACE "ClCompile Include=\"([^\"]+)\"" "\\1" FILE "${ENTRY}")
    string(REPLACE "\\" "/" FILE "${FILE}")
    if(NOT FILE MATCHES "^\\.\\.|tinyxml2|dllmain|DWriteWrapper|CrashReporter|stdafx")
        list(APPEND SOURCES ${SE}/${FILE})
    endif()
endforeach()
list(APPEND SOURCES ${ROOT}/CoreLib/Base/Base.cpp ${ROOT}/CoreLib/Console.cpp ${ROOT}/CoreLib/Utils.cpp ${ROOT}/CoreLib/MurmurHash3.cpp)
file(GLOB MAC_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.mm)

# Lua as C++: its errors are exceptions there, and the extender relies on destructors running.
file(GLOB LUA_SOURCES ${DEPS}/lua/src/*.c)
list(FILTER LUA_SOURCES EXCLUDE REGEX "/(lua|luac)\\.c$")
# lua-locale.h: with the rules of the "C" locale, whatever locale the game sets.
set(LUA_LOCALE ${CMAKE_CURRENT_SOURCE_DIR}/compat/lua-locale.h)
set_source_files_properties(${LUA_SOURCES} PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xc++;-w;-include;${LUA_LOCALE}" OBJECT_DEPENDS ${LUA_LOCALE})
set(IMGUI ${DEPS}/imgui)

add_library(bg3access SHARED ${SOURCES} ${MAC_SOURCES} ${LUA_SOURCES}
    ${IMGUI}/imgui.cpp ${IMGUI}/imgui_demo.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
    ${DEPS}/lz4/lib/lz4.c ${DEPS}/FastLZ/fastlz.c)
target_include_directories(bg3access PRIVATE ${ROOT}/macos/compat ${SE} ${ROOT} ${ROOT}/macos)
target_include_directories(bg3access SYSTEM PRIVATE ${DEPS}/glm
    ${DEPS}/NoesisGUI-NativeSDK-win-3.1.7-Indie/Include ${DEPS}/rapidjson/include ${DEPS}/SDL/include
    ${IMGUI} ${DEPS}/lua/src ${DEPS}/optick/src ${DEPS}/protobuf/src ${DEPS}/protobuf-build/_deps/absl-src
    ${DEPS}/protobuf/third_party/utf8_range ${PRISM})
# The first one: the game's variants keep the number of the stored type in one byte, libc++ takes four without it.
target_compile_definitions(bg3access PRIVATE _LIBCPP_ABI_VARIANT_INDEX_TYPE_OPTIMIZATION _UNICODE UNICODE ENABLE_UI ENABLE_SDL NS_STATIC_LIBRARY OSI_EOCAPP
    BG3SE_MACOS GLM_FORCE_ALIGNED_GENTYPES _MSC_EXTENSIONS IMGUI_DISABLE_OBSOLETE_FUNCTIONS LUA_USE_MACOSX)
target_compile_options(bg3access PRIVATE -w -gline-tables-only
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fms-extensions -fdeclspec> $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
file(GLOB_RECURSE LUA_SCRIPTS ${SE}/LuaScripts/*)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/Lua.bundle
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/bundle.py ${SE}/LuaScripts ${CMAKE_BINARY_DIR}/Lua.bundle
    DEPENDS ${LUA_SCRIPTS} ${CMAKE_CURRENT_SOURCE_DIR}/bundle.py)
add_custom_target(lua-bundle DEPENDS ${CMAKE_BINARY_DIR}/Lua.bundle)
add_dependencies(bg3access lua-bundle)

file(GLOB_RECURSE PROTOBUF ${DEPS}/protobuf-build/*.a)
target_link_libraries(bg3access PRIVATE ${PROTOBUF} "-framework Foundation" "-framework AppKit" "-framework Carbon"
    "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreFoundation")
# The interface functions come from the game itself, by their names, when the library is loaded.
target_link_options(bg3access PRIVATE -Wl,-undefined,dynamic_lookup -Wl,-dead_strip
    -Wl,-sectcreate,__DATA,__luabundle,${CMAKE_BINARY_DIR}/Lua.bundle)
