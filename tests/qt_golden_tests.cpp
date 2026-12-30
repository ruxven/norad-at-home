// M3C golden-image regression tests.
//
// Deterministic synthetic scenes are rendered through the same portable
// production paths as the Qt shell:
//   * OverlayWidget::renderFrame (Surface::render + QImage presentation)
//   * SaverFrame::render + SaverWidget::presentFrame
//   * FullMapView::collect/paint (the windowed MapCanvas rendering path)
//
// References live in tests/golden/*.png. Normal runs never write references.
// Regenerate explicitly with --regenerate or NORAD_REGENERATE_GOLDEN=1.
// --update-golden, NORAD_UPDATE_GOLDEN=1, and the original
// NORAD_GOLDEN_REGENERATE=1 spelling remain accepted as aliases.
// Missing, corrupt, wrong-sized, or mismatched references fail the test.
//
// The reference directory can be set authoritatively with --golden-dir PATH
// or NORAD_GOLDEN_DIR. An override is used verbatim, even when it does not
// exist, so a missing directory cannot silently fall back to another tree.
#include "qt/overlay_widget.hpp"
#include "qt/screensaver_widget.hpp"
#include "full-map.hpp"
#include "map-selection.hpp"
#include "platform/resources.hpp"
#include "screensaver.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontInfo>
#include <QImage>
#include <QLocale>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <vector>

using namespace hud;
using namespace hud::qt;

namespace {
namespace fs = std::filesystem;

constexpr Tick kUtc = 1'700'000'000; // 2023-11-14 22:13:20 UTC
constexpr Tick kNow = 1'000'000;     // fixed steady-clock millisecond value
constexpr double kMaxDeltaPercent = 2.0;
constexpr std::array<unsigned char, 3> kOverlayBackground{16, 23, 33};

// Per-channel tolerances. Small differences (font hinting, antialiasing,
// subpixel positioning) are ignored. Larger differences are also ignored on
// high-contrast edges, which are where text rasterization varies most. Any
// difference above kEdgeTolerance still counts, so real rendering changes
// cannot hide in text-heavy regions.
constexpr int kSoftTolerance = 12;
constexpr int kEdgeTolerance = 96;
constexpr int kEdgeLumaRange = 40;

struct RgbaImage {
    int width = 0;
    int height = 0;
    std::vector<unsigned char> pixels; // tightly packed R,G,B,A bytes

    bool isNull() const {
        return width <= 0 || height <= 0 ||
               pixels.size() != size_t(width) * size_t(height) * 4;
    }
    QSize size() const { return QSize(width, height); }
    size_t offset(int x, int y) const {
        return (size_t(y) * size_t(width) + size_t(x)) * 4;
    }
    const unsigned char* pixel(int x, int y) const {
        return pixels.data() + offset(x, y);
    }
};

struct Scene {
    const char* name;
    const char* description;
    QSize expectedSize;
    std::function<RgbaImage()> render;
};

struct Diff {
    qint64 total = 0;
    qint64 rawDifferent = 0;
    qint64 countedDifferent = 0;
    int rawMaxDelta = 0;
    int countedMaxDelta = 0;
    bool sizeMismatch = false;

    double percent() const {
        return total > 0 ? 100.0 * double(countedDifferent) / double(total) : 100.0;
    }
    double rawPercent() const {
        return total > 0 ? 100.0 * double(rawDifferent) / double(total) : 100.0;
    }
};

QString qtPath(const fs::path& path) {
    return QString::fromStdWString(path.wstring());
}

// Convert a QImage to explicit byte-ordered RGBA. Format_RGBA8888 has a
// defined R,G,B,A byte order on every host, unlike Format_ARGB32's native
// 32-bit word. Map/screensaver RGB paths call this on opaque images and then
// force alpha to 255, so their unused alpha byte cannot affect comparison.
RgbaImage canonicalRgba(const QImage& source) {
    RgbaImage result;
    if (source.isNull()) return result;
    const QImage rgba = source.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.isNull()) return result;
    result.width = rgba.width();
    result.height = rgba.height();
    result.pixels.resize(size_t(result.width) * size_t(result.height) * 4);
    for (int y = 0; y < result.height; ++y) {
        std::memcpy(result.pixels.data() + size_t(y) * size_t(result.width) * 4,
                    rgba.constScanLine(y), size_t(result.width) * 4);
    }
    return result;
}

RgbaImage canonicalOpaque(const QImage& source) {
    RgbaImage result = canonicalRgba(source);
    for (size_t i = 3; i < result.pixels.size(); i += 4) result.pixels[i] = 255;
    return result;
}

