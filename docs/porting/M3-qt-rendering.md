# M3 — Qt rendering, screensaver, and validation

M3 replaces the Qt shell's placeholder overlay, map, and screensaver pixels
with the existing HUD renderer. The port keeps the drawing and layout logic in
`render.cpp`, the skin `*-paint.inc` files, `full-map.cpp`, and
`screensaver.cpp`; a QPainter-backed GDI+ compatibility surface supplies the
pixels instead of a second implementation of those scenes.

The legacy Win32 shell remains intact behind `NORAD_BUILD_WIN32_SHELL`. The Qt
Windows target links `norad_core_neutral` and the portable renderer, not the
legacy GDI+/Win32 UI objects.

## Renderer and persistent overlay

`src/qt/gdiplus_qt.{hpp,cpp}` implements the GDI+ types used by the shared
painters on top of `QImage` and `QPainter`: surfaces, owned or caller-provided
BGRA/ARGB pixels, graphics state, transforms, clipping, pens, brushes,
gradients, paths, fonts, text layout, strings, and bitmap write-through. The
platform-neutral `Surface` remains the pixel owner. `OverlayWidget` calls the
same `Surface::render`/`render.cpp` path as the legacy HUD and presents the
resulting ARGB image through `QWidget::paintEvent`.

M3A adds `MapCanvas`, a persistent read-only `FullMapView` host. It keeps the
map view, pick map, pixel vector, and QImage across feed updates and resizes.
The shell feeds it map-aware model snapshots while the map is open. Map
interaction, search, and settings remain M5 work.

The renderer path is intentionally exercised at the same seam production uses:

| Qt host | Shared renderer |
| --- | --- |
| `OverlayWidget` | `Surface::render`, `render.cpp`, skin paint includes |
| `MapCanvas` / golden map scene | `FullMapView::collect` and `FullMapView::paint` |
| `SaverFrame` / `SaverWorker` | `screensaver.cpp` frame and full-map paint paths |
| `SaverWidget` | `MotionLayer` presentation compositing |

`tests/qt_gdiplus_tests.cpp` covers bitmap ownership and write-through, alpha
blending, transforms, shapes, clipping, gradients, text measurement/drawing,
paths, and invalid handles.

## Screensaver ownership and handoff

M3B replaces the screensaver placeholder with three cooperating objects:

- `SaverWindow` is a reused, modeless top-level host.
- `SaverWorker` lives on a dedicated `QThread`. `submit()` deep-copies the
  model/config snapshot, including shared instrument views, and replaces any
  older pending snapshot. The worker owns the only `SaverFrame` and one
  completed-frame slot.
- `SaverWidget` is the GUI-thread presenter. It copies a completed frame into
  stable RGB32 storage. Motion accents are applied only during `paintEvent()`
  and restored before returning, so animation does not accumulate damage in
  the source frame.

`SaverWorker::frameReady` is delivered with a queued connection. Full-map
animation follows `FullMapView::frameInterval()` and uses deadline-style
start-to-start scheduling. The presenter has a separate 40 ms precise timer
for motion accents.

The shutdown order is deliberate: `cancel()`, `QThread::quit()`, `wait()`,
then worker destruction. Cancellation drops queued handoff slots before the
join. Tests cover snapshot isolation, frame handoff, cancellation/reopen, and
the interval timers.

`ShellController` owns the saver lifetime and saves the normal layout before
installing the saver layout. While the saver is open the normal overlay is
hidden and `MapCanvas` rendering is paused. The map window itself remains open
and visible, with its collected frame preserved rather than destroyed.
`closeSaver()` mirrors legacy `endSaver()`:

1. stop and join the worker, clear the presented frame, and hide the saver;
2. restore the saved layout and prior HUD visibility;
3. call `Layout::settle()` so elapsed normal-mode deadlines are restarted;
4. resume map rendering, or reapply normal placement and refresh the normal
   model/overlay when the map is not open;
5. refresh placeholder summaries and the tray.

Corner changes made while the saver is open are therefore applied on close,
and a visible HUD does not show a stale saver-derived strip for one tick.

## Frame pacing

