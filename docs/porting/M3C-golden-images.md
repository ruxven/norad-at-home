# M3C golden-image tests

M3C adds `norad_qt_golden_tests`, a deterministic regression test for the
portable renderer. It exercises the same production classes as the Qt shell,
not a second renderer:

| Scene | Path | Size |
| --- | --- | --- |
| `overlay` | `OverlayWidget::renderFrame`, then `QWidget::render` | 640x410 |
| `screensaver` | `SaverFrame::render`, `SaverWidget::presentFrame` | 960x540 |
| `screensaver-fullmap` | `SaverFrame::render` into `FullMapView` | 640x480 |
| `map-window` | `FullMapView::collect` and `paint`, with the same alpha/copy step as `MapCanvas` | 800x600 |

The overlay scene contains CPU, memory, UTC clock, and weather. The map scenes
contain 24 synthetic aircraft and 16 synthetic vessels. All scenes use UTC
`1700000000`, steady-clock time `1000000`, the same test place, fixed sample
values, and seeded layout/feed random generators. They do not open network
connections, read the user's profile, or use the current time. The test forces
`QT_QPA_PLATFORM=offscreen` before constructing `QApplication`.

## References and comparison

`tests/golden/*.png` contains four checked-in references. They were generated
on the Linux Qt host described below; they are regression references for this
port, not captures from the Windows GDI+ renderer. A Windows Qt capture lane
and its font caveats are recorded in [M3E-windows-evidence.md](M3E-windows-evidence.md);
a Windows GDI+ baseline is still needed for a true cross-renderer parity
claim.

Both rendered images and references are normalized to `QImage::Format_ARGB32`
before comparison. The comparator reports raw and adjusted pixel deltas:

- channel deltas of at most 12 are ignored;
- a delta of at most 96 is ignored on a high-contrast edge, where font
  hinting and antialiasing differ between rasterizers;
- every other differing pixel counts toward the 2% limit;
- size mismatches and missing or corrupt references fail.

The test also renders every scene twice in a fresh call and requires identical
pixels. The normal CTest never writes references. All four scenes currently
compare at 0% adjusted delta, and a clean-room regeneration produced
byte-identical PNG files.

## Running and regenerating

With a configured build:

```sh
cmake --build build --target norad_qt_golden_tests -j8
ctest --test-dir build --output-on-failure -R '^norad_qt_golden_tests$'
```

To regenerate references deliberately:

```sh
QT_QPA_PLATFORM=offscreen ./build/norad_qt_golden_tests --regenerate
# or
QT_QPA_PLATFORM=offscreen NORAD_GOLDEN_REGENERATE=1 ./build/norad_qt_golden_tests
```

`NORAD_GOLDEN_DIR` overrides the reference directory. CMake passes the source
`tests/golden` directory as `NORAD_GOLDEN_SOURCE_DIR`, and the executable also
searches nearby `tests/golden` paths for direct builds. Normal runs fail when
the directory or a reference is absent, when a PNG cannot be decoded, or when
a reference has the wrong dimensions. `--self-test` runs only the
missing/corrupt/wrong-size reference checks.

Regenerate references only after inspecting a visual change. Do not use
regeneration to make a rendering regression pass.

## Fonts and limits

The repository ships no fonts. On this host `fc-match` resolves `DejaVu Sans`,
`Segoe UI`, and `Consolas` to `JetBrainsMono Nerd Font`; the golden executable
prints the Qt font substitutions it sees. The references therefore include
that font environment. A different host can exceed the 2% threshold even when
the renderer code is unchanged, so font packages and Qt versions must be
recorded when comparing results.

The scenes cover base-atlas map rendering, not street or terrain close-ups.
Those close-ups require portable asynchronous `MapDetails` extraction. Map
interaction, search, settings, and screensaver fullscreen/idle/preview behavior
belong to M5.

## Windows Qt validation

A Windows 10 QEMU guest ran the same test executable with Qt 6.8.3 and the
four-font `fonts-jetbrains/` directory, which resolves the DejaVu families to
JetBrainsMono NF. All scenes passed the 2% normalized limit: `overlay`
0.571265%, `screensaver` 0.441165%, `screensaver-fullmap` 1.01921%, and
`map-window` 1.88271%. Repeat-before-write and deterministic-rerender checks
also passed, and the Windows Qt captures were written with exact readback.
With the combined 16-font directory, `map-window` reached 2.15% normalized and
failed, so the font environment is part of the recorded result. These are
Qt-on-Windows renders, not GDI+ captures; details and artifact paths are in
[M3E-windows-evidence.md](M3E-windows-evidence.md).

## Validation

The checks below ran on the M3 tree:

- CTest golden run: all four scenes passed at 0% adjusted delta.
- Two fresh renders of every scene: pixel-identical.
- Missing, corrupt, and wrong-sized references: each failed with the expected
  diagnostic and exit status 1.
- Regeneration into a temporary directory: completed, then all checks passed;
  all four regenerated PNGs were byte-identical to the checked-in files.