RgbaImage canonicalOverlay(const QImage& source) {
    // OverlayWidget presents premultiplied ARGB. Composite it over the same
    // dark neutral background the native overlay uses instead of comparing
    // transparent pixels whose hidden RGB varies by rasterizer.
    const QImage premultiplied =
        source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    RgbaImage result;
    result.width = premultiplied.width();
    result.height = premultiplied.height();
    result.pixels.resize(size_t(result.width) * size_t(result.height) * 4);
    for (int y = 0; y < result.height; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(premultiplied.constScanLine(y));
        for (int x = 0; x < result.width; ++x) {
            const QRgb p = row[x];
            const unsigned alpha = qAlpha(p);
            const unsigned inverse = 255 - alpha;
            unsigned char* out = result.pixels.data() + result.offset(x, y);
            out[0] = static_cast<unsigned char>(std::min(255u, qRed(p) +
                (kOverlayBackground[0] * inverse + 127u) / 255u));
            out[1] = static_cast<unsigned char>(std::min(255u, qGreen(p) +
                (kOverlayBackground[1] * inverse + 127u) / 255u));
            out[2] = static_cast<unsigned char>(std::min(255u, qBlue(p) +
                (kOverlayBackground[2] * inverse + 127u) / 255u));
            out[3] = 255;
        }
    }
    return result;
}

QImage imageForSave(const RgbaImage& image) {
    if (image.isNull()) return {};
    QImage result(image.width, image.height, QImage::Format_RGBA8888);
    if (result.isNull()) return {};
    for (int y = 0; y < image.height; ++y) {
        std::memcpy(result.scanLine(y),
                    image.pixels.data() + size_t(y) * size_t(image.width) * 4,
                    size_t(image.width) * 4);
    }
    return result;
}

bool samePixels(const RgbaImage& a, const RgbaImage& b) {
    return a.width == b.width && a.height == b.height &&
           a.pixels.size() == b.pixels.size() &&
           std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size()) == 0;
}

int lumaAt(const RgbaImage& image, int x, int y) {
    const unsigned char* p = image.pixel(x, y);
    const unsigned alpha = p[3];
    const unsigned r = p[0] * alpha / 255;
    const unsigned g = p[1] * alpha / 255;
    const unsigned b = p[2] * alpha / 255;
    return int((r * 299 + g * 577 + b * 114) / 1000);
}

bool highContrastEdge(const RgbaImage& image, int x, int y) {
    int low = 255, high = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const int sx = std::clamp(x + dx, 0, image.width - 1);
            const int sy = std::clamp(y + dy, 0, image.height - 1);
            const int luma = lumaAt(image, sx, sy);
            low = std::min(low, luma);
            high = std::max(high, luma);
        }
    }
    return high - low >= kEdgeLumaRange;
}

Diff compareImages(const RgbaImage& expected, const RgbaImage& actual) {
    Diff diff;
    if (expected.isNull() || actual.isNull() || expected.size() != actual.size()) {
        diff.sizeMismatch = true;
        return diff;
    }
    diff.total = qint64(expected.width) * expected.height;
    for (int y = 0; y < expected.height; ++y) {
        for (int x = 0; x < expected.width; ++x) {
            const unsigned char* a = expected.pixel(x, y);
            const unsigned char* b = actual.pixel(x, y);
            const int dr = std::abs(int(a[0]) - int(b[0]));
            const int dg = std::abs(int(a[1]) - int(b[1]));
            const int db = std::abs(int(a[2]) - int(b[2]));
            const int da = std::abs(int(a[3]) - int(b[3]));
            const int delta = std::max(std::max(dr, dg), std::max(db, da));
            if (delta == 0) continue;
            ++diff.rawDifferent;
            diff.rawMaxDelta = std::max(diff.rawMaxDelta, delta);
            if (delta <= kSoftTolerance) continue;
            if (delta <= kEdgeTolerance &&
                (highContrastEdge(expected, x, y) || highContrastEdge(actual, x, y)))
                continue; // text hinting / antialiasing neighborhood
            ++diff.countedDifferent;
            diff.countedMaxDelta = std::max(diff.countedMaxDelta, delta);
        }
    }
    return diff;
}

