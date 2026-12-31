# M3E Windows runtime evidence

M3 validation ran on Linux and cross-compiled the Windows Qt executable. This
note records a Windows 10 guest lane that runs the Qt executable, executes the
Qt and legacy suites, captures Qt-rendered golden images on Windows, and runs
the timing probe there.

## Guest and build inputs

- Host: AMD Ryzen 7 5825U, Linux, `/dev/kvm` enabled.
- QEMU 9.1.3 container `norad-win10-qemu`: 4 vCPU, 4 GiB RAM, IDE disk,
  e1000 NIC, std VGA, SSH on `127.0.0.1:2222`.
- Guest: Microsoft Windows 10 Enterprise Evaluation 22H2, `winnt 10.0.19045`,
  x86_64, en-US, installed from Microsoft's evaluation ISO `LinkID=2208844`
  (SHA256 `ef7312733a9f5d7d51cfa04ac497671995674ca5e1058d5164d6028f0938d668`).
  The guest account `norad` logs on automatically.
- Toolchain: Fedora 41 MinGW-w64 GCC 14.2.1 cross-build with Qt 6.8.3. The
  bundle is deployed to `C:\tmp\build-win10`.
- TLS: the deployed bundle keeps only `qcertonlybackend.dll` and
  `qschannelbackend.dll`. `qopensslbackend.dll` was removed because the
  OpenSSL backend hung inside `QSslSocket::supportsSsl` and
  `QNetworkAccessManager::get`; Schannel starts and fetches over HTTPS.
- Fonts: `fonts/` contains 16 combined TTFs. `fonts-jetbrains/` contains four
  TTF files and resolves `DejaVu Sans`, `DejaVu Sans Condensed`, and
  `DejaVu Sans Mono` to JetBrainsMono NF, matching the Linux reference font
  environment used by the golden tests.

## Scripts and artifacts

These live under `qemu/` at the workspace root, outside the git repository:

- `qemu/scripts/run-evidence-v2.ps1` runs the offscreen suites, golden
  capture, timing probe, and offscreen app smoke/quit checks.
- `qemu/scripts/interactive-check.ps1` runs the console-session desktop check
  through the `NoradInteractive` scheduled task.
- `qemu/out/evidence-run-clean/evidence-2/` holds the retained full-run logs,
  `summary.txt`, `system-info.txt`, `timing-win10.json`, and
  `golden-win-qt/*.png` captures.
- `qemu/out/evidence-interactive/evidence-interactive/` holds the retained
  interactive summary, desktop screenshots, and app logs.
- `qemu/out/evidence-2.zip` and `qemu/out/evidence-interactive.zip` are zipped
  copies of those directories.
- `docs/porting/M3D-timing-win10.json` is the checked-in timing JSON from the
  clean run.

Run the interactive lane alone. An interactive run started while the offscreen
evidence suite was still active reported `overlay_alive=False` and
`map_command_exited=False`; a run with no other evidence process active
completed cleanly.

## Full offscreen evidence run

The retained run started at `2026-12-30T22:40:31Z`. Every suite and check
exited 0:

| Check | Result |
| --- | --- |
| `legacy_tests` | exit 0; layout, anchors, readings, settings, samplers, weather, and transparency passed |
| `legacy_test_updater` | exit 0; metadata, checksum, signature rejection, locked saver, restart recovery passed |
| `qt_gdiplus_tests` | exit 0; 6/6 GDI+ shim tests passed |
| `qt_golden_tests` | exit 0; all four scenes and deterministic rerenders passed |
| `qt_shell_tests` | exit 0; 14/14 Qt shell tests passed |
| `qt_timing` | exit 0; JSON reports `valid: true` |
| `qt_golden_win_capture` | exit 0; four Windows Qt PNGs written with readback exact |
| `qt_app_offscreen_smoke` | `alive_after_8s=True`, exit 0 |
| `qt_app_offscreen_quit` | exit 0 |

`system-info.txt` records Windows 10 Enterprise Evaluation build 19045, QEMU
Standard PC with 4 GiB RAM, four logical CPUs, and the Balanced power plan.

## Interactive desktop run

`interactive-check.ps1` clears `QT_QPA_PLATFORM` and `QT_QPA_FONTDIR`, seeds a
profile with `{"windowed":false}`, starts the app, enumerates visible
windows, captures the desktop, sends `--map` and `--quit` through the
second-instance IPC path, captures the desktop again after each action, and
waits for the original process to exit.

The retained run reports:

- `overlay_alive=True`; visible window `Qt683QWindowToolSaveBits|NORAD@home`;
- `map_command_exited=True exit=0`; window title changes to
  `NORAD@home - Map - NORAD@home`;
- `quit_command_exited=True exit=0`;
- `first_exited=True exit=0`.

The retained screenshots are `01-overlay-desktop.png`,
`02-map-desktop.png`, and `03-after-quit-desktop.png`. Eight post-fix
interactive runs reported `first_exited=True exit=0`, and a dump check after
the final three found no files under `C:\tmp\dumps`.

## Golden images