`MapCanvas::armTimer(elapsedMs)` treats `FullMapView::frameInterval()` as a
start-to-start interval, not a delay after rendering. It subtracts completed
render time and uses `Qt::PreciseTimer`. Static maps avoid the animation
cadence, while dirty snapshots and animated maps continue to render on demand.
`setPaused()` suppresses timer, snapshot, resize, and show work during the
saver handoff.

The timing fixture uses aircraft-only full-map animation. Stationary marine
targets correctly leave `FullMapView::animating()` false, so a marine-only
scene would test an intentional idle path rather than frame pacing.

## Golden images

M3C adds `norad_qt_golden_tests` and four checked-in references:
`overlay`, `screensaver`, `screensaver-fullmap`, and `map-window`. Inputs are
synthetic and fixed (UTC, monotonic time, place, readings, map traffic, and
random seeds). Normal CTest runs never write references.

The comparator normalizes both images to ARGB32 and permits at most 2% adjusted
pixel delta, with bounded per-channel and high-contrast-edge tolerance for
text rasterization. All four scenes currently have 0% adjusted delta, repeat
runs are pixel-identical, and deliberate regeneration is byte-identical.
Missing, corrupt, wrong-sized, and regenerated references were exercised.

See [M3C-golden-images.md](M3C-golden-images.md) for commands, comparator
details, font limitations, and regeneration instructions. The Windows Qt run
with matched JetBrains fonts is documented in
[M3E-windows-evidence.md](M3E-windows-evidence.md).

## Timing evidence

M3D adds the opt-in `norad_qt_timing` target and
`norad-qt-render-timing-v1` JSON schema. It separates renderer CPU, wall time,
presentation pacing, and process CPU including idle time.

The checked-in Linux run used Qt 6.12.1, GCC 16.2.1, Linux 7.3.10, and an AMD
Ryzen 7 5825U. All microbenchmarks and pacing runs report `valid: true`.
Selected pacing means over 3-second runs:

| Path | Target | Observed mean | p95 |
| --- | ---: | ---: | ---: |
| `SaverWorker` frame-ready, full map | 33.333 ms | 33.186 ms | 34.096 ms |
| `MapCanvas` paint, full map | 33.333 ms | 34.061 ms | 34.997 ms |
| `SaverWidget` motion paint | 40.000 ms | 40.011 ms | 40.814 ms |

`docs/porting/M3D-timing-linux.json` contains complete distributions and host
metadata. [M3D-timing.md](M3D-timing.md) explains the measurement boundaries.
The previous roughly 40–41 ms map interval was the idle-delay scheduling bug;
the current map interval includes render cost correctly. A Windows 10 QEMU
run is recorded in `docs/porting/M3D-timing-win10.json`; it used Qt 6.8.3
offscreen and fixed a Windows FILETIME unit-conversion bug that had reported
CPU 1000 times too small.

## Validation matrix

Final M3 validation used these commands from a Release tree:

```sh
cmake -S . -B build -DNORAD_BUILD_TESTS=ON -DNORAD_BUILD_QT=ON \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
ctest --test-dir build --output-on-failure -j4
```

| Target/host | Evidence |
| --- | --- |
| Linux GCC Release | 5/5 CTest suites pass; golden test passes; Qt shell tests 14/14 |
| Linux Clang Release | 5/5 CTest suites pass; same coverage, no warnings in the M3 build |
| Linux GCC timing build | `NORAD_BUILD_TIMING=ON`; all timing runs `valid: true` |
| Legacy MinGW-w64 container | `./tools/validate-mingw-container.sh --tests --jobs 8` exits 0; legacy `norad-at-home.exe` and all test executables compile/link |
| Fedora 41 MinGW Qt 6, `NORAD_BUILD_WIN32_SHELL=ON` | GCC 14.2.1; Qt and legacy executables compile/link; direct imports verified |
| Fedora 41 MinGW Qt 6, `NORAD_BUILD_WIN32_SHELL=OFF` | GCC 14.2.1; Qt-only executable compiles/links; direct imports verified |

The MinGW script's read-only source mount warns that it cannot create
`/src/dist`; this does not affect the built artifact. GCC also retains the
pre-existing misleading-indentation warnings in `feeds.cpp` (now around lines
779 and 781). Windows cross-builds are compile/link evidence, not runtime
evidence: their `.exe` tests are not run by Linux CTest.