bool hasContent(const RgbaImage& image) {
    if (image.isNull() || image.width < 16 || image.height < 16) return false;
    std::set<std::array<unsigned char, 4>> colors;
    qint64 visible = 0;
    const qint64 sampled = qint64((image.width + 1) / 2) * ((image.height + 1) / 2);
    for (int y = 0; y < image.height; y += 2) {
        for (int x = 0; x < image.width; x += 2) {
            const unsigned char* p = image.pixel(x, y);
            if (p[3] > 0) ++visible;
            if (colors.size() < 4096)
                colors.insert({p[0], p[1], p[2], p[3]});
        }
    }
    return visible > sampled / 100 && colors.size() > 16;
}

Config baseConfig() {
    Config config;
    config.windowed = false;
    config.scale = 100;
    config.columns = 1;
    config.rows = 1;
    config.corner = 0;
    config.margin = 20;
    config.animate = false;
    config.fullMap = false;
    config.useUtc = true;
    config.fahrenheit = false;
    config.language = Language::English;
    config.place = Place{L"Testville", 40.0, -75.0, L", US"};
    config.skin = Skin::Default;
    config.brightness = 100;
    config.setAllReadings(false);
    return config;
}

void setSample(Model& model, Metric id, const wchar_t* title, const wchar_t* digits,
               const wchar_t* unit, double value, double percent,
               const wchar_t* detail = L"") {
    auto& reading = model.sample[id];
    reading.title = title;
    reading.digits = digits;
    reading.unit = unit;
    reading.value = value;
    reading.percent = percent;
    reading.detail = detail;
}

void seedModel(Model& model) {
    model.viewUtc = kUtc;
    // Layout/aircraft random generators are seeded from wall clocks by
    // default. Pin every generator that can influence a synthetic scene.
    model.layout.rng.seed(0x4d3343u);
    model.layout.rotationSeed = 0x4d3343u;
    model.air.rng.seed(0x4d3343u);
}

void seedMapRandom(FullMapView& view) {
    // FullMapView's member initializer seeds from defaultNowMs(). Reseed after
    // construction so comment/callout scheduling is fixed too.
    view.cueRandom.seed(0x4d3343u);
}

void addSyntheticTraffic(Model& model, const Config& config, int planes, int ships) {
    model.air.select(config.place);
    model.air.feed.ok = true;
    model.air.stamp = kUtc;
    for (int i = 0; i < planes; ++i) {
        model.air.feed.planes.push_back(Flight{
            std::wstring(L"FLT") + std::to_wstring(i), double(20 + i % 4),
            double((i * 37) % 360), double(35 + (i * 11) % 260),
            double(1200 + i * 320), double(110 + i * 7), double((i * 29) % 360)});
        auto& plane = model.air.feed.planes.back();
        plane.address = 0x100000 + unsigned(i);
        plane.age = 0;
    }
    model.air.index = 0;

    model.marine.select(config.place, false);
    model.marine.feed.ok = true;
    for (int i = 0; i < ships; ++i) {
        model.marine.feed.include({unsigned(50 + i),
            std::wstring(L"SHIP") + std::to_wstring(i), 3,
            double((i * 43) % 360), 0, 0, 0, 0, 0, true});
    }
    model.marine.index = 0;
}

RgbaImage renderOverlay() {
    Config config = baseConfig();
    config.columns = 2;
    config.rows = 2;
    for (Metric id : {Cpu, Ram, Clock, Weather}) config.setReading(id, true);

    Model model;
    seedModel(model);
    setSample(model, Cpu, L"CPU LOAD", L"23", L"%", 23, 23, L"8 cores");
    setSample(model, Ram, L"MEMORY", L"4.2", L"GB", 55, 55, L"3.8 GB free");
    setSample(model, Clock, L"UTC", L"22:13:20", L"", 0, 0, L"");
    setSample(model, Weather, L"WEATHER", L"18", L"°C", 18, 0, L"Clear");
    model.layout.grid = Grid{320, config.columns, config.rows};
    model.arrange(config, kNow);
    model.layout.grid.pack(model, config);

    OverlayWidget widget;
    if (!widget.renderFrame(model, config, kUtc)) return {};
    const QSize size(widget.frameWidth(), widget.frameHeight());
    if (size.isEmpty()) return {};
    widget.resize(size);
    QImage target(size, QImage::Format_ARGB32_Premultiplied);
    if (target.isNull()) return {};
    target.fill(Qt::transparent);
    widget.render(&target);
    return canonicalOverlay(target);
}