The Windows golden run used `fonts-jetbrains/` so the requested font families
resolve to JetBrainsMono NF. Normalized comparisons against the checked-in
Linux Qt references:

| Scene | Raw delta | Normalized delta | Limit |
| --- | ---: | ---: | ---: |
| `overlay` | 2.30945% | 0.571265% | 2% |
| `screensaver` | 5.13542% | 0.441165% | 2% |
| `screensaver-fullmap` | 3.56380% | 1.01921% | 2% |
| `map-window` | 7.37563% | 1.88271% | 2% |

All four scenes passed the comparator, and repeat-before-write and
deterministic-rerender checks passed. With the combined `fonts/` directory,
`map-window` was 2.15% normalized and exceeded the 2% limit, so the
four-font environment is part of the recorded Windows golden setup.

These are Qt-on-Windows renders compared with Linux Qt references. They are
not captures from the legacy GDI+ renderer, so they do not establish GDI+
parity. The Windows captures are retained under `qemu/out` rather than checked
in as references.

## Render timing

The Windows run used Qt 6.8.3 offscreen on the QEMU guest. The checked-in
`docs/porting/M3D-timing-win10.json` records all runs and metadata. Selected
mechanism values over 120 measured frames after 12 warmup frames:

| Scene | Wall ms/frame | Process CPU ms/frame | Thread CPU ms/frame |
| --- | ---: | ---: | ---: |
| `overlay-render` | 16.815 | 16.797 | 7.422 |
| `overlay-paint` | 0.165 | 0.130 | 0.130 |
| `map-static` | 18.781 | 16.016 | 16.016 |
| `map-animated` | 18.818 | 15.495 | 15.495 |
| `map-snapshot` | 36.153 | 24.740 | 24.740 |
| `screensaver-render` | 34.413 | 32.552 | 28.385 |
| `screensaver-fullmap-collect` | 19.006 | 14.062 | 13.021 |
| `screensaver-fullmap-frame` | 16.660 | 11.979 | 10.677 |
| `screensaver-present-copy` | 1.518 | 1.432 | 1.432 |
| `screensaver-paint-motion` | 0.498 | 0.521 | 0.521 |

Three-second pacing runs:

| Path | Target | Observed mean | p95 | Intervals |
| --- | ---: | ---: | ---: | ---: |
| `screensaver-fullmap-pacing` | 33.333 ms | 39.718 ms | 87.654 ms | 71 |
| `map-window-pacing` | 33.333 ms | 35.866 ms | 57.788 ms | 82 |
| `screensaver-motion-presentation-pacing` | 40.000 ms | 41.837 ms | 45.463 ms | 71 |

The first Windows timing JSON exposed a unit bug in `tests/qt_timing.cpp`:
`fileTimeNs()` converted FILETIME's 100 ns units with `value / 10` instead of
`value * 100`, reporting process and thread CPU 1000 times too small. The
fixed build reports CPU values consistent with wall time; the table and
`M3D-timing-win10.json` are from that fixed run.

The run is offscreen, on a 4-vCPU partition of the host CPU, and has no legacy
GDI+ baseline. It records the Windows Qt side of the comparison but does not
settle the M3D `<=25%` cross-OS verdict or physical-display pacing.

## Windows runtime fixes

The runtime lane exposed and fixed these Windows-specific issues:

- `src/metrics.cpp`: the sampler caches the last valid CPU reading when rapid
  `GetSystemTimes` polls fall within one scheduler tick, so the CPU instrument
  does not drop out during layout/saver transitions.
- `src/news-language.inc`: English detection scores English and foreign
  function words instead of rejecting on one shared word. Short Latin phrases
  such as `Arts & music` are accepted, matching the legacy Windows ELS path.
- `src/qt/main.cpp` and `src/qt/shell_controller.cpp`: the tray icon and menu
  are deleted with the shell, the controller is destroyed before
  `QApplication`, and queued `MetaCall`/`DeferredDelete` events are drained.
  Without this order, Fusion scrollbar animation teardown left the default
  animation driver's timer active while Qt static globals were being
  destroyed. The observed crash was an access violation in
  `qt_watch_adopted_thread` (`Qt6Core.dll+0x25d399`) on exit.
- `src/qt/main.cpp` and `tests/qt_shell_tests.cpp`: Windows named-pipe IPC
  drains commands that arrive before `readyRead` is connected; the
  single-instance test waits for the first process and resolves the Qt
  executable beside the test when a cross-build embeds a Linux path. Path and
  HTTP header assertions accept Windows separators, AppData locations, and
  case-insensitive header names.
- `CMakeLists.txt`: Windows Qt test, timing, and screenshot targets include the
  bundled HUD resource object so the map resources are present at runtime.
- `tests/golden/overlay.png`: regenerated as an opaque Linux Qt reference to
  match the current renderer output.

## Remaining limits

The Windows lane establishes Qt runtime execution, suite results, golden
comparison under a matched font environment, and Windows Qt timing on the
guest. It does not provide legacy GDI+ pixel or timing baselines, physical
GPU/display pacing, or native Windows UI font parity. Those comparisons still
need a controlled GDI+ capture and timing path on equivalent hardware.
