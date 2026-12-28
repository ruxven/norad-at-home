# M4 — Neutral feeds and Linux platform providers

This milestone ports the remaining feed/parser translation units onto
platform-neutral seams and adds Linux implementations for the system, media,
local telemetry, and network-address services. The Qt shell now drives the
sampler and feed scheduling asynchronously and displays live readings while
the legacy Win32 shell remains intact.

## Portable feed seams

New headers/code under `src/platform/` isolate the last Win32 dependencies of
the neutral feed sources:

- **`resources.hpp` / `resources.cpp`**: `resourceData(id)` reads bundled
  `hud.rc` resources. Windows uses `FindResourceW`/`LockResource`; Linux reads
  the files under compile-time `NORAD_RESOURCE_ROOT` (with a
  `/proc/self/exe`-relative fallback). Resource IDs match `hud.rc`: 3 `world`,
  4 `catalog`, 7 `plants`, 9 `context`, 15 `borders`, 16 `transport`,
  17 `marnet`, 19 `parks`, 20 `physical`, 21 `news-places`, 22 `towns`.
- **`compression.hpp` / `compression.cpp`**: portable XPRESS-Huffman decoder
  for the bundled station catalog tiles (including the MS-XCA 28-byte block
  wrapper and 64 KiB chunk headers).
- **`png.hpp` / `png.cpp`**: zlib/PNG decoder (stored, fixed and dynamic
  deflate blocks; RGB/RGBA/palette; filters) returning `0xAARRGGBB` pixels for
  radar frames and terrain tiles.
- **`xml.hpp`**: read-only XML DOM parser for RSS, FAA TFR and NASA DSN feeds,
  with attributes, comments, CDATA and decimal/hex numeric entities.
- **`text.hpp` / `strings.hpp` / `files.hpp`**: strict UTF-8/width conversion
  and helpers, full-text decoding for summaries, and portable file existence
  checks.
- **`system_posix.cpp`**: Linux implementations of `SystemInfoProvider`,
  `MediaProvider`, `Sampler`, `CoolingReader`, `LocalReader` and
  `PublicAddress` (declarations stay in `platform/platform.hpp` and
  `instruments.hpp`).
- **`map_neutral.cpp`**: portable map atlas/search helpers that `map.cpp` and
  `map-search.cpp` still own on the legacy Windows build.

Neutralized/ported feed and instrument sources: `feeds.cpp` and its `.inc`
fragments, `stations.cpp`, `energy.cpp`, `restrictions.cpp`, `dsn.cpp`,
`receivers.cpp`, and `instruments.cpp`. `CMakeLists.txt` moves these into
`NORAD_CORE_SOURCES_NEUTRAL`; the visible Win32 shell keeps compiling the
original Win32 translation units (`data.cpp` WinHTTP, `metrics.cpp`,
`telemetry.cpp`, `map.cpp`, `map-search.cpp`, …) via
`NORAD_CORE_SOURCES_WIN32`. The Qt-only Windows target links
`norad_core_neutral` with `NORAD_NEUTRAL_HTTP` and explicitly adds the Win32
provider objects it needs.

Existing getter call sites keep the legacy `get == downloadFeed` pointer
identity that selects whether local telemetry files override HTTP feeds.

## Linux providers

All Linux providers are best-effort and read `/proc`, `/sys`, `statvfs`,
`/proc/net`, and optional user tools; missing capabilities publish an explicit
`N/A`/unavailable state instead of a synthetic zero.

- **System sampler**: CPU from `/proc/stat` deltas, memory from
  `/proc/meminfo`, mounted filesystem usage via `statvfs`, process/thread
  counts from `/proc/<pid>/status`, uptime, GPU busy/VRAM and battery from
  `/sys/class`, and RAPL/GPU power where exposed. Temperatures/fans use
  `CoolingReader` over hwmon/thermal sysfs. Network rates use `/proc/net/dev`
  with the default route interface resolved from `/proc/net/route`.
- **Adapter/public address**: interface name, local IPv4/IPv6 and link speed
  come from `getifaddrs` and sysfs; public IP uses the existing ipify fetch
  through `HttpClient`.
