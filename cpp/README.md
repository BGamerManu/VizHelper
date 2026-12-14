# VizHelper, C++ port (public testing)

A C++ rewrite of VizHelper meant to behave like the Lua / LÖVE program in the repository root, which is kept unchanged.
It talks the same network protocol, so it also works with the Lua Viz2.0.

## Build

Install MinGW-w64 (g++), CMake, Ninja and git, then run `build.bat`. It downloads the libraries into `cpp/deps`
(checked by SHA-256) and writes the program to `cpp/build/VizHelper/`.

## Known differences from the Lua version

- ImGui windows cannot be docked, and `imgui.ini` is shared with the Lua version: its saved layout may be lost.
- Where the Lua version would show the LÖVE error screen, this one ignores the operation and carries on.
- A Viz2.0 that disappears within seconds of connecting is noticed sooner (a few seconds instead of about 40).
- Saved data is the same, in `%APPDATA%\LOVE\VizHelper`, and both versions can read it.
