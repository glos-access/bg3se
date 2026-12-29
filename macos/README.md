# The extender in the Mac game

This folder builds the same extender as a library for the native Mac version of Baldur's Gate 3 (Steam, Apple silicon).
Client and server Lua, Osiris, the interface, the graph and navigation libraries, speech, sounds, keys and controllers work.

The Mac program carries the names of its C++ functions, which the Windows program does not. So nothing is searched for by
patterns and no address is written down: 139 functions and variables are bound by name (`bindings.txt`), and the interface
library's functions come from the game when the library is loaded. Checked with game version 4.1.1.7854485.

How it was found out, with the evidence for every layout and call: `notes/macos-port.md` in
[BG3Access](https://github.com/glos-access/BG3Access).

## Building

You need a Mac with Apple silicon, Apple's Command Line Tools (`xcode-select --install`) and CMake 3.24 or newer. Xcode is
not needed, and neither is the game.

Inside BG3Access one script does everything: `tools/macos/build-native.sh`. By hand it is:

1. `macos/pull-externals.sh` fetches the outside libraries into `External/`, builds protobuf and makes the generated
   sources. It is what `first-time-setup.bat` is for Windows, with the same folder names.
2. `cmake -S macos -B <build folder>`
3. `cmake --build <build folder> -j 4`. A file takes up to 1 GB of memory to compile.

Prism's headers are expected where BG3Access has them, in `../prism`, and the one its build makes in `../../build/macos/prism`.
`-DPRISM="<folder>;<folder>"` names other places. At run time `libprism.dylib` lies beside `libbg3access.dylib`.

## Starting

The game gets the library with `DYLD_INSERT_LIBRARIES`; nothing in the game's folder is changed.
`tools/macos/start-game.sh` in BG3Access does it for tests, the installer app there for players.

- Log: `~/Library/Application Support/BG3Access/extender.log`, and the five before it.
- Settings: `ScriptExtenderSettings.json` in the same folder.
- Console: `nc -U "$HOME/Library/Application Support/BG3Access/console"`, open to the same user alone.
- `BG3ACCESS_TEST=1` is a silent test mode: speech goes to the log alone, and the console takes `!key`, `!flags`, `!pad` and `!peek`.

## What is where

- `Main.mm`: the start, before the game's own `main()`.
- `Symbols.cpp`: names to addresses, out of the running program's symbol table.
- `bindings.txt`, `bind.py`, `Bindings.inl`, `Bindings.cpp`: which functions the extender takes, and the calls whose form differs.
- `Hook.cpp`: inline hooks for arm64, in place of Detours.
- `compat/` and `Platform.cpp`: the Windows types and functions the shared code uses. `compat/lua-locale.h` keeps Lua at the
  rules of the "C" locale.
- `DataLibraries.cpp`, `OsirisWrappers.cpp`: the Mac's side of the files of the same names in `GameHooks/`.
- `Input.mm`, `Modifiers.h`, `Keys.h`, `KeyLabels.mm`, `InputBindings.inl`: keys at the game's own window, before the game sees them.
- `Pad.cpp`: controllers and the mouse.
- `Speech.cpp`, `SpeechPacing.h`, `VoiceOver.cpp`: Prism, and the queue that VoiceOver does not have.
- `TargetChecks.inl`, `FlightPath.inl`: hit chance, target, sight and flight path checks in the form Windows calls them.
- `ExtenderFolder.cpp`: where `Ext.IO` keeps its files; not in Documents, which macOS may move to iCloud.
- `CrashReporting.cpp`: the place of a crash, written to the log. Nothing is sent.
- `ConsoleSocket.cpp`: the console. `NullBackend.inl`: mod windows that answer but are not drawn.
- `tests/`: tests without the game; `probes/macos/checks.sh` in BG3Access builds and runs them.

## When you change shared code

- What only the Mac compiles stands in `#if defined(__APPLE__)`. `unifdef -U__APPLE__ <file>` shows a file as Windows has it.
- After new members in `GameDefinitions/`: run `macos/pull-externals.sh` again. `make_property_map.py` keeps the condition of a
  member that only one of the two programs has.
- After a change to `bindings.txt`: `python3 macos/bind.py <BG3Access>/probes/macos/look.py`. It needs the installed game and the
  index `look.py` makes of it.
- After a game update: the same command with `--names` says which names are gone. A name that is there may still have
  another form; compare it with `look.py code`.
- `DEBUG`, `ERR` and the others in `CoreLib/Utils.h` use `, ##__VA_ARGS__`, which both compilers know. Microsoft's default
  preprocessor has no `__VA_OPT__`.

## Not there

- The updater, the upload of crash reports, Optick.
- The picture of mod windows. They exist, answer and are read.
- `Sync` of passives and interrupts, and `SetRawAttribute`. They answer with an error in the log.
- Blend shape weights, and the names inside three nested variants (`notes/macos-port.md`, "Empty bases").