- **Audio**: volume/mute via `pactl`, `wpctl` or `busctl` when present; otherwise
  `N/A`. The audio spectrum reader is explicitly unavailable on Linux.
- **Media**: `MediaReader` polls MPRIS (`org.mpris.MediaPlayer2.*`) through
  `busctl --user`, reporting title/artist/position/duration when a player is
  playing and exposing `N/A` otherwise.
- **Local telemetry**: `LocalReader` samples disk I/O from `/proc/diskstats`
  (separate read/write rates), VRAM, battery health, disk health, top
  processes, latency/connectivity probes, local AI endpoint checks and
  optional local CSV telemetry files. Optional tools like `xprintidle` are
  used when available.
- **Network/time**: existing neutral clock/ephemeris code supplies real time
  readings; Linux local timezone/DST remains a known gap noted in M1.

## Qt shell wiring

`ShellController` now owns the `Sampler`, `Instruments` board, `Settings`,
`OrbitCatalog`, `LaunchTracker`, `CruiseService` and `PublicAddress` state.
`updateModel` drains completed futures and starts new blocking fetches on
`std::async` workers for:

- system samples and local readers,
- aircraft/marine map traffic,
- satellite catalog/pass prediction (persisted beside the profile),
- launches (with ledger/backoff), weather cache, public address and
  `Instruments` feed refreshes,
- clock/time rows and transition/alert scheduling.

Weather still uses the profile-adjacent `<profile>.weather.json` cache wired in
M4a. Feed results are applied into `Model` and painted through the existing
`OverlayWidget` placeholder/reading path; Settings/map windows remain M5
placeholders.

## Tests and validation

- `norad_core_tests` adds `m4_platform_feeds_and_providers`: bundled resource
  access, XPRESS-Huffman station tile decoding, PNG decoding, XML entity
  parsing, mocked Google News RSS + radar PNG frame parsing, NASA DSN parsing,
  unavailable spectrum reporting, Linux system summary/Sampler readings and
  sanity checks that sensor values are real (no bogus `0°C` sensors).
- `norad_qt_shell_tests` covers XDG `QtPaths`, `QtHttpClient`, weather
  fetch/cache persistence and shell configuration/overlay/IPC behavior.
- Live Linux probe verified weather, city search, aircraft, marine, launch,
  radar frames, news, DSN and UTC satellite prediction against real endpoints;
  `Sampler`, `CoolingReader` and `LocalReader` produced live Linux readings and
  explicit `N/A` for unavailable hardware. CelesTrak can rate-limit repeated
  catalog downloads (403), which is handled as a normal fetch failure.

Validation run with:

- Linux GCC and Clang Release builds, `ctest` (core smoke, core fixtures, Qt
  shell tests),
- `./tools/validate-mingw-container.sh --tests --jobs 8` for the legacy
  Windows shell, and
- Fedora 41 MinGW Qt 6 cross-build with both shells enabled and with
  `NORAD_BUILD_WIN32_SHELL=OFF`.

## Known Linux limitations

- Spectral audio analysis is unavailable (`N/A`) until a Pulse/PipeWire FFT
  source is added; volume/mute and MPRIS metadata are available via CLI tools.
- Hardware-specific sensors (fans, some temperatures, RAPL/GPU VRM power,
  UPS/battery health) depend on kernel/sysfs exposure and otherwise show
  `N/A`.
- `MediaReader` intentionally uses `busctl --user` rather than adding a Qt DBus
  dependency; no Fedora MinGW Qt DBus package is required.
- Full Qt rendering, map window, settings dialog and screensaver parity remain
  M5.

## Retrospective for later milestones

These are the concrete pitfalls that cost time in M4 and the checks to run next
time.

### Binary and text formats

- Bundled station tiles are not a bare XPRESS-Huffman stream. Each tile has a
  28-byte wrapper (`p[4] == 24`, `p[7] == 4`, compressed size at `p + 24`)
  followed by 64 KiB chunk headers and then the 256-byte canonical table. Decode
  the wrapper before the table; a decompressor that works on standalone blocks
  will fail without that step.
- Deflate block headers are 1-bit `BFINAL` plus 2-bit `BTYPE`, and zlib input
  starts with a 2-byte header that must be skipped. Test the decoder against a
  known PNG fixture as well as live radar and terrain tiles.
