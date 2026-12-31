# M3D render timing

M3D adds an opt-in timing executable, `norad_qt_timing`. It is not a CTest
because timing thresholds vary by host. The probe writes the
`norad-qt-render-timing-v1` JSON schema and records renderer CPU time, wall
time, and frame intervals separately.

## Build and run

```sh
cmake -S . -B /tmp/opencode/norad-build-timing \
  -DNORAD_BUILD_TESTS=ON -DNORAD_BUILD_QT=ON -DNORAD_BUILD_TIMING=ON \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/norad-build-timing --target norad_qt_timing -j8
QT_QPA_PLATFORM=offscreen /tmp/opencode/norad-build-timing/norad_qt_timing \
  --frames 120 --warmup 12 --duration-ms 3000 \
  --output docs/porting/M3D-timing-linux.json
```

The run preserved in `M3D-timing-linux.json` used Qt 6.12.1, GCC 16.2.1, Linux
7.3.10, and an AMD Ryzen 7 5825U. All microbenchmarks and all three pacing runs
reported `valid: true`.

## What the probe measures

The microbenchmarks call production code directly:

- `OverlayWidget::renderFrame` and `OverlayWidget::paintEvent`;
- `FullMapView::paint` for static, animated, and snapshot map paths;
- `SaverFrame::render`, the worker's incremental full-map paint path, and
  `SaverWidget::presentFrame`/`paintEvent`;
- `SaverWorker` frame-ready cadence, `MapCanvas` paint cadence, and
  `SaverWidget`'s 40 ms motion timer.

Process CPU uses `CLOCK_PROCESS_CPUTIME_ID` on Linux and `GetProcessTimes` on
Windows. Render-thread CPU uses `CLOCK_THREAD_CPUTIME_ID` and
`GetThreadTimes`. The pacing runs use Qt event loops and event filters rather
than busy polling, so their process CPU includes idle time between frames.

### Selected results

Times below are means over 120 measured frames after 12 warmup frames. The
complete distributions, p50/p95/p99 values, and metadata are in the JSON file.

| Scene | Wall ms/frame | Process CPU ms/frame | Thread CPU ms/frame |
| --- | ---: | ---: | ---: |
| Overlay render | 7.860 | 7.863 | 7.864 |
| Overlay paint | 0.091 | 0.096 | 0.096 |
| Map static paint | 6.720 | 6.724 | 6.725 |
| Map animated paint | 6.753 | 6.759 | 6.760 |
| Map snapshot collect+paint | 6.773 | 6.777 | 6.778 |
| Screensaver wall render | 27.246 | 27.684 | 26.948 |
| Full-map screensaver collect | 6.748 | 6.752 | 6.754 |
| Full-map screensaver frame | 5.603 | 5.609 | 5.610 |
| Saver frame copy | 0.411 | 0.415 | 0.416 |
| Saver motion paint | 0.357 | 0.362 | 0.363 |

| Live pacing path | Expected interval | Observed mean | p95 | Observed intervals |
| --- | ---: | ---: | ---: | ---: |
| `SaverWorker` frame-ready, full map | 33.333 ms | 33.186 ms | 34.096 ms | 90 |
| `MapCanvas` paint, full map | 33.333 ms | 34.061 ms | 34.997 ms | 86 |
| `SaverWidget` motion paint | 40.000 ms | 40.011 ms | 40.814 ms | 74 |

The map-window interval is start-to-start time. `MapCanvas::armTimer` subtracts
the render time from `frameInterval()` and uses `Qt::PreciseTimer`; before that
fix, the same scene ran at roughly 40-41 ms against a 33.333 ms target.

## What this run does not establish

A Windows 10 QEMU guest later ran the same probe under Qt 6.8.3 offscreen. The
result is checked in as `M3D-timing-win10.json` and summarized in
[M3E-windows-evidence.md](M3E-windows-evidence.md). That run also fixed a
Windows `GetProcessTimes`/`GetThreadTimes` unit conversion bug that had
reported CPU 1000 times too small. Because the guest is a 4-vCPU VM and no
legacy GDI+ timing baseline is present, the Linux JSON and Windows Qt JSON
still cannot establish the M3D requirement of no greater than 25% regression
against Windows GDI+.

A defensible comparison must run the same schema, scene definitions, Qt
version, build type, and frame counts on equivalent hardware, with the same
power policy and background load. Microbenchmarks can be compared against a
Windows port run, but legacy GDI+ CPU numbers need their own measurement path.
Offscreen Qt also omits the physical display and compositor, so the pacing
numbers measure application delivery, not scanout or desktop composition.

The full-map timing scene uses aircraft because a tour only marks `tracking`
for its featured layer. Stationary marine targets are valid render content but
correctly let the worker idle. The mixed-feed scene remains covered by the
render microbenchmarks.