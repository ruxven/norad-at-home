# M1 Core Extraction (`norad_core`)

M1 splits `norad_core` into a platform-neutral source list that compiles and tests on Linux, and a Win32-only source list that is linked only on Windows. Files were not moved out of `src/` yet; separation is by CMake source list plus small files under `src/platform/`.

## Build and test on Linux

```sh
cmake -S . -B build/linux -DNORAD_BUILD_TESTS=OFF -DNORAD_BUILD_SCREENSHOTS=OFF
cmake --build build/linux --target norad_core --parallel
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure
```

Works with GCC (`g++`) and Clang (`clang++`) in the default `Release` (`-DNDEBUG`) build type.

## Source lists

- `NORAD_CORE_SOURCES_NEUTRAL` (CMake): `aircraft`, `config`, `config-model`, `cruises`, `ephemeris`, `juno`, `language`, `launch`, `layout`, `marine`, `map-alerts`, `parsers`, `sensor-model`, `satellites`, `skins`, `platform/http_client.cpp`, `platform/screens_posix.cpp`, `platform/storage_posix.cpp`. Built on Linux and Windows.
- `NORAD_CORE_SOURCES_WIN32` (CMake): GDI+ rendering, Win32 UI/map/screensaver, WinHTTP `data.cpp`/feeds, sensors/PDH/WMI (`metrics`, `cooling`, `telemetry`), `instruments.cpp`, `updater.cpp`, `system.cpp`, `platform/storage_win32.cpp`, `platform/screens_win32.cpp`. Built on Windows only.
- On Windows `norad_core` compiles both lists, so `norad-at-home.exe`, `norad_tests`, `norad_test_updater` and `norad_test_desktop` link against the same library as before.

## Platform seams introduced

- `src/platform_types.hpp`: `Tick` (`uint64_t`), `CalendarTime`, `ColorRef`, `Rect`, `Point` (native Win32 types on `_WIN32`, field-compatible shims on Linux), `rgb`/`getR`/`getG`/`getB`, `defaultNowMs()`, `processSeed()`.
- `src/platform/time.hpp`: FILETIME-epoch conversion helpers (`fileTimeEpochOffsetSeconds = 11644473600`, `utcSeconds()`, `parseLaunchTime()` and `calendarFromFileTimeSeconds()`/`calendarToFileTimeSeconds()`/`localCalendarFromFileTimeSeconds()`). `Tick` schedule instants remain FILETIME-epoch seconds on both platforms.
- `src/platform/platform.hpp`: `HttpClient` (+ `setHttpClient`/`httpClient()`), `Clock`/`SystemClock`, `Paths`, `SystemInfoProvider`, `MediaProvider` interfaces.
- `src/platform/http_client.cpp`: on Linux, `downloadFeed`/`fetchOrbits` route through `httpClient()` and return empty until a transport is injected (Qt `QNetworkAccessManager` backend arrives in M2/M4).
- `src/platform/storage_posix.cpp` / `storage_win32.cpp`: `settingsPath`, `json::loadObject`, `json::saveObject` (atomic replace; POSIX rename works while a reader holds the old file open).
- `src/platform/screens_posix.cpp` / `screens_win32.cpp`: `screens()`. On Linux returns an empty list until M2's Qt screen enumeration is wired.
- `src/json_util.hpp`: shared `hud::json` UTF-8/wide/number/string/location helpers and JSON load/save declarations.
- Extracted pure code out of Win32 translation units into neutral ones so static-library linking never pulls Win32 objects into Linux binaries: `config.cpp`, `config-model.cpp`, `parsers.cpp`/`parsers.hpp` (`parseAircraft`/`parseMarine`/`parseLaunches` and `readAircraft`/`readMarine` feed readers out of `data.cpp`), `map-alerts.cpp` (replaces `map-alerts.inc`), `sensor-model.cpp` (cooling model out of `cooling.cpp`), `skins.cpp` (replaces `skins.inc`), `Satellite::groundMiles()` into `satellites.cpp`.

## Win32 header guard

Target `norad_core_no_win32_headers` runs as a dependency of `norad_core` (`cmake/check_no_win32_core.cmake`):
- Checks every neutral `.cpp` for direct Win32 header `#include`s on all platforms.
- On non-Windows hosts also runs `${CMAKE_CXX_COMPILER} -std=c++17 -MM` per neutral source and fails if any transitive dependency is a Win32 header.

`src/hud.hpp` and `src/instruments.hpp` include `<windows.h>`/`<winsock2.h>` only under `_WIN32`.

## Linux tests

- `norad_core_smoke` (`tests/core_smoke.cpp`): quick enum/table/grid/color sanity check with an NDEBUG-proof `CHECK`.
- `norad_core_tests` (`tests/core_tests.cpp`): 15 pure fixture groups ported from `tests/test.cpp` and `tests/instruments.inc`, with NDEBUG-proof `CHECK` and temp files under `std::filesystem::temp_directory_path()` (never touches the user's real config):
  1. Skin JSON parsing, builtin skins, layout projection/swap rules
  2. ADS-B parsing, priority/government filtering, `FlightGrid` and `Model` panel details
  3. AIS marine parsing, `MarineGrid`, `MarineFeed` capacity/dedup and panel details
  4. Launch ISO-8601 parsing (including invalid-date rejection), `LaunchTracker` strip/dwell/localization
  5. Music playback time and music/graph/launch band switching
  6. Drive low-space flag, network rate formatting and drive rotation
  7. Sensor/cooling units and warnings, band cycling and strip-overflow rotation invariants
  8. SGP4 satellite prediction, filters, `SatelliteGrid`, CSV cache and retry-file behavior
  9. Crew-station SGP4 tracking (`stationElements`) and night/day star charts vs `worldSky`
  10. Clocks (Julian date), `ephemeris()` planets/moon/sun/locator/GPS week/meteors/declination/daylight, ISS passes, UTC vs local labels, AQI categories
  11. Panel locks (`toggleLock`/`wideReading`), config lock persistence, shuffle/reveal layout invariants
  12. `fitGrid` DPI/corner fit, `anchor` rectangles, panel uniqueness across grid sizes/corners, stack body/lane packing
  13. Stack shuffle and `moveStrip` lane/body geometry invariants
  14. Map alert matching (`alertObject`/`responseSymbol`) and `prepareCards`/`card`/`cardFlights`
  15. Config defaults, save/load round trips, `screenSaver` view, window/report age, legacy mode and `windowGroups` migrations, `readingCount` migration, mode profile memory, skin/color legacy migrations, and per-locale localized `Model::update`

`tests/test.cpp` and `tests/instruments.inc` are untouched and continue to build as `norad_tests` on Windows.

## Known Linux gaps deferred to later milestones

- `WorldTime` on Linux uses fixed standard-time offsets (no DST) until M4's platform timezone service.
- `skins()` on Linux loads builtin skins from `NORAD_SKINS_DIR` (set to the source `Skins/` directory); packaging/install lookup lands with packaging.
- `openReport` is declared with a `void*` owner on Linux; its `ShellExecuteW` definition lives in Windows-only `data.cpp` until the Qt desktop service lands.
