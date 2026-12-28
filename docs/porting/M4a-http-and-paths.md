# M4a — `HttpClient`, config paths and weather cache (Qt shell)

M4a replaces the WinHTTP transport at the platform seam and moves profile/cache
locations behind an injectable `Paths` provider so the Qt shell can use real data
on Linux without touching legacy Windows behavior.

## Transport (`HttpClient`)

`src/platform/platform.hpp` defines the blocking `HttpClient` interface and
process-wide `setHttpClient` / `httpClient` accessors. `HttpRequest` carries the
URL, method, user agent, headers, body, timeout, redirect policy and body cap;
`HttpResponse` carries status, body, content type, error text and parsed
`Retry-After` seconds.

- **Neutral bindings** (`src/platform/http_client.cpp`, non-Windows or
  `NORAD_NEUTRAL_HTTP`): implements the legacy `data.cpp` network entry points
  (`downloadFeed`, `wikiData`, `downloadLookup`, `terrainData`, `streetData`,
  `fetchAddress`, `fetchOrbits`, `search::requestData`,
  `search::flightPositions`, `fetchAircraft`/`fetchMapAircraft`,
  `search::vesselPositions`, `fetchMarine`/`fetchMapMarine`, `fetchLaunches`,
  `search::cities`, `searchPlaces`, `forecast`) while preserving the existing
  provider body caps, timeouts, AIS slots, train POST body/headers, and
  429/503 backoff (including `Retry-After`). It does not perform window
  operations; URLs still come from fixed HTTPS endpoints.
- **Qt backend** (`src/qt/qt_http_client.cpp`): blocking `QtHttpClient` uses
  `QNetworkAccessManager` per call with a nested `QEventLoop`. It supports
  `GET`/`POST`/custom methods, request headers and user agent, optional
  redirect following (disabled by default like WinHTTP's `REDIRECT_POLICY_NEVER`),
  inactivity timeouts, response body cap abort, `Retry-After` (seconds or
  HTTP-date), and automatic gzip/deflate decoding negotiated by Qt Network.
- **Legacy Windows** keeps `src/data.cpp` on WinHTTP (`NORAD_NEUTRAL_HTTP`
  selects the seam-based implementation for the Qt-only `norad_core_neutral`
  target). Pure parsing/cache helpers were extracted to
  `src/data_common.cpp` so both transports share them; Win32 `parseAddress`
  and `search::fold` behavior stay on their existing Windows implementations.
- **Qt startup** (`src/qt/main.cpp`) installs static `QtPaths` and
  `QtHttpClient` providers immediately after application name setup and before
  config/model initialization.

## Paths and migration

`src/platform/platform.hpp` exposes `Paths` (`configDir`, `dataDir`,
`cacheDir`), `setPaths`/`paths`, and `legacySettingsPath()`.

- **POSIX default** (`src/platform/paths_posix.cpp`): follows `XDG_CONFIG_HOME`,
  `XDG_DATA_HOME`, `XDG_CACHE_HOME` (falling back to `~/.config`,
  `~/.local/share`, `~/.cache`) under `norad-at-home/`. Relative/empty XDG
  values fall back to the home defaults.
- **Win32 default** (`src/platform/paths_win32.cpp`): preserves the legacy
  `%LOCALAPPDATA%\norad-at-home.json` profile location, with data/cache under
  `%LOCALAPPDATA%\norad-at-home\`.
- **Qt provider** (`src/qt/qt_paths.cpp`): uses `QStandardPaths` after setting
  application name `norad-at-home` (no organization prefix): `AppConfigLocation`
  for config, `AppDataLocation` for data, `CacheLocation` for cache. On Linux
  these are the same XDG app directories.
- **Legacy Windows compatibility**: `legacySettingsPath()` returns
  `%LOCALAPPDATA%\norad-at-home.json` on Windows. `restorePreferences` in
  `src/config.cpp` migrates that file and its `.weather.json`,
  `.satellites.csv`, `.satellites.csv.retry` and `.energy.json` siblings
  non-destructively into the new config directory only when the destination is
  absent. Portable profiles beside the executable still take precedence.

## Qt shell weather wiring

`ShellController` now loads the weather cache beside the active profile
(`<profile>.weather.json`), fetches `forecast(place)` asynchronously through the
installed `HttpClient` when due, persists the cache, and applies the result with
`applyWeather` into the model `Sample`. Failed/unavailable forecasts set the
existing `weatherUnavailable` flag while stale cache entries remain usable. This
demonstrates a real end-to-end feed on Linux while other feed consumers remain
for M4.

## Tests and validation

Offline coverage added:

- `norad_core_tests`: portable `parseAddress`, `streetVersion`, weather/city
  parsing, fold/ranking, cache round-trips, energy meter, path provider
  `settingsPath`, and FakeHttpClient assertions over neutral requests (caps,
  timeouts, headers, backoff, rejection above `maxBytes`).
- `norad_qt_shell_tests`: isolated XDG `QtPaths` locations, real local
  `QTcpServer` HTTP tests for headers/user-agent, gzip, deflate, redirects
  (off/on), numeric and HTTP-date `Retry-After`, body cap abort, POST body and
  timeout; plus Qt shell weather fetch/cache persistence across restart with an
  injected fake client at the core seam.

Validation run on Linux (GCC and Clang Release, `ctest`) and Windows (MinGW
legacy container validation plus Fedora 41 MinGW Qt 6 cross-build with both
shells). The Qt Windows executable imports only `Qt6Core/Gui/Widgets/Network`
plus system DLLs (no `gdiplus`, `GDI32` or `WinHTTP`).
