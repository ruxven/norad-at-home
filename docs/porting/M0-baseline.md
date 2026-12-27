# M0 Baseline (pre-Qt port)

This captures the starting point before the Qt/Linux port. M0 changes build scaffolding only; no user-visible behavior should change.

## Build baseline (current, authoritative)

- Script: `build.ps1` (PowerShell, MinGW-w64 x64 POSIX toolchain).
- Compiler: `g++` / `gcc` / `windres` / `objdump` on PATH, target `x86_64-w64-mingw32`.
- Flags: C++17, `-Os` (`-O2` for `screensaver/full-map/map-window`), `-Wall -Wextra`, `-DUNICODE -D_UNICODE`, UTF-8 source/exec charset.
- Output: `dist/norad-at-home.exe` (+ copy to `build/NORAD@home.scr`), static MinGW runtime, import check for `libgcc/libstdc++/libwinpthread`.
- Tests/screenshots: `build.ps1 -Test`, `-TestWeather`, `-Screenshots`.

## CMake (M0)

`CMakeLists.txt` mirrors the same source/resource list and links the same Windows libs. Use on Windows with MinGW:

```powershell
cmake -S . -B build/cmake-win -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake-win --parallel
```

With tests/screenshots:

```powershell
cmake -S . -B build/cmake-win -G "MinGW Makefiles" -DNORAD_BUILD_TESTS=ON -DNORAD_BUILD_SCREENSHOTS=ON
cmake --build build/cmake-win --parallel
ctest --test-dir build/cmake-win --output-on-failure
```

`build.ps1` prefers the CMake path when `cmake` is available; pass `-Legacy` to force the original script path.

## Manual parity checklist (run on Windows before/after M0)

- Launch app, tray icon appears, tooltip/menu work.
- Widget overlay renders in configured corner; hide/show works.
- `Open map` / `Readings` window opens, search works, panes switch.
- Settings opens; change skin/mode/reading/location; changes apply live and persist after restart.
- `Hold layout` / `Next reading` / shuffle work.
- Screensaver mode launches (`--saver` / .scr install path) and exits on input.
- `--quit` exits a running instance cleanly.
- `build.ps1 -Test` passes; `-Screenshots` generates docs images.

## Golden config (for later milestones)

Use a checked-in local config with:
- location: Tokyo (fixed, reproducible weather/feed location)
- mode: Default/Traffic (has map + readings)
- skins: Default + Evangelion + Quasar smoke
- grid: 2x2
- readings: Weather, Flight grid, Satellite grid, Moon, CPU load, Memory, Clock

Store as `docs/porting/golden-config.json` once captured from a Windows run (do not include personal location/API secrets; this app stores no API keys).