- XML numeric character references include forms such as `&#x1F;`. Strip
  `#x`/`#X` before calling `stoul`; test decimal, hex, and named entities.
- `fromBytes` truncates long strings around 320 bytes. Headlines that need full
  text must use the UTF-8 decode helper instead of the truncated preview.

### Neutral source and Windows build guards

- `norad_core_no_win32_headers` rejects direct Win32 header includes even inside
  `#ifdef _WIN32`. Do not add `#include <mmsystem.h>` to a neutral source;
  `instruments.cpp` declares `PlaySoundW` directly for the legacy Windows path.
  Use the platform headers under `src/platform/` for types and helpers.
- `norad_core_neutral` on Windows explicitly adds Win32 provider objects such as
  `metrics.cpp`, which also includes `readings.inc`. Keep definitions unique:
  `parseAddress` is supplied by `metrics.cpp` on Windows, so the portable copy in
  `data_common.cpp` is Linux-only. Linux-only `PublicAddress` methods live in
  `system_posix.cpp` and must not be duplicated on Windows.
- The neutral Windows target still compiles against `hud.hpp` with `_WIN32`
  defined. Gate the full Win32 `Settings` struct with
  `defined(_WIN32) && !defined(NORAD_NEUTRAL_HTTP)`; otherwise
  `Settings::updateReports` calls `Settings::sync()` from the legacy UI that is
  not linked into the Qt target. Make `NORAD_NEUTRAL_HTTP` public on
  `norad_core_neutral` so consumers see the same definitions.
- Fedora 41 MinGW Qt 6 is packaged as `mingw64-qt6-qtbase`, not
  `mingw64-qt6-qtbase-devel`. A read-only source mount also makes the
  `copy_outputs.cmake` dist copy warn; that warning is harmless and should not
  fail validation.

### Linux provider parsing

- `/proc/net/route` fields are hexadecimal. The default route has destination
  `00000000` and flags `0001`; the default interface name is a separate field
  from the metric. Check the parser output against `ip route` rather than
  assuming the first line is the default route.
- `/proc/diskstats` needs two samples before producing rates. Report read and
  write separately, and make the headline read plus write explicit instead of
  duplicating one direction.
- A missing sysfs/proc field is different from a measured zero. Publish an
  explicit `N/A` or unavailable state when a capability is absent, while keeping
  real zeroes (idle CPU, zero fan RPM, zero disk activity) as numbers.

### Feeds and live probes

- `OrbitCatalog` writes both `<profile>.satellites.csv` and
  `<profile>.satellites.csv.retry`. Deleting only the CSV leaves a persisted
  backoff in place, which makes a later probe look broken. Remove both sidecars
  for a cold live test.
- CelesTrak rate-limits repeat downloads with HTTP 403 and the existing backoff
  is supposed to persist across restarts. Treat that as a normal fetch failure
  in live checks and verify catalog parsing with the fake HTTP fixture.
- RainViewer availability varies on this host. Verify radar frame parsing with a
  fake HTTP response containing a real PNG frame, and treat the live frame list
  as a smoke test rather than the only proof.
- Keep legacy cache names (`<profile>.weather.json`, `<profile>.satellites.csv`)
  beside the profile. XDG directories are the default location, not a reason to
  rename profile-adjacent caches; `restorePreferences(portable, local)` must keep
  portable config priority.

### Tests and validation

- Qt tests share a process-wide `HttpClient`. In the weather test, disable all
  other readings before enabling `Weather` and `Weekly`; otherwise newly wired
  feeds consume the fake client's responses and the test becomes order-dependent.
- Run both GCC and Clang `ctest` after every provider edit. Clang catches
  unused private fields and sign comparisons that GCC `-Wall -Wextra` may not;
  fix those before the cross-build pass.
- Re-run the legacy MinGW container validation after touching shared headers or
  `data_common.cpp`. The Windows neutral link is the first place duplicate
  definitions and missing legacy symbols show up.
- Before committing, run `git diff --check`, both Linux builds/tests, the legacy
  MinGW validation, and the Fedora MinGW Qt cross-build with
  `NORAD_BUILD_WIN32_SHELL` both on and off.