RgbaImage renderScreensaver() {
    constexpr int width = 960, height = 540;
    Config config = baseConfig();
    for (Metric id : {Cpu, Ram, Clock, Weather}) config.setReading(id, true);

    Model model;
    seedModel(model);
    setSample(model, Cpu, L"CPU LOAD", L"23", L"%", 23, 23, L"8 cores");
    setSample(model, Ram, L"MEMORY", L"4.2", L"GB", 55, 55, L"3.8 GB free");
    setSample(model, Clock, L"UTC", L"22:13:20", L"", 0, 0, L"");
    setSample(model, Weather, L"WEATHER", L"18", L"°C", 18, 0, L"Clear");
    model.layout.grid = SaverFrame::gridFor(width, height);
    model.arrange(config, kNow);
    model.layout.grid.pack(model, config);

    SaverFrame frame;
    frame.widget = false;
    frame.atlas.motion.live = false;
    Model working = model;
    if (!frame.render(working, config, width, height, kUtc, kNow)) return {};
    SaverWidget widget;
    widget.resize(width, height);
    if (!widget.presentFrame(frame)) return {};
    return canonicalOpaque(widget.sourceImage());
}

Config fullMapConfig(bool windowed) {
    Config config = baseConfig();
    config.fullMap = true;
    config.animate = false;
    config.setReading(Aircraft, true);
    config.setReading(Marine, true);
    config.windowDensity = maxDensity;
    config.windowRadius = 100;
    config.windowMinutes = defaultReportMinutes;
    if (windowed) {
        MapSelectionState state;
        state.window = true;
        // Count means the map window shows every enabled category. Using
        // Aircraft here would make mapSelection() intentionally drop Marine.
        state.focus = Count;
        state.radius = config.windowRadius;
        state.location = config.place;
        state.home = config.place;
        state.density = config.windowDensity;
        state.minutes = config.windowMinutes;
        config = mapSelection(config, state);
        config.animate = false;
        config.useUtc = true;
    }
    return config;
}

bool targetCounts(const FullMapView& view, size_t& aircraft, size_t& vessels) {
    aircraft = vessels = 0;
    for (const auto& target : view.targets) {
        if (target.type == Aircraft || target.type == AirEmergency) ++aircraft;
        if (target.type == Marine) ++vessels;
    }
    return aircraft > 0 && vessels > 0;
}

RgbaImage renderScreensaverFullMap() {
    constexpr int width = 640, height = 480;
    Config config = fullMapConfig(false);

    Model model;
    seedModel(model);
    addSyntheticTraffic(model, config, 24, 16);
    model.layout.grid = SaverFrame::gridFor(width, height);
    model.arrange(config, kNow);
    model.layout.grid.pack(model, config);

    SaverFrame frame;
    frame.widget = false;
    frame.atlas.motion.live = false;
    seedMapRandom(frame.survey);
    Model working = model;
    if (!frame.render(working, config, width, height, kUtc, kNow)) return {};
    size_t aircraft = 0, vessels = 0;
    if (!targetCounts(frame.survey, aircraft, vessels)) return {};
    SaverWidget widget;
    widget.resize(width, height);
    if (!widget.presentFrame(frame)) return {};
    return canonicalOpaque(widget.sourceImage());
}

RgbaImage renderMapWindow() {
    constexpr int width = 800, height = 600;
    Config config = fullMapConfig(true);

    Model model;
    seedModel(model);
    addSyntheticTraffic(model, config, 24, 16);

    FullMapView view;
    view.windowed = true;
    view.widget = false;
    view.manual.miles = config.windowRadius;
    view.manual.dpi = 1.0f;
    view.manual.layer = Count;
    view.manual.startingCity = config.place;
    seedMapRandom(view);
    view.resize(width, height, 0);
    view.collect(model, config, kUtc, kNow);

    MapPicks picks;
    std::vector<std::uint32_t> pixels;
    view.paint(pixels, kNow, &picks);
    size_t aircraft = 0, vessels = 0;
    if (!targetCounts(view, aircraft, vessels)) return {};
    if (view.width <= 0 || view.height <= 0 ||
        pixels.size() < size_t(view.width) * size_t(view.height))
        return {};

    RgbaImage result;
    result.width = view.width;
    result.height = view.height;
    result.pixels.resize(size_t(result.width) * size_t(result.height) * 4);
    for (int y = 0; y < result.height; ++y) {
        for (int x = 0; x < result.width; ++x) {
            const std::uint32_t pixel = pixels[size_t(y) * size_t(result.width) + size_t(x)];
            unsigned char* out = result.pixels.data() + result.offset(x, y);
            out[0] = static_cast<unsigned char>((pixel >> 16) & 0xffu);
            out[1] = static_cast<unsigned char>((pixel >> 8) & 0xffu);
            out[2] = static_cast<unsigned char>(pixel & 0xffu);
            out[3] = 255;
        }
    }
    return result;
}

