#!/bin/bash
# pull-externals.sh: fetches what the Mac build needs from outside into External/, builds protobuf and makes the generated
# sources. What first-time-setup.bat is for Windows, with the same folders. What is there already is kept, so it can run
# before every build; run it after a change to GameDefinitions or to a .proto file.
# Needs Apple's Command Line Tools (clang, git, python3) and CMake 3.24 or newer; CMAKE=<path> names one outside the PATH.
set -euo pipefail
cd "$(dirname "$0")/../External"
cmake=${CMAKE:-cmake}; jobs=${JOBS:-$(sysctl -n hw.perflevel0.physicalcpu)}
command -v "$cmake" >/dev/null || { echo "CMake is missing. Get it from https://cmake.org/download/ or set CMAKE=<path to cmake>." >&2; exit 1; }

repo() { # folder, address, commit
    if [ ! -d "$1/.git" ]; then git init -q "$1"; git -C "$1" remote add origin "$2"; fi
    if [ "$(git -C "$1" rev-parse -q --verify HEAD || true)" != "$3" ]; then
        git -C "$1" fetch -q --depth 1 origin "$3"
        git -C "$1" checkout -q --detach FETCH_HEAD
        echo "$1 at ${3:0:8}"
    fi
}
archive() { # file it brings, address, SHA-256, folder, leading folders to leave out
    [ ! -e "$1" ] || return 0
    local file; file=$(mktemp)
    curl -fsSL --retry 3 --max-time 300 -o "$file" "$2"
    if [ "$(shasum -a 256 "$file" | cut -d' ' -f1)" != "$3" ]; then echo "Not the file expected: $2" >&2; exit 1; fi
    mkdir -p "$4"; tar -xf "$file" -C "$4" --strip-components "$5"; rm -f "$file"
    if [ ! -e "$1" ]; then echo "$2 brought no $1" >&2; exit 1; fi
    echo "$1"
}

# The commits and archives are those of pull-externals.bat; what floats there stands at the commit the port was made with.
pids=()
repo bcdec https://github.com/iOrange/bcdec 80859ed3b7afb1c527a2a99d70c61457bea72d0c & pids+=($!)
repo FastLZ https://github.com/ariya/FastLZ 4f20f54d46f5a6dd4fae4def134933369b7602d2 & pids+=($!)
repo glm https://github.com/g-truc/glm 8d1fd52e5ab5590e2c81768ace50c72bae28f2ed & pids+=($!)
repo imgui https://github.com/Norbyte/imgui 0c44880d5f783e83d0e086a9dfc5d8caf055051a & pids+=($!)
repo lua https://github.com/Norbyte/lua-dos 4fff4e19954f927a0478055306dadaf71bba02b2 & pids+=($!)
repo lz4 https://github.com/lz4/lz4 ebb370ca83af193212df4dcbadcc5d87bc0de2f0 & pids+=($!)
repo optick https://github.com/Norbyte/optick a84a9ac6b23a4cf4ab21ac3d98e05aa475dab34c & pids+=($!)
repo protobuf https://github.com/protocolbuffers/protobuf f377bfefc5e2cfab68b816903c25b23e091c439d & pids+=($!)
repo rapidjson https://github.com/tencent/rapidjson 24b5e7a8b27f42fa16b96fc70aade9106cf7102f & pids+=($!)
repo stb https://github.com/nothings/stb 7023e273f1513b68b8d4086077c6faca555d50df & pids+=($!)
archive NoesisGUI-NativeSDK-win-3.1.7-Indie/Include/NsGui/FrameworkElement.h \
    https://bg3se-updates.norbyte.dev/Stuff/NoesisGUI-NativeSDK-win-3.1.7-Indie.zip 0a23696db368dd8e9fe9ccacc628d4b168c76060ba503cf4e0ec1c0de9528c2a . 0 & pids+=($!)
archive SDL/include/SDL.h https://github.com/libsdl-org/SDL/releases/download/release-2.30.6/SDL2-devel-2.30.6-VC.zip \
    65cf810ec730a127f271076ec98d4011177f6ed655d4fc8a94c0bb8dad400922 SDL 1 & pids+=($!)
archive protoc/bin/protoc https://github.com/protocolbuffers/protobuf/releases/download/v36.1/protoc-36.1-osx-aarch_64.zip \
    de56d57afe30c5d191b11d24ff93dd4025728d7fb43b773886b2d3613e0bdbb2 protoc 0 & pids+=($!)
failed=0; for pid in "${pids[@]}"; do wait "$pid" || failed=1; done
if [ $failed -ne 0 ]; then echo "Not everything could be fetched; see above, then start again." >&2; exit 1; fi

if [ ! -f protobuf-build/libprotobuf-lite.a ]; then
    "$cmake" -S protobuf -B protobuf-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_STANDARD=23 \
        -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -Dprotobuf_BUILD_TESTS=OFF \
        -Dprotobuf_BUILD_PROTOC_BINARIES=OFF -Dprotobuf_BUILD_LIBPROTOC=OFF -Dprotobuf_BUILD_LIBUPB=OFF -Dprotobuf_BUILD_SHARED_LIBS=OFF
    "$cmake" --build protobuf-build --target libprotobuf-lite -j "$jobs"
fi
python3 ../macos/noesis-headers.py NoesisGUI-NativeSDK-win-3.1.7-Indie/Include

# A file that comes out as it was keeps its date, or the next build would compile everything that includes it.
cd ../BG3Extender
before=$(mktemp -d); trap 'rm -rf "$before"' EXIT
generated() { find GameDefinitions/Generated Extender Lua Osiris -type f \( -path '*/Generated/*' -o -name '*.pb.h' -o -name '*.pb.cc' \) 2>/dev/null; }
generated | tar -cf - -T - 2>/dev/null | tar -xpf - -C "$before"
for script in make_enumerations.py make_events.py make_property_map.py; do python3 "$script"; done
for proto in Extender/Shared/ExtenderProtocol.proto Lua/Debugger/LuaDebug.proto Osiris/Debugger/osidebug.proto; do ../External/protoc/bin/protoc --cpp_out=. "$proto"; done
generated | while IFS= read -r file; do if cmp -s "$before/$file" "$file"; then cp -p "$before/$file" "$file"; else echo "made $file"; fi; done
echo "Ready to build: cmake -S macos -B <build folder>, then cmake --build <build folder> -j $jobs"