### Windows Qt import boundary

Full `objdump -p` import tables were captured for both Fedora configurations.
In each mode the Qt executable imports Qt6Core, Qt6Gui, Qt6Widgets, and
Qt6Network and has no direct `gdiplus.dll` or `GDI32.dll` import. With the
legacy shell enabled, the separate `norad-at-home.exe` retains GDI32 and
GDI+ imports as expected. This checks the link boundary directly instead of
inferring it from the source list. The full matrix log is
`/tmp/opencode/mingw-qt-m3.log`.

## Windows runtime evidence

A Windows 10 Enterprise Evaluation 22H2 QEMU/KVM guest ran the deployed Qt
6.8.3 bundle. The full offscreen run exited 0 for `legacy_tests`,
`legacy_test_updater`, `qt_gdiplus_tests` (6/6), `qt_golden_tests`,
`qt_shell_tests` (14/14), `qt_timing`, `qt_golden_win_capture`, and the app
smoke/`--quit` checks. The interactive desktop check opened the overlay-only
window, opened the map through second-instance `--map` IPC, and exited 0 after
`--quit`. Golden comparisons passed under `fonts-jetbrains/` at 0.57%,
0.44%, 1.02%, and 1.88% normalized for overlay, screensaver, full-map
screensaver, and map-window. The timing probe reports `valid: true` with
process CPU now consistent with wall time.

The lane also fixed a Windows shutdown race: deletion of the shell widgets and
queued animation-driver cleanup now complete before `QApplication` static
teardown, avoiding an exit access violation in `qt_watch_adopted_thread`.
Scripts, logs, screenshots, captures, and caveats are in
[M3E-windows-evidence.md](M3E-windows-evidence.md).

## Limits and deferred work

- The Windows QEMU run establishes Qt runtime, suite, golden, and offscreen
  timing results on a 4-vCPU guest. There is no legacy Windows GDI+ timing or
  pixel baseline, and VM offscreen timing is not equivalent to physical
  hardware or display pacing. The M3D `<=25%` cross-OS verdict remains open
  until a controlled GDI+ comparison runs on equivalent hardware, power
  policy, Qt version, and scene definitions.
- The checked-in golden references are Linux Qt regression references, not a
  Windows GDI+ baseline. Host fonts resolve the requested `Segoe UI`,
  `Consolas`, and DejaVu families to `JetBrainsMono Nerd Font`; the Windows
  run uses the four-font `fonts-jetbrains/` substitution. True cross-renderer
  parity still needs Windows GDI+ captures and controlled fonts.
- Golden scenes cover base-atlas map rendering. Street/terrain close-ups need
  portable asynchronous `MapDetails` extraction; the base atlas is not blocked.
- Interactive map/search/settings, fullscreen/idle/preview behavior, and
  packaging remain in M5/M6. The Windows interactive check covers overlay
  startup, map-open IPC, and clean quit, not full input interaction.

## Retrospective for later milestones

- Reuse the shared renderer behind a narrow pixel-surface adapter. A second
  Qt implementation would make golden coverage meaningless because tests could
  pass without exercising production drawing.
- Keep snapshot ownership explicit across threads. Copying the `Model` alone is
  insufficient when instrument views are shared pointers; those views must be
  detached for a queued saver frame.
- Cancellation is part of the renderer API, not just window cleanup. Stop
  producers before hiding/destroying the presenter, and join the worker before
  deleting it.
- Compare full import tables, not just CMake target source lists. A transitive
  archive can introduce legacy imports even when the Qt sources look clean.
- Treat frame interval as start-to-start time. Adding render cost after every
  frame silently changes the requested cadence.
- Separate persistent layout from transient layout deadlines when testing
  saver restoration. The restored layout must be equal, while old rotation
  deadlines must be replaced by future deadlines.
- Golden images and timing answer different questions. Pixel references catch
  visual regressions; CPU/wall-time and event-loop cadence catches performance
  regressions. Neither substitutes for the other, and neither substitutes for
  the missing Windows baseline.