const std::vector<Scene>& scenes() {
    static const std::vector<Scene> all = {
        {"overlay", "2x2 HUD instruments (Surface::render via OverlayWidget)",
         QSize(640, 410), renderOverlay},
        {"screensaver", "960x540 screensaver wall (SaverFrame::render)",
         QSize(960, 540), renderScreensaver},
        {"screensaver-fullmap", "640x480 full-map screensaver (FullMapView::paint)",
         QSize(640, 480), renderScreensaverFullMap},
        {"map-window", "800x600 windowed map (MapCanvas-equivalent FullMapView path)",
         QSize(800, 600), renderMapWindow},
    };
    return all;
}

struct Options {
    bool update = false;
    bool selfTestOnly = false;
    bool haveGoldenDir = false;
    fs::path goldenDir;
};

fs::path defaultGoldenDir() {
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    std::vector<fs::path> candidates;
    auto add = [&](const fs::path& path) {
        if (path.empty()) return;
        const fs::path normalized = path.lexically_normal();
        if (std::find(candidates.begin(), candidates.end(), normalized) == candidates.end())
            candidates.push_back(normalized);
    };
    if (!ec) {
        add(cwd / "tests" / "golden");
        add(cwd / "golden");
    }
    const fs::path exeDir =
        fs::path(QCoreApplication::applicationDirPath().toStdWString());
    add(exeDir / "tests" / "golden");
    add(exeDir / "golden");
    fs::path ancestor = exeDir;
    for (int i = 0; i < 6; ++i) {
        ancestor = ancestor.parent_path();
        if (ancestor.empty()) break;
        add(ancestor / "tests" / "golden");
    }
#ifdef NORAD_GOLDEN_SOURCE_DIR
    add(fs::path(NORAD_GOLDEN_SOURCE_DIR));
#endif
    const fs::path sourceFile = fs::path(__FILE__);
    if (sourceFile.is_absolute()) {
        add(sourceFile.parent_path() / "golden");
    } else {
        if (!ec) add(cwd / sourceFile.parent_path() / "golden");
        add(exeDir / sourceFile.parent_path() / "golden");
    }
    for (const auto& candidate : candidates)
        if (fs::is_directory(candidate, ec)) return candidate;
    if (!candidates.empty()) return candidates.front();
    return fs::path("tests/golden");
}

bool parseOptions(const QStringList& args, Options& options) {
    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args[i];
        auto needValue = [&](const char* flag) -> QString {
            if (i + 1 >= args.size()) {
                std::cerr << flag << " requires a directory\n";
                return {};
            }
            return args[++i];
        };
        if (arg == QStringLiteral("--update-golden") ||
            arg == QStringLiteral("--regenerate")) {
            options.update = true;
        } else if (arg == QStringLiteral("--self-test")) {
            options.selfTestOnly = true;
        } else if (arg == QStringLiteral("--golden-dir")) {
            const QString value = needValue("--golden-dir");
            if (value.isEmpty()) return false;
            options.goldenDir = fs::path(value.toStdWString());
            options.haveGoldenDir = true;
        } else if (arg.startsWith(QStringLiteral("--golden-dir="))) {
            const QString value = arg.mid(QStringLiteral("--golden-dir=").size());
            if (value.isEmpty()) {
                std::cerr << "--golden-dir requires a directory\n";
                return false;
            }
            options.goldenDir = fs::path(value.toStdWString());
            options.haveGoldenDir = true;
        } else if (arg == QStringLiteral("--help") || arg == QStringLiteral("-h")) {
            std::cout
                << "Usage: norad_qt_golden_tests [--update-golden] [--golden-dir PATH]\n"
                << "                          [--self-test]\n"
                << "  --update-golden       render and replace all references\n"
                << "  --golden-dir PATH     authoritative reference directory\n"
                << "  --self-test           only run reference-validation checks\n"
                << "  --regenerate          alias for --update-golden\n"
                << "  NORAD_UPDATE_GOLDEN=1 same as --update-golden\n"
                << "  NORAD_GOLDEN_REGENERATE=1  legacy alias for --update-golden\n"
                << "  NORAD_GOLDEN_DIR      reference directory (CLI takes priority)\n";
            return false;
        } else {
            std::cerr << "Unknown argument: " << arg.toStdString() << "\n";
            return false;
        }
    }
    return true;
}

