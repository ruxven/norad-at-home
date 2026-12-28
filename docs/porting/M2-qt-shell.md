# M2 Qt Application Shell (`norad_at_home_qt`)

M2 adds a Qt 6 application shell around the platform-neutral `norad_core`: a new `main`, single-instance IPC, a `QSystemTrayIcon`/`QMenu` tray controller, and a frameless translucent overlay placed from the profile's corner/margin/monitor settings. The overlay and the Map/Settings windows are deliberate M2 placeholders; full QPainter rendering arrives in M3, feeds/HTTP in M4a, and Settings/Map/screen saver parity in M5.

## Targets and CMake options

| Option | Default | Meaning |
| --- | --- | --- |
| `NORAD_BUILD_QT` | `ON` | Build the Qt shell when Qt 6 (`Core Gui Widgets Network`) is found. Missing Qt is reported at configure time and skipped, so legacy builds are unaffected. |
| `NORAD_BUILD_WIN32_SHELL` (Windows only) | `ON` | Build the legacy Win32 `norad-at-home.exe`. Set `OFF` for a Qt-only Windows build. |

Targets:

- `norad_qt_shell` / `norad_at_home_qt`: Qt shell library and executable (`norad-at-home` on Linux, `norad-at-home-qt.exe` on Windows so it can coexist with the legacy exe).
- `norad_qt_shell_tests` (Linux always, Windows with `NORAD_BUILD_TESTS=ON`).
- `norad_qt_no_win32_headers`: configure/build check (`cmake/check_no_win32_qt.cmake`) that fails if `src/qt` sources include Win32/GDI+ headers or use Win32/GDI+ APIs.

On Windows the Qt target links a dedicated `norad_core_neutral` archive (platform-neutral sources plus `storage_win32.cpp`) instead of the full legacy `norad_core`. This keeps GDI+/legacy UI objects out of the Qt executable; neutral feed code uses the `HttpClient` seam, and the Qt shell installs the `QNetworkAccessManager` backend from M4a. The legacy target still builds and links exactly as before.

## Linux build and run

Qt 6 development packages for Core, Gui, Widgets and Network are required (Arch: `qt6-base`; Fedora: `qt6-qtbase-devel`).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNORAD_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/norad-at-home
```

The build works with GCC and Clang in `Release` (`-DNDEBUG`).

### X11 vs Wayland

X11 is the first-class Linux target for M2. The overlay is a `Qt::Tool | Qt::FramelessWindowHint` top-level widget with `WA_TranslucentBackground`, `Qt::WindowStaysOnBottomHint`, `Qt::WindowDoesNotAcceptFocus` and `Qt::WindowTransparentForInput`. It is sized from `fitGrid` and anchored inside the selected screen's available geometry (`QScreen::availableGeometry`) using the profile's corner and margin, with Qt logical DIPs passed into the 96-DPI layout math so Qt handles per-screen DPR scaling.

Wayland exposes no protocol for a client to position top-level surfaces. Under the native Wayland QPA plugin:

- the shell still sets the requested geometry, but the compositor decides final placement;
- always-on-bottom and absolute screen placement are best-effort;
- click-through depends on the compositor's handling of input regions.

The shell logs a one-time warning and recommends XWayland:

```sh
QT_QPA_PLATFORM=xcb ./build/norad-at-home
```

If the desktop's Qt logging rules hide warnings, use `QT_FORCE_STDERR_LOGGING=1` to see it. `-platform xcb` also works (handled by `QApplication`/`QCommandLineParser`).

## Windows build (MinGW-w64)

The legacy MinGW container validation remains:

```sh
./tools/validate-mingw-container.sh --tests --jobs 8
```

To cross-build the Qt shell in Fedora with Fedora's MinGW Qt 6 packages:

```sh
cmake -S . -B build-win -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
  -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
  -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres \
  -DCMAKE_FIND_ROOT_PATH=/usr/x86_64-w64-mingw32/sys-root/mingw \
  -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
  -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
  -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --parallel
