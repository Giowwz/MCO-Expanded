# MCO Expanded

Source code of `MCOExpanded.dll` 1.0.0, the SKSE plugin of MCO Expanded, for Skyrim 1.5.97, 1.6.1170 and 1.7.104. One DLL serves all three.
MCO Expanded adds new attacks, smoother controls and fixes to Attack - MCO. Download the mod on Nexus Mods: it also needs behavior and
animation files, which are not here because they are based on the work of other authors.

## Licence
GNU General Public License, version 3: see `LICENSE`. Exceptions of CommonLibSSE-NG: see `EXCEPTIONS.md`.
`src/AttackSpeedPolicy.h` is adapted from [MCO-weaponspeedmult-fix](https://github.com/chenans1/MCO-weaponspeedmult-fix) by chenans1 (MIT, see `THIRD-PARTY-NOTICES.txt`).
`src/SKSEMenuFramework.h` is from SKSE Menu Framework.
Most of this code was written with AI (Claude).

## Build
Needed: Visual Studio 2022 with C++ (built with toolset 14.44), CMake and Ninja, and
1. [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG), tag `v15.7.3`, with its submodules;
2. the libraries in `vcpkg.json`, from [vcpkg](https://github.com/microsoft/vcpkg), triplet `x64-windows-static-md`. Built with fmt 11.2.0 and spdlog 1.15.3.

In an "x64 Native Tools" prompt, in this folder:

```
set COMMONLIB_DIR=C:/path/to/CommonLibSSE-NG
set LIBRARIES_DIR=C:/path/to/installed/x64-windows-static-md
cmake --preset release
cmake --build --preset release
```

The result is `build/bin/MCOExpanded.dll`. The settings file is `config/MCOExpanded.ini`.