struct ResourceSpec {
    unsigned id;
    const char* name;
    char magic[5];
};

bool validateMapResources(bool verbose) {
    // Atlas format shared by all six map resources: magic, 60*120+1
    // little-endian u32 tile bounds, then the tile payload.
    constexpr size_t columns = 60, rows = 120;
    constexpr size_t entries = columns * rows + 1;
    constexpr size_t header = 4 + 4 * entries;
    constexpr std::array<ResourceSpec, 6> specs{{
        {3, "world/HUD1", "HUD1"},
        {9, "context/GEO1", "GEO1"},
        {15, "borders/ADM1", "ADM1"},
        {16, "transport/NET1", "NET1"},
        {17, "marnet/SEA1", "SEA1"},
        {20, "physical/PHY1", "PHY1"},
    }};
    bool ok = true;
    for (const auto& spec : specs) {
        const std::string bytes = resourceData(spec.id);
        if (bytes.size() < header) {
            std::cerr << "[FAIL] map resource " << spec.name << " is missing or truncated\n";
            ok = false;
            continue;
        }
        if (std::memcmp(bytes.data(), spec.magic, 4) != 0) {
            std::cerr << "[FAIL] map resource " << spec.name << " has a bad signature\n";
            ok = false;
            continue;
        }
        const size_t payload = bytes.size() - header;
        std::uint32_t previous = 0;
        bool valid = true;
        for (size_t i = 0; i < entries; ++i) {
            const unsigned char* p =
                reinterpret_cast<const unsigned char*>(bytes.data()) + 4 + i * 4;
            const std::uint32_t bound = std::uint32_t(p[0]) |
                                        (std::uint32_t(p[1]) << 8) |
                                        (std::uint32_t(p[2]) << 16) |
                                        (std::uint32_t(p[3]) << 24);
            if (bound < previous || bound > payload) {
                std::cerr << "[FAIL] map resource " << spec.name
                          << " has invalid tile bounds at entry " << i << "\n";
                valid = false;
                break;
            }
            previous = bound;
        }
        if (valid && previous != payload) {
            std::cerr << "[FAIL] map resource " << spec.name
                      << " final tile bound does not match payload size\n";
            valid = false;
        }
        if (!valid) {
            ok = false;
            continue;
        }
        if (verbose) {
            std::cout << "[PASS] map_resource " << spec.name << " ("
                      << bytes.size() << " bytes)\n";
        }
    }
    return ok;
}

enum class RefStatus { Ok, Missing, Corrupt, WrongSize };

RefStatus loadReference(const fs::path& path, const QSize& expected, RgbaImage& image) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return RefStatus::Missing;
    const QImage loaded(qtPath(path));
    if (loaded.isNull()) return RefStatus::Corrupt;
    if (expected.isValid() && loaded.size() != expected) return RefStatus::WrongSize;
    image = canonicalRgba(loaded);
    if (image.isNull()) return RefStatus::Corrupt;
    return RefStatus::Ok;
}

bool checkReferenceFailureModes() {
    const fs::path root = fs::temp_directory_path() /
        ("norad-golden-selftest-" + std::to_string(QCoreApplication::applicationPid()));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    if (ec) {
        std::cerr << "[FAIL] cannot create temporary directory for reference validation\n";
        return false;
    }

    bool ok = true;
    RgbaImage image;
    if (loadReference(root / "missing.png", QSize(8, 8), image) != RefStatus::Missing) {
        std::cerr << "[FAIL] missing reference was not reported as missing\n";
        ok = false;
    }
    const fs::path corrupt = root / "corrupt.png";
    {
        QFile file(qtPath(corrupt));
        if (!file.open(QIODevice::WriteOnly) || file.write("not a png") < 0) {
            std::cerr << "[FAIL] cannot create corrupt reference fixture\n";
            ok = false;
        }
    }
    if (loadReference(corrupt, QSize(8, 8), image) != RefStatus::Corrupt) {
        std::cerr << "[FAIL] corrupt reference was not reported as corrupt\n";
        ok = false;
    }
    const fs::path wrongSize = root / "wrong-size.png";
    QImage small(4, 4, QImage::Format_RGBA8888);
    small.fill(Qt::black);
    if (!small.save(qtPath(wrongSize), "PNG") ||
        loadReference(wrongSize, QSize(8, 8), image) != RefStatus::WrongSize) {
        std::cerr << "[FAIL] wrong-sized reference was not rejected\n";
        ok = false;
    }
    fs::remove_all(root, ec);
    if (ok) std::cout << "[PASS] reference_validation (missing/corrupt/wrong-size rejected)\n";
    return ok;
}