```

This produces `norad-at-home.exe` (legacy) and `norad-at-home-qt.exe` (Qt). Add `-DNORAD_BUILD_WIN32_SHELL=OFF` for a Qt-only build. The Qt exe is linked with `-static` (MinGW runtime) but expects the Qt 6 DLLs (`Qt6Core`, `Qt6Gui`, `Qt6Widgets`, `Qt6Network`) and the Qt platform plugin on deployment, as usual for a dynamically linked Qt application. It includes `src/hud.rc` for the bundled skin/map resources but compiles no GDI+/Win32 UI translation units itself; cross-build inspection shows no `gdiplus.dll`/`GDI32`/`WinHTTP` import.

## Command line and single instance

`QCommandLineParser` supports:

- `--settings` — open the Settings placeholder window.
- `--map` — open the Map/readings placeholder window.
- `--startup` — startup launch; when another instance is already running it does not raise Settings/map.
- `--marine`, `--satellites` — start with those views enabled/active where applicable (M2 placeholder still reads the shared profile).
- `--quit` — ask the running instance to save and quit; returns 0 when nothing is running.
- `--config <path>` — use an explicit profile JSON (testing/portable override).
- `--help`, `--version`, and Qt options such as `-platform xcb`.

A `QLockFile` in the runtime directory (canonical executable path + user hash) enforces one running instance. A matching `QLocalServer`/`QLocalSocket` pair (using a short hash-based socket name in `QDir::tempPath()`) forwards a second normal launch to the running instance:

- `--map` sends `map`;
- `--settings` sends `settings`;
- no UI flag (or no `--startup`) sends `open` (map in windowed mode, otherwise show HUD + Settings);
- `--quit` sends `quit`, waits for acknowledgement/disconnect and exits 0; a timeout exits 1.

## Tray menu and startup behavior

The tray menu mirrors the legacy menu and updates check marks/visibility in `aboutToShow`:

- Map window
- Settings…
- Screensaver (placeholder notice until M5)
- Operating mode submenu (all modes)
- Corner submenu (four corners; hidden while windowed or map is open)
- Hold layout / Resume shuffle
- Next reading
- Hide HUD / Show HUD
- About && credits (non-modal credits window)
- Quit

Left-click/double-click on the tray icon opens the map when the profile is in windowed mode, otherwise Settings. If no system tray is available (including headless/offscreen tests), startup opens the Settings placeholder so the app remains reachable.

Startup logic: if the profile has `windowed=true` or `--map` is passed, the Map placeholder opens and the overlay is hidden. Otherwise the overlay is shown. `--settings` opens Settings. Closing the Map window mirrors the legacy rule (`hidden = windowed || beforeMapHidden`), and its **Widget mode** button switches between map and HUD (setting `windowed=false` when leaving full window mode). The Settings placeholder also has buttons to show the HUD, open the map, open credits, or close.

## Overlay placeholder and model loop

The overlay paints a skin-themed placeholder using the selected skin's colors/fonts and brightness:

- a single panel showing clock/mode header, reading title, main readout/unit, caption/legend, up to four model detail rows, and a single-panel strip summary;
- a multi-panel grid using `Model::layout.panels` and `Grid::origin`/cell scaling.

`ShellController` owns a 1-second `QTimer` that updates ephemeris clock metrics, builds an empty `Sample` (feeds arrive in M4a), and calls `Model::update(active, sample, now, record, next)`. The overlay redraws every tick; map/settings placeholders show a live profile/layout summary.

## Config persistence and migration

Startup uses the neutral `restorePreferences(portable, local, config)` (moved from Win32-only `data.cpp` to `config.cpp`):

- portable profile beside the executable wins when valid, then the XDG/known-folder local profile;
- legacy `EvangelionHUD` profile and `.weather.json`/`.satellites.csv`/`.energy.json` siblings are copied non-destructively only when the new destination is absent;
- explicit `--config` loads/saves exactly that path.

Changes (corner, operating mode, widget/windowed mode, etc.) mark the profile dirty and debounce-save after ~400 ms through `saveConfig`; missing parent directories are created by both POSIX and Win32 storage. Quit saves pending changes. If saving fails, the shell falls back to the local settings path and logs a non-blocking warning.

## Tests and validation

`norad_qt_shell_tests` runs with `QT_QPA_PLATFORM=offscreen` and isolated temporary profiles:

- overlay flags/transparency, corner/margin anchoring math across corner changes, config save/load round-trip;
- tray menu action presence and hold/resume, next, hide/show, mode, map/widget transitions;
- nested parent-directory save creation;
- real executable single-instance flow: startup launch, second-launch `--map`, `--startup` no-op, `--quit` clean shutdown, and `--quit` with no instance.

Core tests continue to cover config migration and POSIX/Win32 storage round-trips (`tests/core_tests.cpp`). Manual smoke on Hyprland/XWayland verified overlay geometry (`320x184` at corner margin `20`), second-instance map opening, and clean `--quit`; native Wayland startup/quit and warning were also checked.

## Deferred to later milestones

- M3: real `QPainter` port of `render.cpp`/map/screen saver and skin paint includes; current overlay is a placeholder.
- M4a: `QNetworkAccessManager` `HttpClient`, XDG/`QStandardPaths` paths and weather cache wiring (see `M4a-http-and-paths.md`).
- M4: remaining live feed consumers (`feeds.cpp`/instruments port), Linux system/media providers.
- M5: full Settings dialog, Map window (search/pan/zoom/details), screen saver window and idle/preview, language switching.
- M6/M7: Windows provider reintegration, packaging/desktop integration, full Wayland overlay workarounds/HiDPI audit.