bool renderTwice(const Scene& scene, RgbaImage& first, RgbaImage& second) {
    first = scene.render();
    second = scene.render();
    if (first.isNull() || !hasContent(first)) {
        std::cerr << "[FAIL] " << scene.name
                  << ": renderer produced no usable image\n";
        return false;
    }
    if (scene.expectedSize.isValid() && first.size() != scene.expectedSize) {
        std::cerr << "[FAIL] " << scene.name << ": expected "
                  << scene.expectedSize.width() << "x" << scene.expectedSize.height()
                  << ", got " << first.width << "x" << first.height << "\n";
        return false;
    }
    if (second.isNull() || first.size() != second.size() || !samePixels(first, second)) {
        std::cerr << "[FAIL] " << scene.name
                  << ": two fresh renders differ; refusing to use this scene\n";
        return false;
    }
    return true;
}

bool checkDeterministicRerender() {
    bool ok = true;
    for (const auto& scene : scenes()) {
        RgbaImage first, second;
        if (!renderTwice(scene, first, second)) {
            ok = false;
            continue;
        }
        std::cout << "[PASS] deterministic_rerender " << scene.name << " ("
                  << first.width << "x" << first.height << ")\n";
    }
    return ok;
}

bool regenerate(const fs::path& goldenDir) {
    // Prove every scene repeatable before touching any checked-in reference.
    std::vector<RgbaImage> images;
    images.reserve(scenes().size());
    bool ok = true;
    for (const auto& scene : scenes()) {
        RgbaImage first, second;
        if (!renderTwice(scene, first, second)) {
            ok = false;
            continue;
        }
        images.push_back(std::move(first));
        std::cout << "[PASS] repeat_before_write " << scene.name << " ("
                  << images.back().width << "x" << images.back().height << ")\n";
    }
    if (!ok) {
        std::cerr << "[FAIL] references were not modified\n";
        return false;
    }

    std::error_code ec;
    fs::create_directories(goldenDir, ec);
    if (ec) {
        std::cerr << "[FAIL] cannot create golden directory: " << goldenDir << "\n";
        return false;
    }

    for (size_t i = 0; i < scenes().size(); ++i) {
        const Scene& scene = scenes()[i];
        const fs::path path = goldenDir / (std::string(scene.name) + ".png");
        const QImage output = imageForSave(images[i]);
        if (output.isNull() || !output.save(qtPath(path), "PNG")) {
            std::cerr << "[FAIL] cannot write " << path << "\n";
            return false;
        }
        RgbaImage readback;
        const RefStatus status = loadReference(path, scene.expectedSize, readback);
        if (status != RefStatus::Ok || !samePixels(images[i], readback) ||
            !hasContent(readback)) {
            std::cerr << "[FAIL] saved reference did not verify: " << path << "\n";
            return false;
        }
        std::cout << "[WROTE] " << path << " (" << images[i].width << "x"
                  << images[i].height << ", readback exact)\n";
    }
    return true;
}

bool checkGolden(const fs::path& goldenDir) {
    bool ok = true;
    for (const auto& scene : scenes()) {
        const RgbaImage actual = scene.render();
        const fs::path path = goldenDir / (std::string(scene.name) + ".png");
        if (actual.isNull() || !hasContent(actual)) {
            std::cerr << "[FAIL] " << scene.name
                      << ": renderer produced no usable image\n";
            ok = false;
            continue;
        }
        RgbaImage expected;
        const RefStatus status = loadReference(path, scene.expectedSize, expected);
        if (status == RefStatus::Missing) {
            std::cerr << "[FAIL] " << scene.name << ": missing reference " << path
                      << " (regenerate explicitly with --update-golden)\n";
            ok = false;
            continue;
        }
        if (status == RefStatus::Corrupt) {
            std::cerr << "[FAIL] " << scene.name << ": corrupt reference " << path << "\n";
            ok = false;
            continue;
        }
        if (status == RefStatus::WrongSize) {
            std::cerr << "[FAIL] " << scene.name << ": reference " << path
                      << " has wrong dimensions\n";
            ok = false;
            continue;
        }
        if (scene.expectedSize.isValid() && actual.size() != scene.expectedSize) {
            std::cerr << "[FAIL] " << scene.name << ": renderer size changed: expected "
                      << scene.expectedSize.width() << "x" << scene.expectedSize.height()
                      << ", got " << actual.width << "x" << actual.height << "\n";
            ok = false;
            continue;
        }
        const Diff diff = compareImages(expected, actual);
        if (diff.sizeMismatch) {
            std::cerr << "[FAIL] " << scene.name << ": normalized image size mismatch\n";
            ok = false;
            continue;
        }
        const bool pass = diff.percent() <= kMaxDeltaPercent;
        std::cout << (pass ? "[PASS] " : "[FAIL] ") << scene.name
                  << ": " << actual.width << "x" << actual.height
                  << " raw " << diff.rawDifferent << "/" << diff.total
                  << " (" << diff.rawPercent() << "%, max " << diff.rawMaxDelta << ")"
                  << ", normalized " << diff.countedDifferent << "/" << diff.total
                  << " (" << diff.percent() << "%, max " << diff.countedMaxDelta
                  << ")\n";
        if (!pass) {
            std::cerr << "       " << diff.countedDifferent << "/" << diff.total
                      << " pixels exceed tolerance; limit is " << kMaxDeltaPercent
                      << "%. Reference: " << path << "\n";
            ok = false;
        }
    }
    return ok;
}

void isolateEnvironment() {
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    qputenv("LC_ALL", QByteArrayLiteral("C"));
    qputenv("LANG", QByteArrayLiteral("C"));
    qputenv("TZ", QByteArrayLiteral("UTC"));
    std::setlocale(LC_ALL, "C");
    std::timespec ts{};
    std::timespec_get(&ts, TIME_UTC);
    (void)ts;
#ifdef Q_OS_UNIX
    tzset();
#endif
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
}

void printFontInfo() {
    std::cout << "Qt " << qVersion() << " | platform "
              << QGuiApplication::platformName().toStdString() << "\n";
    for (const char* family : {"DejaVu Sans", "DejaVu Sans Condensed", "DejaVu Sans Mono"}) {
        const QFontInfo info{QFont(QString::fromLatin1(family))};
        std::cout << "font " << family << " -> " << info.family().toStdString()
                  << " (" << info.pointSizeF() << "pt)\n";
    }
}

} // namespace

int main(int argc, char** argv) {
    isolateEnvironment();
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);

    Options options;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args[i];
        if (arg == QStringLiteral("--help") || arg == QStringLiteral("-h")) {
            Options parsed;
            parseOptions(args, parsed);
            return 0;
        }
    }
    const bool updateEnv = qEnvironmentVariableIntValue("NORAD_UPDATE_GOLDEN") != 0;
    const bool legacyUpdateEnv =
        qEnvironmentVariableIntValue("NORAD_GOLDEN_REGENERATE") != 0;
    options.update = updateEnv || legacyUpdateEnv;
    if (const char* envDir = std::getenv("NORAD_GOLDEN_DIR"); envDir && *envDir) {
        options.goldenDir = fs::path(envDir);
        options.haveGoldenDir = true;
    }
    if (!parseOptions(args, options)) return 2;
    // CLI --golden-dir wins over the environment; parseOptions records it.
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == QStringLiteral("--golden-dir") && i + 1 < args.size()) {
            options.goldenDir = fs::path(args[i + 1].toStdWString());
            options.haveGoldenDir = true;
            break;
        }
        if (args[i].startsWith(QStringLiteral("--golden-dir="))) {
            options.goldenDir = fs::path(
                args[i].mid(QStringLiteral("--golden-dir=").size()).toStdWString());
            options.haveGoldenDir = true;
            break;
        }
    }
    const fs::path goldenDir =
        options.haveGoldenDir ? options.goldenDir : defaultGoldenDir();

    printFontInfo();
    bool ok = validateMapResources(true);
    ok = checkReferenceFailureModes() && ok;
    if (options.selfTestOnly) return ok ? 0 : 1;

    std::cout << "golden directory: " << goldenDir << "\n";
    if (options.update) {
        ok = regenerate(goldenDir) && ok;
    } else {
        std::error_code ec;
        if (!fs::is_directory(goldenDir, ec)) {
            std::cerr << "[FAIL] golden directory does not exist: " << goldenDir
                      << " (run --update-golden to create references)\n";
            return 1;
        }
        ok = checkGolden(goldenDir) && ok;
    }
    ok = checkDeterministicRerender() && ok;
    std::cout << (ok ? "All golden checks passed." : "Golden checks FAILED.") << "\n";
    return ok ? 0 : 1;
}