// M2 Qt shell tests. Run under QT_QPA_PLATFORM=offscreen with an isolated
// temporary profile so the user's real config is never touched.
#include "qt/map_canvas.hpp"
#include "qt/overlay_widget.hpp"
#include "qt/map_window.hpp"
#include "qt/saver_window.hpp"
#include "qt/settings_dialog.hpp"
#include "qt/screensaver_widget.hpp"
#include "qt/screensaver_worker.hpp"
#include "qt/shell_controller.hpp"
#include "qt/qt_util.hpp"
#include "qt/qt_http_client.hpp"
#include "qt/qt_paths.hpp"
#include "platform/platform.hpp"
#include "instruments.hpp"
#include "map-search.hpp"
#include "json_util.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QLocale>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace hud;
using namespace hud::qt;

#define CHECK(test) do{if(!(test)){std::cerr<<"  CHECK failed at line "<<__LINE__<<": "<<#test<<std::endl;return false;}}while(false)

namespace {

std::filesystem::path tempRoot(const char* tag) {
    static unsigned counter = 0;
    const auto dir = std::filesystem::temp_directory_path() /
        (std::string("norad-qt-test-") + tag + "-" + std::to_string(processSeed()) +
         "-" + std::to_string(counter++));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

Rect screenWork() {
    auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    QScreen* screen = gui ? gui->primaryScreen() : nullptr;
    if (!screen) return {};
    const QRect area = screen->availableGeometry();
    Rect r;
    r.left = area.left();
    r.top = area.top();
    r.right = area.left() + area.width();
    r.bottom = area.top() + area.height();
    return r;
}

bool waitFor(const std::function<bool()>& predicate, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (predicate()) return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(20);
    }
    return predicate();
}

void pumpFor(int ms) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(5);
    }
}

bool samePanel(const Panel& a, const Panel& b) {
    return a.focus == b.focus && a.meter == b.meter && a.graph == b.graph &&
           a.side == b.side && a.auxiliary == b.auxiliary &&
           a.details.size() == b.details.size() && a.flip == b.flip &&
           a.bands == b.bands && a.launch == b.launch && a.music == b.music &&
           a.cooling == b.cooling && a.network == b.network &&
           a.timeBar == b.timeBar && a.innerLeft == b.innerLeft &&
           a.innerRight == b.innerRight && a.shift == b.shift &&
           a.compact == b.compact && a.widePlot == b.widePlot &&
           std::equal(a.details.begin(), a.details.end(), b.details.begin(),
                      [](const Panel::Detail& x, const Panel::Detail& y) {
                          return x.title == y.title && x.value == y.value &&
                                 x.unit == y.unit && x.instant == y.instant &&
                                 x.withDate == y.withDate;
                      });
}

bool sameLayout(const Layout& a, const Layout& b) {
    if (!samePanel(a, b)) return false;
    if (a.queue != b.queue || a.preview != b.preview ||
        a.previewUntil != b.previewUntil || a.held != b.held ||
        a.manuallyPlaced != b.manuallyPlaced) return false;
    if (a.grid.cell != b.grid.cell || a.grid.columns != b.grid.columns ||
        a.grid.rows != b.grid.rows || a.grid.corner != b.grid.corner ||
        a.grid.usedRows != b.grid.usedRows || a.grid.usedBars != b.grid.usedBars ||
        a.grid.lowerOnly != b.grid.lowerOnly ||
        a.grid.dashboardHeight != b.grid.dashboardHeight ||
        a.grid.stacks.strips != b.grid.stacks.strips ||
        a.grid.stacks.before != b.grid.stacks.before) return false;
    if (a.panels.size() != b.panels.size() || a.strips.size() != b.strips.size())
        return false;
    for (size_t i = 0; i < a.panels.size(); ++i)
        if (!samePanel(a.panels[i], b.panels[i])) return false;
    for (size_t i = 0; i < a.strips.size(); ++i)
        if (!samePanel(a.strips[i], b.strips[i])) return false;
    return a.sources == b.sources && a.companions == b.companions &&
           a.order == b.order && a.stripOrder == b.stripOrder &&
           a.reversed == b.reversed && a.cycleSlot == b.cycleSlot &&
           a.preferGraph == b.preferGraph && a.overflow == b.overflow &&
           a.overflowStep == b.overflowStep && a.rotationSeed == b.rotationSeed &&
           a.nextBar == b.nextBar && a.intervalSeconds == b.intervalSeconds &&
           a.lastMove == b.lastMove;
    // stripAt/stackAt/sideAt/quietUntil/moveAt/focusAt/graphAt/meterAt are
    // cadence deadlines, not persistent arrangement. closeSaver() deliberately
    // settles them; testSaverCloseRestoresPlacementAndNormalState checks that
    // they restart in the future after the saver closes.
}

bool imageOpaqueAndVaried(const QImage& image) {
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) return false;
    const QRgb first = image.pixel(0, 0);
    bool varied = false;
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(row[x]) != 255) return false;
            if (row[x] != first) varied = true;
        }
    }
    return varied;
}

bool imageHasContent(const QImage& image) {
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) return false;
    const QImage rgb = image.format() == QImage::Format_RGB32
        ? image
        : image.convertToFormat(QImage::Format_RGB32);
    const QRgb first = rgb.pixel(0, 0);
    bool nonBlack = false;
    bool varied = false;
    for (int y = 0; y < rgb.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
        for (int x = 0; x < rgb.width(); ++x) {
            if (row[x] != first) varied = true;
            if ((row[x] & 0x00ffffffu) != 0) nonBlack = true;
        }
    }
    return nonBlack && varied;
}

bool sameImageBytes(const QImage& a, const QImage& b) {
    if (a.size() != b.size() || a.format() != b.format()) return false;
    for (int y = 0; y < a.height(); ++y) {
        if (std::memcmp(a.constScanLine(y), b.constScanLine(y),
                        std::size_t(a.width()) * sizeof(QRgb)) != 0)
            return false;
    }
    return true;
}

int differingPixels(const QImage& a, const QImage& b) {
    if (a.size() != b.size()) return -1;
    int count = 0;
    for (int y = 0; y < a.height(); ++y) {
        const auto* ar = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const auto* br = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int x = 0; x < a.width(); ++x)
            if (ar[x] != br[x]) ++count;
    }
    return count;
}

QImage scaledBaseline(const QImage& source, const QSize& size) {
    QImage out(size, QImage::Format_RGB32);
    out.fill(Qt::black);
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(QRect(QPoint(0, 0), size), source);
    return out;
}

bool saverImageHasContent(const SaverImage& image) {
    if (image.width <= 0 || image.height <= 0 ||
        image.pixels.size() < std::size_t(image.width) * std::size_t(image.height))
        return false;
    const uint32_t first = image.pixels[0] & 0x00ffffffu;
    bool nonBlack = false;
    bool varied = false;
    for (std::size_t i = 0; i < std::size_t(image.width) * std::size_t(image.height); ++i) {
        const uint32_t rgb = image.pixels[i] & 0x00ffffffu;
        if (rgb != 0) nonBlack = true;
        if (rgb != first) varied = true;
    }
    return nonBlack && varied;
}

int threadObjectCount(const ShellController& controller) {
    return controller.findChildren<QThread*>().size();
}

bool sameDisplayOptions(const DisplayOptions& a, const DisplayOptions& b) {
    return a.skin == b.skin && a.color == b.color &&
           a.brightness == b.brightness && a.scale == b.scale &&
           a.switchSeconds == b.switchSeconds && a.shuffle == b.shuffle &&
           a.animate == b.animate && a.fullMap == b.fullMap &&
           a.monitor == b.monitor && a.mapHighlights == b.mapHighlights;
}

bool samePersistentConfig(const Config& a, const Config& b) {
    if (!sameDisplayOptions(a, b) || !sameDisplayOptions(a.screenSaver, b.screenSaver))
        return false;
    if (a.mask != b.mask || a.enabled != b.enabled || a.locks != b.locks)
        return false;
    if (a.graph != b.graph || a.meter != b.meter || a.launches != b.launches ||
        a.nowPlaying != b.nowPlaying || a.publicIp != b.publicIp)
        return false;
    if (a.language != b.language || a.mode != b.mode ||
        a.tones != b.tones || a.priority != b.priority ||
        a.useUtc != b.useUtc || a.alertsOnly != b.alertsOnly ||
        a.radioModes != b.radioModes || a.radioBands != b.radioBands)
        return false;
    if (a.corner != b.corner || a.margin != b.margin ||
        a.columns != b.columns || a.rows != b.rows ||
        a.fahrenheit != b.fahrenheit || a.windowed != b.windowed ||
        a.windowMaximized != b.windowMaximized ||
        a.windowWidth != b.windowWidth || a.windowHeight != b.windowHeight ||
        a.windowDensity != b.windowDensity ||
        a.topography != b.topography || a.waterways != b.waterways ||
        a.windowMinutes != b.windowMinutes ||
        a.windowDisplay != b.windowDisplay ||
        a.windowLeft != b.windowLeft || a.windowTop != b.windowTop ||
        a.windowGroups != b.windowGroups)
        return false;
    if (a.spaceXOnly != b.spaceXOnly ||
        a.hideEmptyLaunches != b.hideEmptyLaunches ||
        a.launchRadius != b.launchRadius ||
        a.hideStarlink != b.hideStarlink || a.hideNorad != b.hideNorad ||
        a.aircraftMap != b.aircraftMap ||
        a.governmentAircraftOnly != b.governmentAircraftOnly ||
        a.satelliteMap != b.satelliteMap || a.marineMap != b.marineMap ||
        a.hideStationary != b.hideStationary)
        return false;
    return a.place.name == b.place.name && a.place.region == b.place.region &&
           std::abs(a.place.lat - b.place.lat) < 1e-9 &&
           std::abs(a.place.lon - b.place.lon) < 1e-9;
}

QAction* findMenuAction(QMenu* menu, const QString& text) {
    if (!menu) return nullptr;
    for (QAction* action : menu->actions()) {
        if (action->text() == text) return action;
    }
    return nullptr;
}

bool hasButtonText(const QWidget* window, const QString& text) {
    for (QPushButton* button : window->findChildren<QPushButton*>()) {
        if (button->text() == text) return true;
    }
    return false;
}

Config offlineSaverConfig() {
    Config config;
    config.windowed = false;
    config.scale = 100;
    config.columns = 1;
    config.rows = 1;
    config.animate = false;
    config.fullMap = false;
    config.setAllReadings(false);
    config.setReading(Cpu, true);
    config.setReading(Ram, true);
    config.setReading(Clock, true);
    return config;
}

Model fixedSaverModel(const Config& config, int width, int height, Tick utc) {
    Model model;
    model.viewUtc = utc;
    model.sample[Cpu].title = L"CPU LOAD";
    model.sample[Cpu].digits = L"23";
    model.sample[Cpu].unit = L"%";
    model.sample[Cpu].percent = 23;
    model.sample[Cpu].value = 23;
    model.sample[Ram].title = L"MEMORY";
    model.sample[Ram].digits = L"4.2";
    model.sample[Ram].unit = L"GB";
    model.sample[Ram].percent = 55;
    model.sample[Ram].value = 55;
    model.layout.grid = SaverFrame::gridFor(width, height);
    model.arrange(config);
    model.layout.grid.pack(model, config);
    return model;
}

Model fullMapSaverModel(const Config& config, Tick utc) {
    Model model;
    model.viewUtc = utc;
    model.air.select(config.place);
    model.air.feed.ok = true;
    model.air.stamp = utc;
    model.air.feed.planes.push_back(Flight{L"FLY", 18, 90, 90, 2100, 130, 0});
    auto& plane = model.air.feed.planes.back();
    plane.address = 0x123456;
    plane.age = 0;
    model.layout.grid = SaverFrame::gridFor(640, 480);
    model.arrange(config);
    model.layout.grid.pack(model, config);
    return model;
}

struct WorkerFixture {
    QThread thread;
    SaverWorker* worker = nullptr;
    std::shared_ptr<std::atomic<int>> ready =
        std::make_shared<std::atomic<int>>(0);
    bool joined = false;

    WorkerFixture() {
        worker = new SaverWorker;
        worker->moveToThread(&thread);
        QObject::connect(worker, &SaverWorker::frameReady, QCoreApplication::instance(),
                         [count = ready] {
                             count->fetch_add(1, std::memory_order_relaxed);
                         }, Qt::QueuedConnection);
        thread.start();
    }

    ~WorkerFixture() {
        if (worker) stop();
    }

    int readyCount() const {
        return ready->load(std::memory_order_relaxed);
    }

    bool waitReadyCount(int count, int timeoutMs) {
        return waitFor([&] {
            return ready->load(std::memory_order_relaxed) >= count;
        }, timeoutMs);
    }

    bool stop() {
        if (!worker) return joined;
        worker->cancel();
        thread.quit();
        joined = thread.wait(10000);
        if (joined) {
            delete worker;
            worker = nullptr;
        }
        return joined;
    }
};

bool testOverlayPlacementAndConfigRoundTrip() {
    const auto root = tempRoot("config");
    const auto profilePath = root / "nested" / "deeper" / "norad-at-home.json";
    const auto profileWide = profilePath.wstring();

    Config seed;
    seed.windowed = false;
    seed.corner = 3;
    seed.margin = 15;
    seed.scale = 100;
    seed.columns = 1;
    seed.rows = 1;
    seed.selectMode(SystemMode);
    CHECK(saveConfig(profileWide, seed));

    Config loaded;
    CHECK(loadConfig(profileWide, loaded));
    CHECK(!loaded.windowed && loaded.corner == 3 && loaded.margin == 15);
    CHECK(loaded.mode == SystemMode);

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profileWide), true));
    CHECK(controller.configPath() == QString::fromStdWString(profileWide));
    CHECK(controller.config().windowed == false);
    CHECK(controller.config().corner == 3);
    CHECK(controller.config().margin == 15);
    CHECK(controller.config().mode == SystemMode);

    controller.start(false, false, false, false, false);
    CHECK(!controller.mapOpen());
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());
    CHECK(controller.overlay() != nullptr);
    CHECK(controller.overlay()->testAttribute(Qt::WA_TranslucentBackground));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::Tool));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::FramelessWindowHint));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::WindowStaysOnBottomHint));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::WindowTransparentForInput));

    const Rect work = screenWork();
    CHECK(work.right > work.left && work.bottom > work.top);
    const auto verifyAnchor = [&]() -> bool {
        const int width = controller.overlay()->width();
        const int height = controller.overlay()->height();
        CHECK(width > 0 && height > 0);
        const int margin = controller.config().margin;
        const Rect dest = anchor(work, width, height, controller.config().corner, margin);
        CHECK(controller.overlay()->x() == dest.left);
        CHECK(controller.overlay()->y() == dest.top);
        return true;
    };
    CHECK(verifyAnchor());
    // Bottom-right: the panel touches the configured margin from the bottom-right.
    CHECK(controller.overlay()->x() + controller.overlay()->width() == work.right - 15);
    CHECK(controller.overlay()->y() + controller.overlay()->height() == work.bottom - 15);

    // Corner change repositions immediately and schedules a debounced save.
    controller.setCorner(0);
    CHECK(controller.config().corner == 0);
    CHECK(controller.overlay()->x() == work.left + 15);
    CHECK(controller.overlay()->y() == work.top + 15);
    CHECK(verifyAnchor());

    // Menu actions reflect config state.
    CHECK(controller.trayMenu() != nullptr);
    auto* menu = controller.trayMenu();
    auto findAction = [menu](const QString& text) -> QAction* {
        for (QAction* action : menu->actions()) {
            if (action->text() == text) return action;
        }
        return nullptr;
    };
    CHECK(findAction(QStringLiteral("Map window")) != nullptr);
    CHECK(findAction(QStringLiteral("&Settings…")) != nullptr);
    CHECK(findAction(QStringLiteral("Operating mode")) != nullptr);
    CHECK(findAction(QStringLiteral("&Corner")) != nullptr);
    CHECK(findAction(QStringLiteral("&Hold layout")) != nullptr);
    CHECK(findAction(QStringLiteral("&Next reading")) != nullptr);
    CHECK(findAction(QStringLiteral("H&ide HUD")) != nullptr);
    CHECK(findAction(QStringLiteral("&About && credits")) != nullptr);
    CHECK(findAction(QStringLiteral("&Quit")) != nullptr);
    CHECK(findAction(QStringLiteral("&Corner"))->isVisible());

    // Mode/hold/next/hide-show handlers.
    controller.setMode(int(NetworkMode));
    CHECK(controller.config().mode == NetworkMode);
    CHECK(controller.model().layout.held == false);
    controller.holdOrResume();
    CHECK(controller.model().layout.held == true);
    CHECK(findAction(QStringLiteral("&Resume shuffle")) != nullptr);
    controller.holdOrResume();
    CHECK(controller.model().layout.held == false);
    controller.nextReading();
    controller.hideHud();
    CHECK(controller.hidden());
    CHECK(!controller.overlayVisible());
    CHECK(findAction(QStringLiteral("S&how HUD")) != nullptr);
    controller.showHud();
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());
    CHECK(findAction(QStringLiteral("H&ide HUD")) != nullptr);

    // Save now (normally debounced 400 ms) and verify the new profile.
    controller.saveNow();
    Config saved;
    CHECK(loadConfig(profileWide, saved));
    CHECK(!saved.windowed && saved.corner == 0 && saved.mode == NetworkMode);

    // Map placeholder <-> widget mode transitions mirror the legacy window.
    controller.openMap();
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow() && controller.mapWindow()->isVisible());
    CHECK(!controller.overlayVisible());
    // Windowed mode hides widget-only tray entries.
    CHECK(!findAction(QStringLiteral("&Corner"))->isVisible());
    controller.toggleWidgetMode(); // not windowed: closes temporary map, restores HUD
    CHECK(!controller.mapOpen());
    CHECK(controller.overlayVisible());

    controller.config().windowed = true;
    controller.change();
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow()->isVisible());
    controller.toggleWidgetMode(); // windowed: switches to widget HUD
    CHECK(!controller.config().windowed);
    CHECK(!controller.mapOpen());
    CHECK(controller.overlayVisible());
    controller.saveNow();
    Config widgetMode;
    CHECK(loadConfig(profileWide, widgetMode));
    CHECK(!widgetMode.windowed);

    // IPC commands behave like the tray/default-open actions.
    controller.handleCommand(QStringLiteral("map"));
    CHECK(controller.mapOpen());
    controller.handleCommand(QStringLiteral("settings"));
    CHECK(controller.settingsWindow() && controller.settingsWindow()->isVisible());
    controller.closeMap();
    CHECK(!controller.mapOpen());
    controller.shutdown();

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testLegacyProfileRoundTripThroughQtController() {
    const auto fixture = std::filesystem::path(NORAD_TEST_FIXTURE_DIR) / "legacy-profile.json";
    const auto root = tempRoot("m5a-legacy");
    const auto profile = root / "norad-at-home.json";
    const auto legacy = root / "EvangelionHUD.json";
    std::error_code ec;
    CHECK(std::filesystem::is_regular_file(fixture));
    CHECK(std::filesystem::copy_file(fixture, legacy,
                                     std::filesystem::copy_options::overwrite_existing, ec) &&
          !ec);

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    CHECK(std::filesystem::is_regular_file(profile));

    const Config loaded = controller.config();
    CHECK(loaded.skin == Skin::Evangelion);
    CHECK(loaded.color == 728109);
    CHECK(loaded.brightness == 83);
    CHECK(loaded.scale == 110 && loaded.switchSeconds == 45);
    CHECK(loaded.monitor == L"display-main");
    CHECK(!loaded.shuffle && loaded.animate && loaded.fullMap && loaded.mapHighlights == 12);
    CHECK(loaded.screenSaver.skin == Skin::Quasar);
    CHECK(loaded.screenSaver.color == 1193046);
    CHECK(loaded.screenSaver.brightness == 64 && loaded.screenSaver.scale == 175);
    CHECK(loaded.screenSaver.switchSeconds == 120);
    CHECK(loaded.screenSaver.monitor == L"display-wall");
    CHECK(loaded.screenSaver.shuffle && !loaded.screenSaver.animate &&
          !loaded.screenSaver.fullMap && loaded.screenSaver.mapHighlights == 5);
    CHECK(loaded.language == Language::German);
    CHECK(loaded.mask == (((1u << Count) - 1u) ^ bit(Battery)));
    CHECK(!loaded.on(Battery) && loaded.on(Cpu) && loaded.on(Weather) && loaded.on(Adapter));
    CHECK(loaded.mode == TrafficMode);
    CHECK(loaded.tones && !loaded.priority && loaded.useUtc && loaded.alertsOnly);
    CHECK(loaded.radioModes == 5 && loaded.radioBands == 2);
    CHECK(loaded.corner == 2 && loaded.margin == 35 &&
          loaded.columns == 3 && loaded.rows == 2);
    CHECK(!loaded.windowed && loaded.windowMaximized);
    CHECK(loaded.windowDensity == 128 && loaded.windowMinutes == 720);
    CHECK(loaded.windowDisplay == L"DP-2");
    CHECK(loaded.windowLeft == -320 && loaded.windowTop == 48);
    CHECK(loaded.windowWidth == 1600 && loaded.windowHeight == 900);
    const unsigned expectedGroups = (1u << TrafficMode) | (1u << EnvironmentMode) |
                                    (1u << TimeMode) | (1u << InfrastructureMode);
    CHECK(loaded.windowGroups == expectedGroups);
    CHECK(!loaded.graph && loaded.meter && loaded.launches && !loaded.nowPlaying);
    CHECK(loaded.publicIp);
    CHECK(loaded.spaceXOnly && !loaded.hideEmptyLaunches && loaded.launchRadius == 750);
    CHECK(!loaded.fahrenheit);
    CHECK(!loaded.topography && loaded.waterways);
    CHECK(!loaded.hideStarlink && loaded.hideNorad);
    CHECK(loaded.aircraftMap && loaded.governmentAircraftOnly && loaded.satelliteMap);
    CHECK(!loaded.marineMap && loaded.hideStationary);
    CHECK(loaded.place.name == L"Reykjavik" && loaded.place.region == L", IS");
    CHECK(std::abs(loaded.place.lat - 64.1466) < 1e-9);
    CHECK(std::abs(loaded.place.lon + 21.9426) < 1e-9);
    // Old channel keys and lock aliases must land on the canonical readings.
    CHECK(loaded.on(Zulu) && loaded.on(Road) && loaded.on(Rail) && loaded.on(RoadCameras));
    CHECK(loaded.on(Moon) && !loaded.on(Repeater));
    CHECK(loaded.locks[Cpu] && loaded.locks[Weather] &&
          loaded.locks[Road] && loaded.locks[Rail] && loaded.locks[Moon]);
    CHECK(!loaded.locks[Ram]);
    const Config view = loaded.saverView();
    CHECK(view.skin == Skin::Quasar && view.brightness == 64 &&
          view.scale == 175 && view.monitor == L"display-wall");
    CHECK(view.place.name == loaded.place.name && view.mask == loaded.mask &&
          view.enabled == loaded.enabled);

    controller.requestSave();
    controller.saveNow();
    Config saved;
    CHECK(loadConfig(profile.wstring(), saved));
    CHECK(samePersistentConfig(loaded, saved));

    json::Json savedJson;
    CHECK(json::loadObject(profile.wstring(), savedJson));
    CHECK(savedJson.is<picojson::object>());
    const auto& obj = savedJson.get<picojson::object>();
    for (const char* key : {
             "skin", "primaryBGR", "useSkinPrimary", "brightness", "scale",
             "switchSeconds", "monitor", "shuffle", "animate", "fullMap",
             "mapHighlights", "screenSaver", "language", "readings", "readingCount",
             "corner", "margin", "columns", "rows", "windowed", "windowMaximized",
             "windowDensity", "windowMinutes", "windowDisplay", "windowLeft",
             "windowTop", "windowGroups", "windowWidth", "windowHeight", "nowPlaying",
             "launches", "spaceXOnly", "hideEmptyLaunches", "launchRadius", "graph",
             "meter", "fahrenheit", "publicIp", "name", "latitude", "longitude",
             "region", "hideStarlink", "hideNorad", "aircraftMap",
             "governmentAircraftOnly", "satelliteMap", "marineMap", "hideStationary",
             "alertsOnly", "topography", "waterways", "eventPriority",
             "instrumentTones", "useUtc", "operationMode", "radioModes", "radioBands",
             "instruments", "lockedReadings", "explicitReadings"}) {
        CHECK(obj.count(key) == 1);
    }
    const auto& saverObj = obj.at("screenSaver").get<picojson::object>();
    for (const char* key : {
             "skin", "primaryBGR", "useSkinPrimary", "brightness", "scale",
             "switchSeconds", "monitor", "shuffle", "animate", "fullMap",
             "mapHighlights"}) {
        CHECK(saverObj.count(key) == 1);
    }
    const auto& instruments = obj.at("instruments").get<picojson::object>();
    for (const auto& spec : channels)
        CHECK(instruments.count(json::utf8(spec.name)) == 1);
    CHECK(instruments.count("24-hour clock") == 1 && instruments.count("UTC clock") == 0);
    CHECK(instruments.count("Trains") == 1 && instruments.count("Passenger trains") == 0);
    CHECK(instruments.count("Highway incidents") == 1 && instruments.count("Highway traffic") == 0);
    CHECK(instruments.count("Traffic cams") == 1 && instruments.count("Road cameras") == 0);
    const auto& locks = obj.at("lockedReadings").get<picojson::object>();
    CHECK(locks.count("CPU load") == 1 && locks.count("Weather") == 1);
    CHECK(locks.count("Highway incidents") == 1 && locks.count("Trains") == 1);
    CHECK(locks.count("Moon") == 1 && locks.count("Highway traffic") == 0);

    ShellController restarted;
    CHECK(restarted.initialize(QString::fromStdWString(profile.wstring()), true));
    CHECK(samePersistentConfig(loaded, restarted.config()));
    restarted.shutdown();
    controller.shutdown();

    std::filesystem::remove_all(root, ec);
    return true;
}

bool testSettingsLiveApplyAndPersistenceContract() {
    const auto root = tempRoot("m5a-live");
    const auto profile = root / "profile.json";
    Config seed;
    seed.windowed = false;
    seed.corner = 0;
    seed.margin = 10;
    seed.scale = 100;
    seed.columns = 2;
    seed.rows = 2;
    seed.animate = false;
    seed.fullMap = false;
    seed.language = Language::English;
    seed.setAllReadings(false);
    seed.setReading(Cpu, true);
    seed.setReading(Clock, true);
    CHECK(saveConfig(profile.wstring(), seed));

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    controller.start(false, false, false, false, false);
    CHECK(!controller.mapOpen());
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());

    const Rect work = screenWork();
    CHECK(work.right > work.left && work.bottom > work.top);
    auto overlayAtConfiguredAnchor = [&]() -> bool {
        const int width = controller.overlay()->width();
        const int height = controller.overlay()->height();
        if (width <= 0 || height <= 0) return false;
        const Rect dest = anchor(work, width, height, controller.config().corner,
                                 controller.config().margin);
        return controller.overlay()->x() == dest.left &&
               controller.overlay()->y() == dest.top;
    };
    CHECK(overlayAtConfiguredAnchor());

    // change() schedules the same debounced save as the legacy settings dialog.
    controller.config().corner = 1;
    controller.change();
    CHECK(controller.config().corner == 1);
    CHECK(overlayAtConfiguredAnchor());
    Config onDisk;
    CHECK(loadConfig(profile.wstring(), onDisk) && onDisk.corner == seed.corner);
    CHECK(waitFor([&] {
        Config current;
        return loadConfig(profile.wstring(), current) && current.corner == 1;
    }, 2000));

    // Readings page: mode, toggles, locks, priority, sound and units.
    controller.setMode(int(SpaceMode));
    CHECK(controller.config().mode == SpaceMode);
    auto& cfg = controller.config();
    cfg.setAllReadings(false);
    cfg.setReading(Cpu, true);
    cfg.setReading(Clock, true);
    cfg.setReading(Moon, true);
    CHECK(cfg.toggleLock(Cpu, 4, 2));
    cfg.priority = false;
    cfg.tones = true;
    cfg.useUtc = true;
    cfg.alertsOnly = true;
    cfg.fahrenheit = false;
    cfg.radioModes = 6;
    cfg.radioBands = 3;
    cfg.place = {L"Oslo", 59.9139, 10.7522, L", NO"};
    controller.change();
    CHECK(controller.config().locks[Cpu]);
    CHECK(!controller.config().priority && controller.config().tones);
    CHECK(controller.config().useUtc && controller.config().alertsOnly);
    CHECK(!controller.config().fahrenheit);
    CHECK(controller.config().radioModes == 6 && controller.config().radioBands == 3);
    CHECK(controller.config().place.name == L"Oslo");

    // Widget page: display, placement, grid and layer-independent fields.
    cfg.skin = Skin::Polar;
    cfg.color = cfg.skinPrimary();
    cfg.brightness = 71;
    cfg.scale = 110;
    cfg.switchSeconds = 45;
    cfg.shuffle = true;
    cfg.animate = true;
    cfg.fullMap = true;
    cfg.mapHighlights = 9;
    cfg.monitor = L"display-main";
    cfg.corner = 2;
    cfg.margin = 25;
    cfg.columns = 2;
    cfg.rows = 2;
    cfg.windowDensity = 96;
    cfg.windowMinutes = 360;
    cfg.topography = false;
    cfg.waterways = false;
    cfg.windowDisplay = L"DP-2";
    cfg.windowLeft = -120;
    cfg.windowTop = 44;
    cfg.windowWidth = 1280;
    cfg.windowHeight = 720;
    cfg.windowMaximized = true;
    cfg.windowGroups = (1u << TrafficMode) | (1u << EnvironmentMode);
    controller.change();
    CHECK(controller.config().skin == Skin::Polar);
    CHECK(controller.config().brightness == 71 && controller.config().scale == 110);
    CHECK(controller.config().switchSeconds == 45 && controller.config().shuffle);
    CHECK(controller.config().fullMap && controller.config().mapHighlights == 9);
    CHECK(controller.config().monitor == L"display-main");
    CHECK(controller.config().corner == 2 && controller.config().margin == 25);
    CHECK(controller.config().columns == 2 && controller.config().rows == 2);
    CHECK(controller.config().windowDensity == 96 && controller.config().windowMinutes == 360);
    CHECK(!controller.config().topography && !controller.config().waterways);
    CHECK(controller.config().windowWidth == 1280 &&
          controller.config().windowHeight == 720);
    CHECK(overlayAtConfiguredAnchor());

    // Screen Saver page edits stay isolated from the desktop widget config.
    const Config desktopBefore = controller.config();
    cfg.screenSaver.skin = Skin::Default;
    cfg.screenSaver.color = cfg.screenSaver.skinPrimary();
    cfg.screenSaver.brightness = 55;
    cfg.screenSaver.scale = 100;
    cfg.screenSaver.switchSeconds = 60;
    cfg.screenSaver.monitor = L"display-wall";
    cfg.screenSaver.shuffle = true;
    cfg.screenSaver.animate = false;
    cfg.screenSaver.fullMap = true;
    cfg.screenSaver.mapHighlights = 4;
    controller.change();
    CHECK(sameDisplayOptions(static_cast<const DisplayOptions&>(controller.config()),
                             static_cast<const DisplayOptions&>(desktopBefore)));
    const Config saverView = controller.config().saverView();
    CHECK(saverView.skin == Skin::Default && saverView.brightness == 55 &&
          saverView.scale == 100 && saverView.switchSeconds == 60 &&
          saverView.monitor == L"display-wall" && saverView.shuffle &&
          !saverView.animate && saverView.fullMap && saverView.mapHighlights == 4);
    CHECK(saverView.place.name == controller.config().place.name);
    CHECK(saverView.mask == controller.config().mask &&
          saverView.enabled == controller.config().enabled);

    // Widget <-> map-window transition keeps the same change() contract.
    cfg.windowed = true;
    controller.change();
    CHECK(controller.config().windowed);
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow() && controller.mapWindow()->isVisible());
    CHECK(!controller.overlayVisible());
    controller.openSettings();
    CHECK(controller.settingsWindow() && controller.settingsWindow()->isVisible());

    // Language switch retranslates tray and all visible windows in place.
    cfg.language = Language::Japanese;
    controller.change();
    const Config& jp = controller.config();
    CHECK(jp.language == Language::Japanese);
    auto* menu = controller.trayMenu();
    const QString mapText = translated(jp, L"Map window");
    CHECK(mapText != QStringLiteral("Map window"));
    CHECK(findMenuAction(menu, mapText) != nullptr);
    CHECK(findMenuAction(menu, QStringLiteral("Map window")) == nullptr);
    CHECK(findMenuAction(menu, translated(jp, L"&Settings…")) != nullptr);
    CHECK(findMenuAction(menu, translated(jp, L"Screensaver")) != nullptr);
    CHECK(findMenuAction(menu, translated(jp, L"&Hold layout")) != nullptr);
    CHECK(findMenuAction(menu, translated(jp, L"&Next reading")) != nullptr);
    CHECK(findMenuAction(menu, translated(jp, L"H&ide HUD")) != nullptr);
    CHECK(findMenuAction(menu, translated(jp, L"&About && credits")) != nullptr);
    CHECK(findMenuAction(menu, translated(jp, L"&Quit")) != nullptr);
    QAction* modeMenuAction = findMenuAction(menu, translated(jp, L"Operating mode"));
    CHECK(modeMenuAction && modeMenuAction->menu());
    if (modeMenuAction && modeMenuAction->menu()) {
        for (int i = 0; i < ModeCount; ++i)
            CHECK(findMenuAction(modeMenuAction->menu(), translated(jp, modes[i])) != nullptr);
    }
    QAction* cornerMenuAction = findMenuAction(menu, translated(jp, L"&Corner"));
    CHECK(cornerMenuAction && cornerMenuAction->menu());
    if (cornerMenuAction && cornerMenuAction->menu()) {
        for (int i = 0; i < 4; ++i)
            CHECK(findMenuAction(cornerMenuAction->menu(), translated(jp, corners[i])) != nullptr);
    }
    CHECK(controller.tray() != nullptr);
    CHECK(controller.tray()->toolTip() ==
          translated(jp, L"NORAD@home  ·  Right-click for Settings"));
    CHECK(controller.mapWindow()->windowTitle().contains(mapText));
    CHECK(hasButtonText(controller.mapWindow(), translated(jp, L"Widget mode")));
    CHECK(hasButtonText(controller.mapWindow(), translated(jp, L"&Settings…")));
    CHECK(hasButtonText(controller.mapWindow(), translated(jp, L"Close window")));
    CHECK(controller.settingsWindow()->windowTitle().contains(
        translated(jp, L"Settings")));
    CHECK(hasButtonText(controller.settingsWindow(), translated(jp, L"S&how HUD")));
    CHECK(hasButtonText(controller.settingsWindow(), translated(jp, L"Map window")));
    CHECK(hasButtonText(controller.settingsWindow(), translated(jp, L"Close window")));
    CHECK(controller.saverWindow()->windowTitle() ==
          translated(jp, L"Screensaver"));

    cfg.windowed = false;
    controller.change();
    CHECK(!controller.config().windowed);
    CHECK(!controller.mapOpen());
    CHECK(controller.overlayVisible());

    // Screen saver display edits apply live through saverView() without
    // changing the normal desktop display options.
    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    CHECK(waitFor([&] { return controller.saverWidget()->hasFrame(); }, 10000));
    controller.config().screenSaver.brightness = 42;
    controller.change();
    CHECK(controller.config().brightness == 71);
    CHECK(controller.config().saverView().brightness == 42);
    controller.closeSaver();
    CHECK(!controller.saverOpen());
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());

    // Final debounced save persists every edited category across restart.
    CHECK(waitFor([&] {
        Config current;
        return loadConfig(profile.wstring(), current) &&
               current.language == Language::Japanese &&
               current.screenSaver.brightness == 42 &&
               current.locks[Cpu] && current.skin == Skin::Polar;
    }, 2000));
    controller.saveNow();
    Config persisted;
    CHECK(loadConfig(profile.wstring(), persisted));
    const Config beforeRestart = controller.config();
    CHECK(samePersistentConfig(beforeRestart, persisted));
    controller.shutdown();

    ShellController restarted;
    CHECK(restarted.initialize(QString::fromStdWString(profile.wstring()), true));
    CHECK(samePersistentConfig(beforeRestart, restarted.config()));
    CHECK(restarted.config().language == Language::Japanese);
    CHECK(restarted.config().screenSaver.brightness == 42);
    CHECK(restarted.config().locks[Cpu]);
    restarted.shutdown();

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testMapCanvasPersistentRenderAndConfig() {
    const auto root = tempRoot("map-canvas");
    const auto profile = root / "map.json";
    Config seed;
    seed.windowed = true;
    seed.place = Place{L"Tokyo", 35.6895, 139.6917, L", JP"};
    seed.setAllReadings(false);
    seed.setReading(Aircraft, true);
    seed.setReading(Marine, true);
    seed.setReading(Weather, true);
    CHECK(saveConfig(profile.wstring(), seed));

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    controller.start(false, false, false, false, false);
    CHECK(controller.mapOpen());
    MapWindow* map = controller.mapWindow();
    CHECK(map != nullptr);
    MapCanvas* canvas = map->mapCanvas();
    CHECK(canvas != nullptr);

    CHECK(waitFor([&] { return canvas->hasFrame(); }, 10000));
    const QImage first = canvas->frameImage();
    CHECK(!first.isNull());
    CHECK(first.format() == QImage::Format_RGB32);
    CHECK(first.size() == canvas->size());
    bool opaque = true;
    bool hasGeography = false;
    for (int y = 0; y < first.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(first.constScanLine(y));
        for (int x = 0; x < first.width(); ++x) {
            opaque = opaque && qAlpha(row[x]) == 255;
            hasGeography = hasGeography || row[x] != qRgb(0x18, 0x18, 0x18);
        }
    }
    CHECK(opaque);
    CHECK(hasGeography);

    const FullMapView& view = canvas->view();
    CHECK(view.windowed);
    CHECK(view.config.fullMap);
    CHECK(view.config.browsingMap);
    CHECK(view.config.on(Aircraft));
    CHECK(view.config.on(Marine));
    CHECK(!view.config.on(Weather));
    CHECK(view.config.windowRadius == ManualMap::homeRadius);
    CHECK(view.config.windowAspect > 0);
    CHECK(view.manual.startingCity.name == L"Tokyo");
    CHECK(canvas->picks().plot.right > canvas->picks().plot.left);

    // The canvas/view must survive model refreshes instead of being rebuilt.
    FullMapView* persistent = &canvas->view();
    controller.updateModel(false, false);
    CHECK(controller.mapWindow() == map);
    CHECK(map->mapCanvas() == canvas);
    CHECK(&canvas->view() == persistent);
    CHECK(canvas->hasFrame());

    canvas->resize(800, 600);
    CHECK(waitFor([&] {
        return canvas->hasFrame() && canvas->frameImage().size() == QSize(800, 600);
    }, 5000));

    // Config changes refresh the map-selected home/config, not the HUD config.
    controller.config().place = Place{L"Testville", 40.0, -75.0, L", US"};
    controller.change();
    CHECK(waitFor([&] { return canvas->view().config.place.name == L"Testville"; }, 5000));
    CHECK(canvas->view().config.fullMap);
    CHECK(canvas->view().config.browsingMap);
    CHECK(!canvas->view().config.on(Weather));
    CHECK(controller.config().place.name == L"Testville");

    controller.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}


bool testMapWindowShellControlsAndSidebarContract() {
    Config cfg;
    cfg.language = Language::English;
    cfg.windowGroups = (1u << TrafficMode) | (1u << EnvironmentMode) |
                       (1u << SpaceMode);
    cfg.setAllReadings(false);
    cfg.setReading(Aircraft, true);
    cfg.setReading(LaunchBar, true);
    cfg.topography = false;
    cfg.waterways = true;
    cfg.windowDensity = 64;
    cfg.windowMinutes = 180;
    cfg.mode = TrafficMode;
    cfg.alertsOnly = false;
    cfg.priority = true;
    cfg.tones = false;

    int changed = 0;
    int saved = 0;
    int closed = 0;
    int widgetMode = 0;
    int settings = 0;
    int saver = 0;
    int quit = 0;
    int recenter = 0;
    Metric focusRequestedMetric = EndMetric;
    bool focusRequestedToggle = false;
    int setModeValue = -1;
    MapKey selectedKey;
    selectedKey.type = Aircraft;

    MapWindow::Callbacks callbacks;
    callbacks.changed = [&] { ++changed; };
    callbacks.saveWindow = [&] { ++saved; };
    callbacks.close = [&] { ++closed; };
    callbacks.widgetMode = [&] { ++widgetMode; };
    callbacks.openSettings = [&] { ++settings; };
    callbacks.openSaver = [&] { ++saver; };
    callbacks.quit = [&] { ++quit; };
    callbacks.recenter = [&] { ++recenter; };
    callbacks.select = [&](const MapKey& key) { selectedKey = key; };
    callbacks.focusRequested = [&](Metric metric, bool toggle) {
        focusRequestedMetric = metric;
        focusRequestedToggle = toggle;
    };
    callbacks.setMode = [&](int index) { setModeValue = index; };

    MapWindow map(cfg, callbacks);
    CHECK(map.windowTitle().contains(translated(cfg, L"Map window")));
    auto* content = map.findChild<QWidget*>(QStringLiteral("mapSidebarContent"));
    CHECK(content != nullptr && content->layout() != nullptr);
    auto sidebarRows = [&]() {
        QList<QWidget*> rows;
        for (int i = 0; i < content->layout()->count(); ++i) {
            if (QLayoutItem* item = content->layout()->itemAt(i)) {
                if (QWidget* widget = item->widget()) rows.append(widget);
            }
        }
        return rows;
    };
    auto groupHeaders = [&]() {
        QList<QToolButton*> headers;
        for (QWidget* row : sidebarRows()) {
            if (row->objectName() == QStringLiteral("mapGroupHeader")) {
                if (auto* button = qobject_cast<QToolButton*>(row))
                    headers.append(button);
            }
        }
        return headers;
    };
    auto readingSwitch = [&](Metric id) -> QCheckBox* {
        for (QCheckBox* check : map.findChildren<QCheckBox*>(
                 QStringLiteral("mapReadingSwitch"))) {
            if (check->property("metric").toInt() == int(id)) return check;
        }
        return nullptr;
    };
    auto readingButton = [&](Metric id) -> QPushButton* {
        for (QPushButton* button : map.findChildren<QPushButton*>(
                 QStringLiteral("mapReadingButton"))) {
            if (button->property("metric").toInt() == int(id)) return button;
        }
        return nullptr;
    };
    auto rowReadingMetric = [](QWidget* row) -> int {
        if (!row) return -1;
        for (QPushButton* button : row->findChildren<QPushButton*>(
                 QStringLiteral("mapReadingButton"))) {
            return button->property("metric").toInt();
        }
        return -1;
    };

    // Sidebar group membership/order mirrors legacy MapWindow::layout().
    const Mode expectedGroups[] = {
        TrafficMode, EnvironmentMode, SpaceMode, RadioMode,
        NetworkMode, InfrastructureMode, NewsMode
    };
    auto headers = groupHeaders();
    CHECK(headers.size() == int(std::size(expectedGroups)));
    for (int i = 0; i < headers.size(); ++i) {
        CHECK(headers[i]->property("mode").toInt() == int(expectedGroups[i]));
        const bool expanded = (cfg.windowGroups & (1u << int(expectedGroups[i]))) != 0;
        CHECK(headers[i]->text().startsWith(expanded ? QStringLiteral("▾")
                                                       : QStringLiteral("▸")));
        CHECK(headers[i]->text().contains(
            translated(cfg, modes[int(expectedGroups[i])])));
    }
    const auto initialRows = sidebarRows();
    int trafficHeader = -1, envHeader = -1, spaceHeader = -1;
    for (int i = 0; i < initialRows.size(); ++i) {
        if (initialRows[i]->objectName() != QStringLiteral("mapGroupHeader")) continue;
        const int mode = initialRows[i]->property("mode").toInt();
        if (mode == int(TrafficMode)) trafficHeader = i;
        if (mode == int(EnvironmentMode)) envHeader = i;
        if (mode == int(SpaceMode)) spaceHeader = i;
    }
    CHECK(trafficHeader >= 0 && envHeader > trafficHeader && spaceHeader > envHeader);

    // Environment layers precede reading rows.
    CHECK(initialRows[envHeader + 1]->findChild<QCheckBox*>(
              QStringLiteral("mapTopographySwitch")) != nullptr);
    CHECK(initialRows[envHeader + 2]->findChild<QCheckBox*>(
              QStringLiteral("mapWaterwaysSwitch")) != nullptr);
    CHECK(rowReadingMetric(initialRows[envHeader + 3]) >= 0);

    // Traffic reading rows contain Road followed by Roads then RoadCameras.
    QList<int> trafficReadings;
    for (int i = trafficHeader + 1; i < envHeader; ++i) {
        const int metric = rowReadingMetric(initialRows[i]);
        if (metric >= 0) trafficReadings.append(metric);
    }
    const int roadIndex = trafficReadings.indexOf(int(Road));
    CHECK(roadIndex >= 0);
    CHECK(roadIndex + 2 < trafficReadings.size());
    CHECK(trafficReadings[roadIndex + 1] == int(Roads));
    CHECK(trafficReadings[roadIndex + 2] == int(RoadCameras));
    CHECK(readingButton(Roads) != nullptr && readingButton(RoadCameras) != nullptr);

    // Space owns the launch bar row.
    QList<int> spaceReadings;
    int networkHeader = -1;
    for (int i = 0; i < initialRows.size(); ++i) {
        if (initialRows[i]->objectName() == QStringLiteral("mapGroupHeader") &&
            initialRows[i]->property("mode").toInt() == int(NetworkMode))
            networkHeader = i;
    }
    CHECK(networkHeader > spaceHeader);
    for (int i = spaceHeader + 1; i < networkHeader; ++i) {
        const int metric = rowReadingMetric(initialRows[i]);
        if (metric >= 0) spaceReadings.append(metric);
    }
    CHECK(spaceReadings.contains(int(LaunchBar)));

    // Collapsed Radio has no child rows until its header is expanded.
    int radioHeader = -1;
    for (int i = 0; i < initialRows.size(); ++i) {
        if (initialRows[i]->objectName() == QStringLiteral("mapGroupHeader") &&
            initialRows[i]->property("mode").toInt() == int(RadioMode))
            radioHeader = i;
    }
    CHECK(radioHeader > spaceHeader);
    int radioRows = 0;
    for (int i = radioHeader + 1; i < networkHeader; ++i)
        if (rowReadingMetric(initialRows[i]) >= 0) ++radioRows;
    CHECK(radioRows == 0);
    const int readingButtonsBefore = map.findChildren<QPushButton*>(
        QStringLiteral("mapReadingButton")).size();
    {
        QToolButton* radio = nullptr;
        for (QToolButton* header : groupHeaders()) {
            if (header->property("mode").toInt() == int(RadioMode)) radio = header;
        }
        CHECK(radio != nullptr);
        const int saveBefore = saved;
        radio->click();
        CHECK((cfg.windowGroups & (1u << int(RadioMode))) != 0);
        CHECK(saved == saveBefore + 1);
    }
    CHECK(map.findChildren<QPushButton*>(
              QStringLiteral("mapReadingButton")).size() > readingButtonsBefore);
    CHECK(!groupHeaders().isEmpty());
    {
        QToolButton* radio = nullptr;
        for (QToolButton* header : groupHeaders()) {
            if (header->property("mode").toInt() == int(RadioMode)) radio = header;
        }
        CHECK(radio != nullptr && radio->text().startsWith(QStringLiteral("▾")));
        radio->click();
        CHECK((cfg.windowGroups & (1u << int(RadioMode))) == 0);
    }
    CHECK(map.findChildren<QPushButton*>(
              QStringLiteral("mapReadingButton")).size() == readingButtonsBefore);

    // Environment switches are synced in place and edit Config directly.
    auto* topo = map.findChild<QCheckBox*>(QStringLiteral("mapTopographySwitch"));
    auto* water = map.findChild<QCheckBox*>(QStringLiteral("mapWaterwaysSwitch"));
    CHECK(topo && !topo->isChecked() && water && water->isChecked());
    int before = changed;
    topo->setChecked(true);
    CHECK(cfg.topography && changed == before + 1);
    water->setChecked(false);
    CHECK(!cfg.waterways && changed == before + 2);
    MapViewState view;
    view.center = cfg.place;
    view.radius = ManualMap::homeRadius;
    view.focus = Count;
    view.panned = false;
    map.syncMap(view);
    map.retranslate();
    CHECK(map.findChild<QCheckBox*>(QStringLiteral("mapTopographySwitch")) == topo);
    CHECK(map.findChild<QCheckBox*>(QStringLiteral("mapWaterwaysSwitch")) == water);
    CHECK(topo->isChecked() && !water->isChecked());

    // Reading switches and focus buttons report through callbacks.
    auto* aircraftSwitch = readingSwitch(Aircraft);
    auto* aircraftButton = readingButton(Aircraft);
    CHECK(aircraftSwitch && aircraftSwitch->isChecked());
    CHECK(aircraftButton != nullptr);
    before = changed;
    aircraftSwitch->setChecked(false);
    CHECK(!cfg.readingOn(Aircraft) && changed == before + 1);
    aircraftSwitch->setChecked(true);
    CHECK(cfg.readingOn(Aircraft) && changed == before + 2);
    focusRequestedMetric = EndMetric;
    focusRequestedToggle = false;
    aircraftButton->click();
    CHECK(focusRequestedMetric == Aircraft && focusRequestedToggle);

    view.focus = Aircraft;
    map.syncMap(view);
    auto* focusLabel = map.findChild<QLabel*>(QStringLiteral("mapFocusLabel"));
    CHECK(focusLabel && focusLabel->text() ==
          translated(cfg, readingName(Aircraft)));
    auto* placeLabel = map.findChild<QLabel*>(QStringLiteral("mapPlaceLabel"));
    auto* rangeLabel = map.findChild<QLabel*>(QStringLiteral("mapRangeLabel"));
    auto* homeButton = map.findChild<QPushButton*>(QStringLiteral("mapHomeButton"));
    CHECK(placeLabel && rangeLabel && homeButton);
    CHECK(placeLabel->text() == toQString(cfg.place.name));
    CHECK(!rangeLabel->text().isEmpty());
    CHECK(!homeButton->isEnabled());
    bool homeHit = false;
    QObject::connect(homeButton, &QPushButton::clicked, [&] { homeHit = true; });
    view.panned = true;
    view.radius = 8.5;
    view.center = Place{L"Elsewhere", 1.0, 2.0, L""};
    map.syncMap(view);
    CHECK(placeLabel->text() == QStringLiteral("Elsewhere"));
    CHECK(rangeLabel->text().contains(QStringLiteral("8.5")));
    CHECK(homeButton->isEnabled());
    before = recenter;
    homeButton->click();
    CHECK(homeHit && recenter == before + 1);

    // Density and age controls map through log density and report presets.
    auto* densitySlider = map.findChild<QSlider*>(QStringLiteral("mapDensitySlider"));
    auto* densityValue = map.findChild<QLabel*>(QStringLiteral("mapDensityValue"));
    auto* ageSlider = map.findChild<QSlider*>(QStringLiteral("mapAgeSlider"));
    auto* ageValue = map.findChild<QLabel*>(QStringLiteral("mapAgeValue"));
    CHECK(densitySlider && densityValue && ageSlider && ageValue);
    CHECK(ageSlider->maximum() == int(std::size(reportMinutes)) - 1);
    before = changed;
    densitySlider->setValue(0);
    CHECK(cfg.windowDensity == 10 && changed == before + 1);
    CHECK(densityValue->text() == QStringLiteral("10"));
    densitySlider->setValue(1000);
    CHECK(cfg.windowDensity == maxDensity && changed == before + 2);
    CHECK(densityValue->text() == QString::number(maxDensity));
    map.setDensity(96);
    CHECK(cfg.windowDensity == 96 && changed == before + 3);
    CHECK(densityValue->text() == QStringLiteral("96"));
    CHECK(densitySlider->value() > 0 && densitySlider->value() < 1000);
    map.setDensity(96);
    CHECK(changed == before + 3);
    CHECK(densitySlider->value() == densitySlider->value());

    before = changed;
    ageSlider->setValue(0);
    CHECK(cfg.windowMinutes == reportMinutes[0] && changed == before + 1);
    CHECK(ageValue->text() == QStringLiteral("5 min"));
    int hourIndex = 0;
    for (int i = 0; i < int(std::size(reportMinutes)); ++i)
        if (reportMinutes[i] == 60) hourIndex = i;
    ageSlider->setValue(hourIndex);
    CHECK(cfg.windowMinutes == 60 && changed == before + 2);
    CHECK(ageValue->text() == QStringLiteral("1 h"));
    map.setAgeMinutes(250);
    CHECK(cfg.windowMinutes == 180 && changed == before + 3);
    CHECK(ageValue->text() == QStringLiteral("3 h"));
    map.setAgeMinutes(180);
    CHECK(changed == before + 3);

    // File menu contains the legacy five commands and no About entry.
    QMenu* fileMenu = map.fileMenu();
    QMenu* modeMenu = map.modeMenu();
    CHECK(fileMenu && modeMenu);
    const auto fileActions = fileMenu->actions();
    CHECK(fileActions.size() == 5);
    CHECK(fileActions[0]->text() == translated(cfg, L"&Settings…"));
    CHECK(fileActions[0]->shortcut() == QKeySequence(QStringLiteral("Ctrl+,")));
    CHECK(fileActions[1]->text() == translated(cfg, L"Widget mode"));
    CHECK(fileActions[2]->text() == translated(cfg, L"Screensaver"));
    CHECK(fileActions[3]->text() == translated(cfg, L"Close window"));
    CHECK(fileActions[3]->shortcut() == QKeySequence(QStringLiteral("Ctrl+W")));
    CHECK(fileActions[4]->text() == translated(cfg, L"&Quit"));
    CHECK(fileActions[4]->shortcut() == QKeySequence(QStringLiteral("Ctrl+Q")));
    CHECK(findMenuAction(fileMenu, translated(cfg, L"&About && credits")) == nullptr);
    before = settings;
    fileActions[0]->trigger();
    CHECK(settings == before + 1);
    before = widgetMode;
    fileActions[1]->trigger();
    CHECK(widgetMode == before + 1);
    before = saver;
    fileActions[2]->trigger();
    CHECK(saver == before + 1);
    before = closed;
    fileActions[3]->trigger();
    CHECK(closed == before + 1);
    before = quit;
    fileActions[4]->trigger();
    CHECK(quit == before + 1);

    // Footer buttons call the same shell callbacks.
    auto* widgetButton = map.findChild<QPushButton*>(QStringLiteral("mapWidgetButton"));
    auto* saverButton = map.findChild<QPushButton*>(QStringLiteral("mapSaverButton"));
    auto* settingsButton = map.findChild<QPushButton*>(QStringLiteral("mapSettingsButton"));
    auto* closeButton = map.findChild<QPushButton*>(QStringLiteral("mapCloseButton"));
    CHECK(widgetButton && saverButton && settingsButton && closeButton);
    before = widgetMode;
    widgetButton->click();
    CHECK(widgetMode == before + 1);
    before = saver;
    saverButton->click();
    CHECK(saver == before + 1);
    before = settings;
    settingsButton->click();
    CHECK(settings == before + 1);
    before = closed;
    closeButton->click();
    CHECK(closed == before + 1);

    // Mode menu quick actions, all-toggle text and preset availability.
    const auto modeActionsList = modeMenu->actions();
    CHECK(modeActionsList.size() == 5 + ModeCount);
    CHECK(!modeActionsList[0]->isSeparator() && modeActionsList[0]->isCheckable());
    CHECK(modeActionsList[4]->isSeparator());
    CHECK(!modeActionsList[0]->isChecked());
    CHECK(modeActionsList[1]->isChecked());
    CHECK(!modeActionsList[2]->isChecked());
    before = changed;
    modeActionsList[0]->trigger();
    CHECK(cfg.alertsOnly && changed == before + 1);
    modeActionsList[1]->trigger();
    CHECK(!cfg.priority && changed == before + 2);
    modeActionsList[2]->trigger();
    CHECK(cfg.tones && changed == before + 3);
    CHECK(modeActionsList[3]->text() == translated(cfg, L"Clear all"));
    focusRequestedMetric = EndMetric;
    focusRequestedToggle = false;
    before = changed;
    modeActionsList[3]->trigger();
    CHECK(!cfg.anyReading() && !cfg.topography && !cfg.waterways);
    CHECK(focusRequestedMetric == Count && focusRequestedToggle);
    CHECK(changed == before + 1);
    map.retranslate();
    CHECK(modeMenu->actions()[3]->text() == translated(cfg, L"Turn all on"));
    modeActionsList[3]->trigger();
    CHECK(cfg.anyReading() && cfg.topography && cfg.waterways);
    CHECK(focusRequestedMetric == Count && focusRequestedToggle);
    map.retranslate();
    CHECK(modeMenu->actions()[3]->text() == translated(cfg, L"Clear all"));
    const bool availability[] = {
        true, false, false, true, true, true,
        true, true, false, true, true
    };
    static_assert(std::size(availability) == ModeCount, "mode visibility table");
    for (int i = 0; i < ModeCount; ++i) {
        QAction* action = modeActionsList[5 + i];
        CHECK(action->text() == translated(cfg, modes[i]));
        CHECK(action->isVisible() == availability[i]);
        CHECK(action->isChecked() == (i == int(cfg.mode)));
    }
    setModeValue = -1;
    modeActionsList[5 + int(NetworkMode)]->trigger();
    CHECK(setModeValue == int(NetworkMode));

    // Language retranslation rebuilds translated sidebar labels and menus.
    cfg.language = Language::Japanese;
    map.retranslate();
    CHECK(map.windowTitle().contains(translated(cfg, L"Map window")));
    CHECK(map.findChild<QPushButton*>(QStringLiteral("mapFileButton"))->text() ==
          translated(cfg, L"File"));
    CHECK(map.findChild<QPushButton*>(QStringLiteral("mapModeButton"))->text() ==
          translated(cfg, L"Mode"));
    CHECK(map.findChild<QLabel*>(QStringLiteral("mapDensityLabel"))->text() ==
          translated(cfg, L"Density"));
    CHECK(map.findChild<QLabel*>(QStringLiteral("mapAgeLabel"))->text() ==
          translated(cfg, L"Updated within"));
    CHECK(widgetButton->text() == translated(cfg, L"Widget mode"));
    CHECK(saverButton->text() == translated(cfg, L"Screensaver"));
    CHECK(settingsButton->text() == translated(cfg, L"&Settings…"));
    CHECK(closeButton->text() == translated(cfg, L"Close window"));
    const auto jpFile = fileMenu->actions();
    CHECK(jpFile[0]->text() == translated(cfg, L"&Settings…"));
    CHECK(jpFile[1]->text() == translated(cfg, L"Widget mode"));
    CHECK(jpFile[2]->text() == translated(cfg, L"Screensaver"));
    CHECK(jpFile[3]->text() == translated(cfg, L"Close window"));
    CHECK(jpFile[4]->text() == translated(cfg, L"&Quit"));
    const auto jpMode = modeMenu->actions();
    CHECK(jpMode[0]->text() == translated(cfg, L"Alerts only"));
    CHECK(jpMode[1]->text() == translated(cfg, L"Event priority"));
    CHECK(jpMode[2]->text() == translated(cfg, L"Sound effects"));
    for (int i = 0; i < ModeCount; ++i)
        CHECK(jpMode[5 + i]->text() == translated(cfg, modes[i]));
    CHECK(groupHeaders().size() == int(std::size(expectedGroups)));
    CHECK(groupHeaders()[0]->text().contains(
        translated(cfg, modes[int(TrafficMode)])));
    auto* jpAircraftButton = readingButton(Aircraft);
    CHECK(jpAircraftButton && jpAircraftButton->text() ==
          translated(cfg, readingName(Aircraft)));
    CHECK(focusLabel->text() == translated(cfg, readingName(Aircraft)));
    auto* jpTopo = map.findChild<QCheckBox*>(QStringLiteral("mapTopographySwitch"));
    auto* jpWater = map.findChild<QCheckBox*>(QStringLiteral("mapWaterwaysSwitch"));
    CHECK(jpTopo && jpTopo->text() == translated(cfg, L"Topography"));
    CHECK(jpWater && jpWater->text() == translated(cfg, L"Waterways"));

    // Right-clicking a group header toggles the whole group directly.
    QToolButton* trafficHeaderButton = nullptr;
    for (QToolButton* header : groupHeaders()) {
        if (header->property("mode").toInt() == int(TrafficMode))
            trafficHeaderButton = header;
    }
    CHECK(trafficHeaderButton != nullptr);
    focusRequestedMetric = EndMetric;
    before = changed;
    QContextMenuEvent context(QContextMenuEvent::Mouse, QPoint(5, 5),
                              trafficHeaderButton->mapToGlobal(QPoint(5, 5)));
    QCoreApplication::sendEvent(trafficHeaderButton, &context);
    CHECK(!cfg.readingOn(Aircraft) && !cfg.readingOn(Road));
    CHECK(!cfg.readingOn(Roads) && !cfg.readingOn(RoadCameras));
    CHECK(focusRequestedMetric == Count && !focusRequestedToggle);
    CHECK(changed == before + 1);
    QCoreApplication::sendEvent(trafficHeaderButton, &context);
    CHECK(cfg.readingOn(Aircraft) && cfg.readingOn(Road));
    CHECK(cfg.readingOn(Roads) && cfg.readingOn(RoadCameras));
    CHECK(changed == before + 2);

    // Environment group toggling also flips both map layers.
    cfg.topography = false;
    cfg.waterways = true;
    for (int i = 0; i < ReadingEnd; ++i)
        if (inMode(EnvironmentMode, Metric(i))) cfg.setReading(Metric(i), true);
    map.toggleGroup(EnvironmentMode);
    CHECK(!cfg.topography && !cfg.waterways);
    CHECK(!cfg.readingOn(Parks));
    map.toggleGroup(EnvironmentMode);
    CHECK(cfg.topography && cfg.waterways);
    CHECK(cfg.readingOn(Parks) && cfg.readingOn(Radiation));

    // Keyboard shortcuts route to the shell and do not double-trigger.
    auto sendKey = [&](int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QKeyEvent event(QEvent::KeyPress, key, mods);
        QCoreApplication::sendEvent(&map, &event);
        return event.isAccepted();
    };
    const bool sidebarBefore = map.sidebarVisible();
    CHECK(sendKey(Qt::Key_B, Qt::ControlModifier));
    CHECK(map.sidebarVisible() != sidebarBefore);
    sendKey(Qt::Key_B, Qt::ControlModifier);
    CHECK(map.sidebarVisible() == sidebarBefore);
    before = recenter;
    CHECK(sendKey(Qt::Key_Home, Qt::ControlModifier));
    CHECK(recenter == before + 1);
    selectedKey.type = Aircraft;
    CHECK(sendKey(Qt::Key_Escape));
    CHECK(selectedKey.type == Count);
    before = settings;
    CHECK(sendKey(Qt::Key_Comma, Qt::ControlModifier));
    CHECK(settings == before + 1);
    before = closed;
    CHECK(sendKey(Qt::Key_W, Qt::ControlModifier));
    CHECK(closed == before + 1);
    before = quit;
    CHECK(sendKey(Qt::Key_Q, Qt::ControlModifier));
    CHECK(quit == before + 1);
    before = recenter + settings + closed + quit;
    sendKey(Qt::Key_F, Qt::ControlModifier); // Search is M5E.
    CHECK(recenter + settings + closed + quit == before);
    map.show();
    QCoreApplication::processEvents();
    sendKey(Qt::Key_F10);
    QCoreApplication::processEvents();
    CHECK(fileMenu->isVisible());
    fileMenu->hide();
    map.hide();
    return true;
}

bool testMapShellNavigationSelectionAndPlacementContract() {
    const auto root = tempRoot("m5d-map");
    const auto profile = root / "map-shell.json";
    Config seed;
    seed.windowed = true;
    seed.place = Place{L"Testville", 40.0, -75.0, L", US"};
    seed.language = Language::English;
    seed.setAllReadings(false);
    seed.setReading(Aircraft, true);
    seed.setReading(Marine, false);
    seed.setReading(Parks, true);
    seed.setReading(Road, true);
    seed.setReading(Roads, true);
    seed.windowGroups = (1u << TrafficMode) | (1u << EnvironmentMode);
    seed.windowDensity = 128;
    seed.windowMinutes = 360;
    seed.windowDisplay = L"missing-display";
    seed.windowLeft = 20;
    seed.windowTop = 30;
    seed.windowWidth = 900;
    seed.windowHeight = 650;
    seed.windowMaximized = false;
    CHECK(saveConfig(profile.wstring(), seed));

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    controller.start(false, false, false, false, false);
    CHECK(controller.mapOpen());
    MapWindow* map = controller.mapWindow();
    CHECK(map != nullptr && map->isVisible());
    MapCanvas* canvas = map->mapCanvas();
    CHECK(canvas != nullptr);
    CHECK(map->placementApplied());

    // Missing saved display falls back to centering on the target monitor.
    QScreen* screen = QGuiApplication::primaryScreen();
    CHECK(screen != nullptr);
    const QRect work = screen->availableGeometry();
    const int expectedW = std::clamp(seed.windowWidth, std::min(810, work.width()),
                                     work.width());
    const int expectedH = std::clamp(seed.windowHeight, std::min(520, work.height()),
                                     work.height());
    const int expectedX = work.left() + (work.width() - expectedW) / 2;
    const int expectedY = work.top() + (work.height() - expectedH) / 2;
    CHECK(map->width() == expectedW && map->height() == expectedH);
    CHECK(map->x() == expectedX && map->y() == expectedY);
    CHECK(map->findChild<QLabel*>(QStringLiteral("mapPlaceLabel"))->text() ==
          QStringLiteral("Testville"));
    CHECK(map->findChild<QLabel*>(QStringLiteral("mapDensityValue"))->text() ==
          QStringLiteral("128"));
    CHECK(map->findChild<QLabel*>(QStringLiteral("mapAgeValue"))->text() ==
          QStringLiteral("6 h"));
    CHECK(waitFor([&] { return canvas->hasFrame(); }, 10000));
    CHECK(canvas->picks().plot.right > canvas->picks().plot.left);
    CHECK(canvas->picks().plot.bottom > canvas->picks().plot.top);
    CHECK(canvas->view().config.windowRadius == ManualMap::homeRadius);
    CHECK(canvas->view().config.place.name == seed.place.name);

    auto plotCenterWidget = [&]() {
        const RECT plot = canvas->picks().plot;
        const double cx = (plot.left + plot.right) * 0.5;
        const double cy = (plot.top + plot.bottom) * 0.5;
        const double sx = double(canvas->width()) / std::max(1, canvas->view().width);
        const double sy = double(canvas->height()) / std::max(1, canvas->view().height);
        return QPointF(cx * sx, cy * sy);
    };

    // Wheel over the plot zooms through the controller into mapSelection.
    const QPointF center = plotCenterWidget();
    QWheelEvent wheel(center, canvas->mapToGlobal(center.toPoint()), QPoint(),
                      QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(canvas, &wheel);
    CHECK(canvas->view().config.windowRadius < ManualMap::homeRadius);
    CHECK(canvas->view().config.windowRadius > 1.0);
    const double zoomedRadius = canvas->view().config.windowRadius;

    // Dragging pans the shared map origin and enables recenter.
    const QPointF dragStart = plotCenterWidget();
    QMouseEvent press(QEvent::MouseButtonPress, dragStart,
                      canvas->mapToGlobal(dragStart.toPoint()),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(canvas, &press);
    const QPointF dragEnd = dragStart + QPointF(24, 12);
    QMouseEvent move(QEvent::MouseMove, dragEnd,
                     canvas->mapToGlobal(dragEnd.toPoint()),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(canvas, &move);
    CHECK(canvas->view().config.mapPanned);
    CHECK(canvas->view().config.place.name != seed.place.name);
    auto* homeButton = map->findChild<QPushButton*>(QStringLiteral("mapHomeButton"));
    CHECK(homeButton && homeButton->isEnabled());
    CHECK(map->findChild<QLabel*>(QStringLiteral("mapPlaceLabel"))->text() ==
          toQString(canvas->view().config.place.name));
    CHECK(std::abs(canvas->view().config.windowRadius - zoomedRadius) < 1e-6);
    QMouseEvent release(QEvent::MouseButtonRelease, dragEnd,
                        canvas->mapToGlobal(dragEnd.toPoint()),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(canvas, &release);

    // Recenter returns to the configured home, radius and selection.
    homeButton->click();
    CHECK(canvas->view().config.place.name == seed.place.name);
    CHECK(canvas->view().config.windowRadius == ManualMap::homeRadius);
    CHECK(!canvas->view().config.mapPanned);
    CHECK(canvas->selection().type == Count);
    CHECK(!homeButton->isEnabled());

    // Selection invalidation mirrors legacy MapWindow::refresh().
    MapKey parksKey;
    parksKey.type = Parks;
    parksKey.name = L"Park";
    canvas->setSelection(parksKey);
    controller.config().alertsOnly = true;
    controller.change();
    CHECK(canvas->selection().type == Parks);
    MapKey aircraftKey;
    aircraftKey.type = Aircraft;
    aircraftKey.track = 4242;
    canvas->setSelection(aircraftKey);
    controller.change();
    CHECK(canvas->selection().type == Aircraft);
    controller.config().alertsOnly = false;
    controller.change();
    CHECK(canvas->selection().type == Count);

    canvas->setSelection(aircraftKey);
    controller.config().setReading(Aircraft, false);
    controller.change();
    CHECK(canvas->selection().type == Count);
    controller.config().setReading(Aircraft, true);
    controller.change();
    controller.config().setReading(Marine, true);

    // Focusing a reading clears selection; mismatched selected reading clears.
    QPushButton* airButton = nullptr;
    for (QPushButton* button : map->findChildren<QPushButton*>(
             QStringLiteral("mapReadingButton"))) {
        if (button->property("metric").toInt() == int(Aircraft)) airButton = button;
    }
    CHECK(airButton != nullptr);
    airButton->click();
    auto* focusLabel = map->findChild<QLabel*>(QStringLiteral("mapFocusLabel"));
    CHECK(focusLabel != nullptr);
    CHECK(focusLabel->text() == translated(controller.config(), readingName(Aircraft)));
    MapKey marineKey;
    marineKey.type = Marine;
    marineKey.track = 77;
    canvas->setSelection(marineKey);
    controller.change();
    CHECK(canvas->selection().type == Count);
    controller.config().setReading(Aircraft, false);
    controller.change();
    CHECK(focusLabel->text().isEmpty());

    // Home changes reset pan/radius and selection.
    QWheelEvent wheelAgain(plotCenterWidget(),
                           canvas->mapToGlobal(plotCenterWidget().toPoint()), QPoint(),
                           QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                           Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(canvas, &wheelAgain);
    CHECK(canvas->view().config.windowRadius < ManualMap::homeRadius);
    canvas->setSelection(parksKey);
    controller.config().place = Place{L"Oslo", 59.9139, 10.7522, L", NO"};
    controller.change();
    CHECK(canvas->view().config.place.name == L"Oslo");
    CHECK(canvas->view().config.windowRadius == ManualMap::homeRadius);
    CHECK(canvas->selection().type == Count);
    CHECK(map->findChild<QLabel*>(QStringLiteral("mapPlaceLabel"))->text() ==
          QStringLiteral("Oslo"));

    // Focusing an off reading turns it on through the shell.
    QPushButton* marineButton = nullptr;
    for (QPushButton* button : map->findChildren<QPushButton*>(
             QStringLiteral("mapReadingButton"))) {
        if (button->property("metric").toInt() == int(Marine)) marineButton = button;
    }
    CHECK(marineButton != nullptr);
    controller.config().setReading(Marine, false);
    controller.change();
    marineButton->click();
    CHECK(controller.config().readingOn(Marine));
    CHECK(focusLabel->text() == translated(controller.config(), readingName(Marine)));

    // Density and age edits refresh the map-selected config.
    auto* densitySlider = map->findChild<QSlider*>(QStringLiteral("mapDensitySlider"));
    auto* ageSlider = map->findChild<QSlider*>(QStringLiteral("mapAgeSlider"));
    CHECK(densitySlider && ageSlider);
    densitySlider->setValue(0);
    CHECK(controller.config().windowDensity == 10);
    CHECK(canvas->view().config.windowDensity == 10);
    ageSlider->setValue(0);
    CHECK(controller.config().windowMinutes == 5);
    CHECK(canvas->view().config.windowMinutes == 5);

    // Window geometry changes persist through rememberWindow().
    map->resize(850, 600);
    map->move(work.left() + 12, work.top() + 20);
    QCoreApplication::processEvents();
    CHECK(controller.config().windowWidth == 850);
    CHECK(controller.config().windowHeight == 600);
    CHECK(controller.config().windowLeft == 12);
    CHECK(controller.config().windowTop == 20);
    const QString screenName = screen->name();
    const QString expectedDisplay = screenName.isEmpty()
        ? QStringLiteral("display-1") : screenName;
    CHECK(controller.config().windowDisplay == toWString(expectedDisplay));

    // Maximize/minimize preserve the restored rectangle and maximized flag.
    map->showMaximized();
    QCoreApplication::processEvents();
    CHECK(controller.config().windowMaximized);
    CHECK(controller.config().windowWidth == 850);
    CHECK(controller.config().windowHeight == 600);
    map->showMinimized();
    QCoreApplication::processEvents();
    CHECK(controller.config().windowMaximized);
    CHECK(controller.config().windowWidth == 850);
    CHECK(controller.mapOpen());
    controller.closeMap();
    CHECK(!controller.mapOpen());
    CHECK(!map->isVisible());
    CHECK(controller.hidden());
    controller.openMap();
    CHECK(controller.mapOpen());
    CHECK(map->isVisible());
    CHECK(map->windowState().testFlag(Qt::WindowMaximized));

    // Restoring normal state persists the normal rectangle again.
    map->showNormal();
    QCoreApplication::processEvents();
    CHECK(!controller.config().windowMaximized);
    CHECK(controller.config().windowWidth == 850);
    CHECK(controller.config().windowHeight == 600);

    // Widget-mode transition closes the map and persists the profile.
    controller.toggleWidgetMode();
    CHECK(!controller.config().windowed);
    CHECK(!controller.mapOpen());
    CHECK(!map->isVisible());
    controller.saveNow();
    Config persisted;
    CHECK(loadConfig(profile.wstring(), persisted));
    CHECK(!persisted.windowed && !persisted.windowMaximized);
    CHECK(persisted.windowWidth == 850 && persisted.windowHeight == 600);

    controller.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testParentDirectoriesCreatedOnSave() {
    const auto root = tempRoot("mkdir");
    const auto path = root / "missing" / "parent" / "profile.json";
    Config c;
    c.corner = 2;
    c.windowed = false;
    // saveConfig itself must create missing XDG-style parent directories.
    CHECK(saveConfig(path.wstring(), c));
    Config loaded;
    CHECK(loadConfig(path.wstring(), loaded));
    CHECK(loaded.corner == 2);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testSingleInstanceIpcAndQuit() {
    const auto root = tempRoot("ipc");
    const auto profile = root / "profile.json";
    const auto home = root / "home";
    const auto runtime = root / "runtime";
    const auto xdg = root / "xdg";
    std::error_code ec;
    std::filesystem::create_directories(home, ec);
    std::filesystem::create_directories(runtime, ec);
    std::filesystem::create_directories(xdg, ec);

    Config seed;
    seed.windowed = false;
    seed.corner = 0;
    seed.margin = 20;
    CHECK(saveConfig(profile.wstring(), seed));

    QString exe = QStringLiteral(NORAD_QT_EXE_PATH);
    if (!QFile::exists(exe)) {
        // Cross-builds embed a build-host path; the executable sits beside the test.
        exe = QCoreApplication::applicationDirPath() +
              QStringLiteral("/norad-at-home-qt.exe");
    }
    CHECK(QFile::exists(exe));

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.insert(QStringLiteral("HOME"), QString::fromStdWString(home.wstring()));
    env.insert(QStringLiteral("XDG_RUNTIME_DIR"), QString::fromStdWString(runtime.wstring()));
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), QString::fromStdWString(xdg.wstring()));

    auto launch = [&](const QStringList& extra) -> QProcess* {
        auto* process = new QProcess();
        process->setProcessEnvironment(env);
        process->setProcessChannelMode(QProcess::MergedChannels);
        process->setStandardOutputFile(QProcess::nullDevice());
        process->setStandardErrorFile(QProcess::nullDevice());
        process->setProgram(exe);
        process->setArguments(QStringList{QStringLiteral("--config"),
                                          QString::fromStdWString(profile.wstring())} + extra);
        process->start();
        if (!process->waitForStarted(5000)) {
            delete process;
            return nullptr;
        }
        return process;
    };

    QProcess* first = launch({QStringLiteral("--startup")});
    CHECK(first != nullptr);
    // Wait for the IPC server socket to appear (Unix); on other platforms
    // allow the event loop time to acquire the lock and listen.
#ifndef Q_OS_WIN
    const QString seedText = QFileInfo(exe).canonicalFilePath() + QLatin1Char('\n') +
                             QDir::fromNativeSeparators(QString::fromStdWString(home.wstring()));
    const QByteArray key = QCryptographicHash::hash(seedText.toUtf8(), QCryptographicHash::Sha1)
                               .toHex().left(12);
    const QString socketPath = QDir::tempPath() + QStringLiteral("/norad-at-home-") +
                               QString::fromLatin1(key);
    CHECK(waitFor([&] { return QFile::exists(socketPath) && first->state() == QProcess::Running; }, 5000));
#else
    // QProcess::Running is immediate on Windows; give the first instance time
    // to acquire the single-instance lock and start its local server.
    pumpFor(1500);
#endif
    CHECK(first->state() == QProcess::Running);

    // A second launch sends --map to the first instance and exits 0.
    QProcess* second = launch({QStringLiteral("--map")});
    CHECK(second != nullptr && second->waitForFinished(5000));
    CHECK(second->exitStatus() == QProcess::NormalExit && second->exitCode() == 0);
    delete second;

    // --startup does not open Settings in the running instance.
    QProcess* third = launch({QStringLiteral("--startup")});
    CHECK(third != nullptr && third->waitForFinished(5000));
    CHECK(third->exitStatus() == QProcess::NormalExit && third->exitCode() == 0);
    delete third;

    // --quit asks the running instance to save and exit cleanly.
    QProcess* quitter = launch({QStringLiteral("--quit")});
    CHECK(quitter != nullptr && quitter->waitForFinished(10000));
    CHECK(quitter->exitStatus() == QProcess::NormalExit && quitter->exitCode() == 0);
    delete quitter;
    CHECK(first->waitForFinished(10000));
    CHECK(first->exitStatus() == QProcess::NormalExit && first->exitCode() == 0);
    delete first;

    // With no running instance, --quit is a no-op and exits 0.
    QProcess* idleQuit = launch({QStringLiteral("--quit")});
    CHECK(idleQuit != nullptr && idleQuit->waitForFinished(5000));
    CHECK(idleQuit->exitStatus() == QProcess::NormalExit && idleQuit->exitCode() == 0);
    delete idleQuit;

    std::filesystem::remove_all(root, ec);
    return true;
}

bool testQtPathsAndXdgLocations() {
    const auto root = tempRoot("paths");
    const auto config = root / "config";
    const auto data = root / "data";
    const auto cache = root / "cache";
    std::error_code ec;
    std::filesystem::create_directories(config, ec);
    std::filesystem::create_directories(data, ec);
    std::filesystem::create_directories(cache, ec);

    const QByteArray oldConfig = qgetenv("XDG_CONFIG_HOME");
    const QByteArray oldData = qgetenv("XDG_DATA_HOME");
    const QByteArray oldCache = qgetenv("XDG_CACHE_HOME");
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(QString::fromStdWString(config.wstring())));
    qputenv("XDG_DATA_HOME", QFile::encodeName(QString::fromStdWString(data.wstring())));
    qputenv("XDG_CACHE_HOME", QFile::encodeName(QString::fromStdWString(cache.wstring())));

    QApplication::setApplicationName(QStringLiteral("norad-at-home"));
    QApplication::setOrganizationName(QString());
    QtPaths qtPaths;
#ifdef Q_OS_WIN
    // Windows QStandardPaths uses AppData locations and intentionally ignores XDG.
    CHECK(toQString(qtPaths.configDir()) ==
          QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
    CHECK(toQString(qtPaths.dataDir()) ==
          QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    CHECK(toQString(qtPaths.cacheDir()) ==
          QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    CHECK(!qtPaths.configDir().empty());
    CHECK(!qtPaths.dataDir().empty());
    CHECK(!qtPaths.cacheDir().empty());
#else
    CHECK(toQString(qtPaths.configDir()) ==
          QString::fromStdWString(config.wstring()) + QStringLiteral("/norad-at-home"));
    CHECK(toQString(qtPaths.dataDir()) ==
          QString::fromStdWString(data.wstring()) + QStringLiteral("/norad-at-home"));
    CHECK(toQString(qtPaths.cacheDir()) ==
          QString::fromStdWString(cache.wstring()) + QStringLiteral("/norad-at-home"));
#endif
    setPaths(&qtPaths);
#ifdef Q_OS_WIN
    CHECK(settingsPath(true) == qtPaths.configDir() + L"\\norad-at-home.json");
#else
    CHECK(settingsPath(true) == qtPaths.configDir() + L"/norad-at-home.json");
#endif
    setPaths(nullptr);

    if (oldConfig.isEmpty()) qunsetenv("XDG_CONFIG_HOME");
    else qputenv("XDG_CONFIG_HOME", oldConfig);
    if (oldData.isEmpty()) qunsetenv("XDG_DATA_HOME");
    else qputenv("XDG_DATA_HOME", oldData);
    if (oldCache.isEmpty()) qunsetenv("XDG_CACHE_HOME");
    else qputenv("XDG_CACHE_HOME", oldCache);
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testQtHttpClientTransport() {
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.serverPort();
    QByteArray lastRequest;
    QByteArray postBody;
    std::function<QByteArray(const QByteArray&)> handler;

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        while (QTcpSocket* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket]() {
                QByteArray buffer = socket->property("noradBuf").toByteArray();
                buffer += socket->readAll();
                socket->setProperty("noradBuf", buffer);
                const int headerEnd = buffer.indexOf("\r\n\r\n");
                if (headerEnd < 0) return;
                const QByteArray head = buffer.left(headerEnd);
                int contentLength = 0;
                for (const QByteArray& line : head.split('\n')) {
                    const QByteArray trimmed = line.trimmed();
                    if (trimmed.toLower().startsWith("content-length:")) {
                        contentLength = trimmed.mid(15).trimmed().toInt();
                    }
                }
                if (buffer.size() < headerEnd + 4 + contentLength) return;
                if (buffer.contains("\r\n\r\n")) {
                    const int bodyStart = headerEnd + 4;
                    const QByteArray body = buffer.mid(bodyStart, contentLength);
                    if (!body.isEmpty()) postBody = body;
                }
                if (socket->property("noradHandled").toBool()) return;
                socket->setProperty("noradHandled", true);
                lastRequest = buffer;
                const QByteArray response = handler(buffer);
                if (response.isEmpty()) return; // deliberate timeout test
                socket->write(response);
                socket->flush();
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });

    const auto makeResponse = [](const QByteArray& status, const QByteArray& headers,
                                 const QByteArray& body) {
        return "HTTP/1.1 " + status + "\r\n" + headers + "Content-Length: " +
               QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    };
    const QString base = QStringLiteral("http://127.0.0.1:") + QString::number(port);
    QtHttpClient client;
    const auto hasHeader = [](const QByteArray& raw, const QByteArray& name,
                              const QByteArray& value) {
        return raw.toLower().contains(name.toLower() + ": " + value.toLower() + "\r\n");
    };

    // Plain GET, custom header, user agent.
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Type: text/plain; charset=utf-8\r\n", "hello");
    };
    HttpRequest request;
    request.url = toWString(base + QStringLiteral("/plain"));
    request.headers.push_back({L"X-Test", L"abc"});
    request.userAgent = L"norad-test/1.0";
    request.timeoutMs = 2000;
    HttpResponse response = client.fetch(request);
    CHECK(response.ok() && response.status == 200);
    CHECK(response.body == "hello");
    CHECK(response.contentType == L"text/plain; charset=utf-8");
    CHECK(lastRequest.startsWith("GET /plain HTTP/1.1\r\n"));
    CHECK(hasHeader(lastRequest, "X-Test", "abc"));
    CHECK(hasHeader(lastRequest, "User-Agent", "norad-test/1.0"));

    // Gzip response is transparently decoded by QNetworkAccessManager.
    const QByteArray rawJson = R"({"ok":true,"message":"hello gzip"})";
    const QByteArray gzipBody = QByteArray::fromBase64(
        "H4sIAAAAAAAC/6tWys9WsiopKk3VUcpNLS5OTE9VslLKSM3JyVdIr8osUKoFACKbew0iAAAA");
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Encoding: gzip\r\nContent-Type: application/json\r\n",
                            gzipBody);
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/gzip"));
    request.timeoutMs = 2000;
    response = client.fetch(request);
    CHECK(response.ok() && response.status == 200 && response.body == rawJson.toStdString());

    // Deflate response as well.
    const QByteArray deflateBody = QByteArray::fromBase64(
        "eJyrVsrPVrIqKSpN1VHKTS0uTkxPVbJSykjNyclXSK/KLFCqBQDL/QvS");
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Encoding: deflate\r\nContent-Type: application/json\r\n",
                            deflateBody);
    };
    request.url = toWString(base + QStringLiteral("/deflate"));
    response = client.fetch(request);
    CHECK(response.ok() && response.body == rawJson.toStdString());

    // Redirects are off by default and followed when requested.
    handler = [&](const QByteArray& raw) {
        if (raw.startsWith("GET /redirect ")) {
            return makeResponse("302 Found",
                                "Location: " + base.toLatin1() + "/final\r\n", {});
        }
        return makeResponse("200 OK", "Content-Type: text/plain\r\n", "final");
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/redirect"));
    request.timeoutMs = 2000;
    request.followRedirects = false;
    response = client.fetch(request);
    CHECK(response.status == 302 && response.error.empty());
    request.followRedirects = true;
    response = client.fetch(request);
    CHECK(response.ok() && response.status == 200 && response.body == "final");
    CHECK(lastRequest.startsWith("GET /final "));

    // Retry-After numeric and HTTP-date parsing.
    handler = [&](const QByteArray& raw) {
        if (raw.startsWith("GET /retry-date ")) {
            const QDateTime when = QDateTime::currentDateTimeUtc().addSecs(30);
            const QByteArray date = QLocale::c()
                .toString(when, QStringLiteral("ddd, dd MMM yyyy HH:mm:ss 'GMT'"))
                .toLatin1();
            return makeResponse("503 Service Unavailable", "Retry-After: " + date + "\r\n", {});
        }
        return makeResponse("429 Too Many Requests", "Retry-After: 7\r\n", {});
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/retry"));
    request.timeoutMs = 2000;
    response = client.fetch(request);
    CHECK(response.status == 429 && response.retryAfterSeconds == 7);
    request.url = toWString(base + QStringLiteral("/retry-date"));
    response = client.fetch(request);
    CHECK(response.status == 503 && response.retryAfterSeconds >= 25 &&
          response.retryAfterSeconds <= 35);

    // Body cap aborts oversized responses; exact limit succeeds.
    handler = [&](const QByteArray& raw) {
        const QByteArray body = raw.startsWith("GET /exact ") ? QByteArray(10, 'x')
                                                             : QByteArray(100, 'x');
        return makeResponse("200 OK", "Content-Type: application/octet-stream\r\n", body);
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/exact"));
    request.timeoutMs = 2000;
    request.maxBytes = 10;
    response = client.fetch(request);
    CHECK(response.ok() && response.body == std::string(10, 'x'));
    request.url = toWString(base + QStringLiteral("/large"));
    response = client.fetch(request);
    CHECK(!response.error.empty() && response.body.size() <= 10);

    // POST body and headers reach the server.
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Type: application/json\r\n", "posted");
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/graphql"));
    request.method = L"POST";
    request.body = R"({"query":"x"})";
    request.headers.push_back({L"Content-Type", L"application/json"});
    request.headers.push_back({L"Digitraffic-User", L"ZIPFX/NORAD-at-home"});
    request.timeoutMs = 2000;
    response = client.fetch(request);
    CHECK(response.ok() && response.body == "posted");
    CHECK(lastRequest.startsWith("POST /graphql HTTP/1.1\r\n"));
    CHECK(hasHeader(lastRequest, "Digitraffic-User", "ZIPFX/NORAD-at-home"));
    CHECK(postBody == QByteArray(R"({"query":"x"})"));

    // Timeout aborts a stalled response quickly.
    handler = [&](const QByteArray&) { return QByteArray(); };
    request = {};
    request.url = toWString(base + QStringLiteral("/slow"));
    request.timeoutMs = 250;
    QElapsedTimer elapsed;
    elapsed.start();
    response = client.fetch(request);
    CHECK(elapsed.elapsed() < 3000);
    CHECK(!response.error.empty() && response.status == 0);

    // Invalid URLs fail before touching the network.
    request = {};
    request.url = L"ftp://example.com/file";
    response = client.fetch(request);
    CHECK(!response.error.empty());

    server.close();
    std::error_code ec;
    (void)ec;
    return true;
}

class FakeWeatherClient final : public HttpClient {
public:
    int calls = 0;
    std::vector<HttpRequest> requests;
    HttpResponse fetch(const HttpRequest& request) override {
        ++calls;
        requests.push_back(request);
        HttpResponse response;
        response.status = 200;
        response.body = R"({"current":{"temperature_2m":18.5,"weather_code":2},
            "daily":{"time":["2026-12-28"],"temperature_2m_min":[9.2],
            "temperature_2m_max":[19.1],"precipitation_probability_max":[10],
            "weather_code":[2]}})";
        return response;
    }
};

bool testShellWeatherFetchAndCache() {
    const auto root = tempRoot("weather");
    const auto profile = root / "weather-profile.json";
    Config seed;
    // This exercises the HUD weather path, so keep the map window closed.
    seed.windowed = false;
    // Keep the fake client isolated to the weather request; the other feeds
    // share the process-wide HttpClient and are exercised by live tests.
    seed.setAllReadings(false);
    seed.setReading(Weather, true);
    seed.setReading(Weekly, true);
    seed.fahrenheit = false;
    seed.place = Place{L"Tokyo", 35.6895, 139.6917, L", JP"};
    CHECK(seed.wantsWeather());
    CHECK(saveConfig(profile.wstring(), seed));

    {
        FakeWeatherClient fake;
        setHttpClient(&fake);
        ShellController controller;
        CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
        controller.start(false, false, false, false, false);
        const bool updated = waitFor([&] {
            controller.updateModel(false, false);
            return controller.model().sample[Weather].digits == L"19";
        }, 3000);
        CHECK(updated);
        CHECK(controller.model().sample[Weather].unit == L"°C");
        CHECK(controller.model().sample.week.size() == 1);
        CHECK(fake.calls == 1);
        if (!fake.requests.empty()) {
            CHECK(fake.requests[0].url.rfind(
                      L"https://api.open-meteo.com/v1/forecast?latitude=35.6895&longitude=139.6917", 0) == 0);
            CHECK(fake.requests[0].maxBytes == 262144);
        }
        CHECK(std::filesystem::exists(root / "weather-profile.weather.json"));
        controller.shutdown();
        setHttpClient(nullptr);
    }
    {
        // A second run restores the cached forecast without issuing a request.
        FakeWeatherClient fake;
        setHttpClient(&fake);
        ShellController controller;
        CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
        controller.updateModel(false, false);
        CHECK(controller.model().sample[Weather].digits == L"19");
        CHECK(fake.calls == 0);
        controller.shutdown();
        setHttpClient(nullptr);
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testSaverSnapshotIsolation() {
    Model model;
    Config config;
    config.brightness = 67;
    auto jovian = std::make_shared<JovianView>();
    jovian->lat = 12.5;
    jovian->lon = -3.25;
    jovian->tracked = true;
    auto station = std::make_shared<StationView>();
    station->id = 25544;
    station->altitudeKm = 400.0;
    auto sky = std::make_shared<StarView>();
    sky->sunAltitude = 3.25;
    sky->stars.push_back({0.25f, -0.5f, 1.5f});
    model.instruments[Juno].jovian = jovian;
    model.instruments[Iss].station = station;
    model.instruments[StarChart].sky = sky;
    model.instruments[Cpu].headline = L"CPU LOAD";
    model.instruments[Satellites].station = nullptr;
    model.instruments[Planets].sky = nullptr;
    model.instruments[Moon].jovian = nullptr;

    const Tick utc = 1'700'000'000;
    SaverSnapshot snapshot(model, config, 320, 240, utc, true);
    const auto& detached = snapshot.model.instruments;
    CHECK(detached.at(Juno).jovian != nullptr);
    CHECK(detached.at(Juno).jovian.get() != jovian.get());
    CHECK(detached.at(Iss).station != nullptr);
    CHECK(detached.at(Iss).station.get() != station.get());
    CHECK(detached.at(StarChart).sky != nullptr);
    CHECK(detached.at(StarChart).sky.get() != sky.get());

    // Mutating or resetting the original shared state cannot affect the queued snapshot.
    jovian->lat = -99.0;
    jovian->tracked = false;
    station->altitudeKm = 1.0;
    station->id = 1;
    sky->sunAltitude = -50.0;
    sky->stars.clear();
    model.instruments[Juno].jovian.reset();
    model.instruments[Iss].station.reset();
    model.instruments[StarChart].sky.reset();

    CHECK(detached.at(Juno).jovian->lat == 12.5);
    CHECK(detached.at(Juno).jovian->lon == -3.25);
    CHECK(detached.at(Juno).jovian->tracked);
    CHECK(detached.at(Iss).station->id == 25544);
    CHECK(detached.at(Iss).station->altitudeKm == 400.0);
    CHECK(detached.at(StarChart).sky->sunAltitude == 3.25);
    CHECK(detached.at(StarChart).sky->stars.size() == 1);
    CHECK(detached.at(StarChart).sky->stars.front().mag == 1.5f);

    // Null and absent pointers stay safe.
    CHECK(detached.at(Satellites).station == nullptr);
    CHECK(detached.at(Planets).sky == nullptr);
    CHECK(detached.at(Moon).jovian == nullptr);
    CHECK(detached.at(Cpu).headline == L"CPU LOAD");
    CHECK(detached.at(Cpu).jovian == nullptr && detached.at(Cpu).station == nullptr &&
          detached.at(Cpu).sky == nullptr);
    CHECK(snapshot.width == 320 && snapshot.height == 240);
    CHECK(snapshot.utc == utc && snapshot.live && snapshot.config.brightness == 67);

    Model emptyModel;
    SaverSnapshot emptySnapshot(emptyModel, config, 64, 64, utc + 1, false);
    CHECK(emptySnapshot.model.instruments.empty());
    CHECK(emptySnapshot.width == 64 && emptySnapshot.height == 64);
    CHECK(emptySnapshot.utc == utc + 1 && !emptySnapshot.live);

    Model nullModel;
    nullModel.instruments[Juno].jovian = nullptr;
    nullModel.instruments[Iss].station = nullptr;
    nullModel.instruments[StarChart].sky = nullptr;
    SaverSnapshot nullSnapshot(nullModel, config, 10, 20, utc + 2, false);
    CHECK(nullSnapshot.model.instruments.at(Juno).jovian == nullptr);
    CHECK(nullSnapshot.model.instruments.at(Iss).station == nullptr);
    CHECK(nullSnapshot.model.instruments.at(StarChart).sky == nullptr);
    return true;
}

bool testSaverWorkerRenderHandoffAndReopen() {
    const Tick utc = 1'700'000'000;
    Config base = offlineSaverConfig();
    base.brightness = 91;
    constexpr int W = 224, H = 160;
    Model model = fixedSaverModel(base, W, H, utc);

    WorkerFixture fixture;
    CHECK(fixture.worker != nullptr);
    fixture.worker->submit(model, base, W, H, utc, true);
    CHECK(fixture.waitReadyCount(1, 15000));
    // Non-animating defaults stay inert while the worker is live.
    CHECK(!fixture.worker->animating());
    CHECK(fixture.worker->frameIntervalUs() == 0);

    SaverImage first;
    CHECK(fixture.worker->takeFrame(first));
    CHECK(first.width == W && first.height == H);
    CHECK(first.pixels.size() == std::size_t(W) * std::size_t(H));
    CHECK(first.brightness == 91);
    CHECK(saverImageHasContent(first));
    SaverImage none;
    CHECK(!fixture.worker->takeFrame(none));
    CHECK(none.width == 0 && none.height == 0 && none.pixels.empty());

    // A completed frame applies backpressure; replacing a pending snapshot
    // keeps only the newest request for the next handoff.
    Config oldConfig = base;
    oldConfig.brightness = 45;
    Model oldModel = fixedSaverModel(oldConfig, 288, 176, utc + 1);
    const int beforeOld = fixture.readyCount();
    fixture.worker->submit(oldModel, oldConfig, 288, 176, utc + 1, true);
    CHECK(fixture.waitReadyCount(beforeOld + 1, 15000));
    const int blockedCount = fixture.readyCount();

    Config pendingConfig = base;
    pendingConfig.brightness = 42;
    Model pendingModel = fixedSaverModel(pendingConfig, 160, 120, utc + 2);
    Config latestConfig = base;
    latestConfig.brightness = 73;
    Model latestModel = fixedSaverModel(latestConfig, 256, 192, utc + 3);
    fixture.worker->submit(pendingModel, pendingConfig, 160, 120, utc + 2, true);
    fixture.worker->submit(latestModel, latestConfig, 256, 192, utc + 3, true);
    pumpFor(250);
    CHECK(fixture.readyCount() == blockedCount);

    SaverImage oldFrame;
    CHECK(fixture.worker->takeFrame(oldFrame));
    CHECK(oldFrame.width == 288 && oldFrame.height == 176 && oldFrame.brightness == 45);
    CHECK(fixture.waitReadyCount(blockedCount + 1, 15000));
    SaverImage latestFrame;
    CHECK(fixture.worker->takeFrame(latestFrame));
    CHECK(latestFrame.width == 256 && latestFrame.height == 192);
    CHECK(latestFrame.brightness == 73);
    CHECK(latestFrame.pixels.size() == std::size_t(256) * std::size_t(192));
    CHECK(saverImageHasContent(latestFrame));
    CHECK(!fixture.worker->takeFrame(none));
    CHECK(none.width == 0 && none.pixels.empty());

    // Cancellation clears the completed slot and ignores later submissions.
    fixture.worker->cancel();
    CHECK(fixture.worker->cancelled());
    SaverImage afterCancel;
    CHECK(!fixture.worker->takeFrame(afterCancel));
    fixture.worker->submit(latestModel, latestConfig, 128, 128, utc + 9, true);
    CHECK(fixture.stop());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    // Reopen-style cycles build fresh worker/thread pairs with no stale frame.
    for (int cycle = 0; cycle < 2; ++cycle) {
        WorkerFixture reopened;
        Config cycleConfig = offlineSaverConfig();
        cycleConfig.brightness = 61 + cycle;
        const int cw = 192 + cycle * 32;
        const int ch = 144 + cycle * 16;
        Model cycleModel = fixedSaverModel(cycleConfig, cw, ch, utc + 20 + cycle);
        reopened.worker->submit(cycleModel, cycleConfig, cw, ch, utc + 20 + cycle, true);
        CHECK(reopened.waitReadyCount(1, 15000));
        SaverImage image;
        CHECK(reopened.worker->takeFrame(image));
        CHECK(image.width == cw && image.height == ch);
        CHECK(image.brightness == 61 + cycle);
        CHECK(image.pixels.size() == std::size_t(cw) * std::size_t(ch));
        CHECK(saverImageHasContent(image));
        SaverImage stale;
        CHECK(!reopened.worker->takeFrame(stale));
        CHECK(reopened.stop());
    }
    return true;
}

bool testSaverWorkerCancellationAndJoin() {
    const Tick utc = 1'700'000'000;
    Config heavyConfig;
    heavyConfig.setAllReadings(true);
    heavyConfig.brightness = 100;
    Model heavyModel = fixedSaverModel(heavyConfig, 3840, 2160, utc);
    Config lightConfig = offlineSaverConfig();
    lightConfig.brightness = 77;
    Model lightModel = fixedSaverModel(lightConfig, 320, 240, utc);

    for (int cycle = 0; cycle < 3; ++cycle) {
        QThread thread;
        auto* worker = new SaverWorker;
        auto ready = std::make_shared<std::atomic<int>>(0);
        worker->moveToThread(&thread);
        QObject::connect(worker, &SaverWorker::frameReady, QCoreApplication::instance(),
                         [count = ready] {
                             count->fetch_add(1, std::memory_order_relaxed);
                         }, Qt::QueuedConnection);
        thread.start();
        if (cycle == 0) {
            // Cancel while a large render is in flight.
            worker->submit(heavyModel, heavyConfig, 3840, 2160, utc, true);
            QThread::msleep(20);
        } else if (cycle == 1) {
            // Cancel after a completed frame has been published to the slot.
            worker->submit(lightModel, lightConfig, 320, 240, utc, true);
            CHECK(waitFor([&] { return ready->load() >= 1; }, 15000));
        }
        QElapsedTimer stopClock;
        stopClock.start();
        worker->cancel();
        CHECK(worker->cancelled());
        SaverImage discarded;
        CHECK(!worker->takeFrame(discarded));
        worker->submit(heavyModel, heavyConfig, 128, 128, utc + 1, true);
        thread.quit();
        const bool joined = thread.wait(5000);
        CHECK(joined);
        CHECK(stopClock.elapsed() < 5000);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        CHECK(!worker->takeFrame(discarded));
        delete worker;
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return true;
}

bool testSaverWorkerFullMapPacing() {
    const Tick utc = 1'700'000'000;
    Config config;
    config.fullMap = true;
    config.animate = true;
    config.scale = 100;
    config.setAllReadings(false);
    config.setReading(Aircraft, true);
    Model model = fullMapSaverModel(config, utc);

    struct PacingState {
        std::atomic<bool> alive{true};
        std::vector<qint64> times;
        std::vector<int> intervals;
        std::vector<bool> animating;
        int frames = 0;
        int invalid = 0;
        int empty = 0;
    };
    auto state = std::make_shared<PacingState>();
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    QThread thread;
    auto* worker = new SaverWorker;
    worker->moveToThread(&thread);
    QObject::connect(worker, &SaverWorker::frameReady, QCoreApplication::instance(),
                     [worker, state, clock] {
                         if (!state->alive.load(std::memory_order_acquire)) return;
                         SaverImage image;
                         if (!worker->takeFrame(image)) return;
                         state->times.push_back(clock->elapsed());
                         state->intervals.push_back(worker->frameIntervalUs());
                         state->animating.push_back(worker->animating());
                         if (image.width != 640 || image.height != 480 ||
                             image.pixels.size() != std::size_t(640) * std::size_t(480))
                             ++state->invalid;
                         else if (!saverImageHasContent(image))
                             ++state->empty;
                         ++state->frames;
                     }, Qt::QueuedConnection);
    thread.start();
    worker->submit(model, config, 640, 480, utc, true);
    const bool produced = waitFor([&] { return state->frames >= 6; }, 15000);
    CHECK(produced);
    CHECK(state->frames >= 6);
    CHECK(state->invalid == 0);
    CHECK(state->empty == 0);
    CHECK(state->intervals.size() == state->animating.size());
    CHECK(!state->intervals.empty());
    for (std::size_t i = 0; i < state->intervals.size(); ++i) {
        CHECK(state->animating[i]);
        CHECK(state->intervals[i] == 33333);
    }
    std::vector<qint64> gaps;
    for (std::size_t i = 1; i < state->times.size(); ++i)
        gaps.push_back(state->times[i] - state->times[i - 1]);
    std::sort(gaps.begin(), gaps.end());
    const qint64 medianGap = gaps.empty() ? 0 : gaps[gaps.size() / 2];
    CHECK(medianGap >= 5);
    CHECK(medianGap <= 1000);

    state->alive.store(false, std::memory_order_release);
    worker->cancel();
    thread.quit();
    CHECK(thread.wait(5000));
    delete worker;
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return true;
}

bool testSaverWidgetPresentationMotionAndPacing() {
    constexpr int W = 100, H = 50;
    SaverImage frame;
    frame.width = W;
    frame.height = H;
    frame.brightness = 100;
    frame.pixels.resize(std::size_t(W) * std::size_t(H));
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            frame.pixels[std::size_t(y) * W + x] =
                x < W / 2 ? 0x00d02020u : 0x802040e0u;
        }
    }
    const std::vector<std::uint32_t> inputBefore = frame.pixels;

    MotionLayer::Track track{};
    track.kind = MotionLayer::Pulse;
    track.path = {{10.f, 25.f}, {90.f, 25.f}};
    track.pivot = {0.f, 0.f};
    track.travel = {0.f, 0.f};
    track.color = 0xffffffffu;
    track.stroke = 6.f;
    track.periodMs = 1000;
    track.delayMs = 0;
    track.steps = 0;
    frame.motion.live = true;
    frame.motion.candidates = 1;
    frame.motion.tracks.push_back(track);

    SaverWidget widget;
    widget.resize(200, 100);
    widget.setPresentationTimestamp(0);
    CHECK(widget.hasFixedPresentationTimestamp());
    CHECK(widget.presentationTimestamp() == 0);
    CHECK(widget.sourceImage().isNull());
    CHECK(widget.frameCount() == 0 && widget.paintCount() == 0 &&
          widget.motionPaintCount() == 0);

    CHECK(widget.presentFrame(frame));
    CHECK(widget.hasFrame());
    CHECK(widget.frameWidth() == W && widget.frameHeight() == H);
    CHECK(widget.frameCount() == 1);
    CHECK(widget.lastFrameAtMs() > 0);
    const QImage& source = widget.sourceImage();
    CHECK(source.format() == QImage::Format_RGB32);
    CHECK(source.size() == QSize(W, H));
    CHECK(source.pixelColor(10, 10) == QColor(0xd0, 0x20, 0x20));
    CHECK(source.pixelColor(90, 10) == QColor(0x20, 0x40, 0xe0));
    CHECK(widget.hasMotion() && widget.motionTrackCount() == 1);
    CHECK(widget.brightness() == 100);
    CHECK(widget.motion().saved.empty() && widget.motion().regions.empty());

    // The widget owns an opaque RGB32 copy independent of input storage.
    frame.pixels[0] = 0xff00ff00u;
    CHECK(sameImageBytes(source, widget.sourceImage()));
    CHECK(widget.sourceImage().pixelColor(10, 10) == QColor(0xd0, 0x20, 0x20));
    frame.pixels = inputBefore;

    widget.show();
    CHECK(waitFor([&] { return widget.isVisible(); }, 2000));
    widget.setPresentationTimestamp(0);
    widget.repaint();
    pumpFor(80);
    CHECK(widget.paintCount() > 0);
    CHECK(widget.motionPaintCount() > 0);
    CHECK(widget.motion().saved.empty() && widget.motion().regions.empty());

    const QImage sourceBeforePaint = widget.sourceImage().copy();
    const uchar* sourceBits = widget.sourceImage().constBits();
    const QImage plainScaled = scaledBaseline(widget.sourceImage(), widget.size());
    const quint64 paintsBefore = widget.paintCount();
    const quint64 motionBefore = widget.motionPaintCount();
    widget.setPresentationTimestamp(0);
    QImage presented(widget.size(), QImage::Format_RGB32);
    presented.fill(Qt::black);
    widget.render(&presented);
    CHECK(widget.paintCount() == paintsBefore + 1);
    CHECK(widget.motionPaintCount() == motionBefore + 1);
    CHECK(widget.lastMotionClock() == 0);
    CHECK(sameImageBytes(sourceBeforePaint, widget.sourceImage()));
    CHECK(widget.sourceImage().constBits() == sourceBits);
    CHECK(differingPixels(plainScaled, presented) > 20);
    CHECK(presented.pixelColor(10, 10).red() > 190);
    CHECK(presented.pixelColor(190, 10).blue() > 190);
    CHECK(widget.motion().saved.empty() && widget.motion().regions.empty());
    CHECK(frame.pixels == inputBefore);

    // Resizing rescales presentation without changing source storage or bytes.
    const quint64 paintBeforeResize = widget.paintCount();
    const quint64 motionPaintBeforeResize = widget.motionPaintCount();
    widget.resize(300, 150);
    pumpFor(40);
    CHECK(widget.sourceImage().size() == QSize(W, H));
    CHECK(sameImageBytes(sourceBeforePaint, widget.sourceImage()));
    CHECK(widget.sourceImage().constBits() == sourceBits);
    widget.setPresentationTimestamp(250);
    QImage resized(widget.size(), QImage::Format_RGB32);
    resized.fill(Qt::black);
    widget.render(&resized);
    CHECK(widget.paintCount() >= paintBeforeResize + 1);
    CHECK(widget.motionPaintCount() >= motionPaintBeforeResize + 1);
    CHECK(widget.lastMotionClock() == 250);
    CHECK(sameImageBytes(sourceBeforePaint, widget.sourceImage()));
    CHECK(widget.sourceImage().constBits() == sourceBits);
    CHECK(differingPixels(scaledBaseline(widget.sourceImage(), widget.size()), resized) > 20);
    CHECK(resized.pixelColor(15, 15).red() > 190);
    CHECK(resized.pixelColor(285, 15).blue() > 190);
    CHECK(widget.motion().saved.empty() && widget.motion().regions.empty());
    CHECK(frame.pixels == inputBefore);

    // Invalid frames are rejected while preserving previous storage and motion.
    const quint64 framesBeforeInvalid = widget.frameCount();
    SaverImage empty;
    CHECK(!widget.presentFrame(empty));
    SaverImage zeroWidth;
    zeroWidth.width = 0;
    zeroWidth.height = 10;
    zeroWidth.pixels.resize(10);
    CHECK(!widget.presentFrame(zeroWidth));
    SaverImage shortPixels;
    shortPixels.width = 10;
    shortPixels.height = 10;
    shortPixels.pixels.resize(99);
    CHECK(!widget.presentFrame(shortPixels));
    CHECK(widget.frameCount() == framesBeforeInvalid);
    CHECK(sameImageBytes(sourceBeforePaint, widget.sourceImage()));
    CHECK(widget.sourceImage().constBits() == sourceBits);
    CHECK(widget.hasMotion() && widget.motionTrackCount() == 1);

    // A motionless frame paints without motion and does not touch restore state.
    SaverImage still = frame;
    still.motion.tracks.clear();
    still.motion.live = false;
    still.brightness = 80;
    CHECK(widget.presentFrame(still));
    CHECK(widget.frameCount() == framesBeforeInvalid + 1);
    CHECK(!widget.hasMotion() && widget.motionTrackCount() == 0);
    CHECK(widget.brightness() == 80);
    const quint64 stillMotionBefore = widget.motionPaintCount();
    QImage stillOut(widget.size(), QImage::Format_RGB32);
    stillOut.fill(Qt::black);
    widget.render(&stillOut);
    CHECK(widget.motionPaintCount() == stillMotionBefore);
    CHECK(differingPixels(scaledBaseline(widget.sourceImage(), widget.size()), stillOut) == 0);
    CHECK(sameImageBytes(widget.sourceImage(), widget.sourceImage()));

    // clearFrame drops image/motion/brightness and stops visible work.
    widget.clearFrame();
    CHECK(!widget.hasFrame());
    CHECK(widget.frameWidth() == 0 && widget.frameHeight() == 0);
    CHECK(widget.sourceImage().isNull());
    CHECK(!widget.hasMotion() && widget.motionTrackCount() == 0);
    CHECK(widget.motion().tracks.empty());
    CHECK(widget.brightness() == 100);
    CHECK(widget.motion().saved.empty() && widget.motion().regions.empty());
    pumpFor(120);
    const quint64 clearedPaint = widget.paintCount();
    const quint64 clearedMotion = widget.motionPaintCount();
    pumpFor(300);
    CHECK(widget.paintCount() == clearedPaint);
    CHECK(widget.motionPaintCount() == clearedMotion);
    CHECK(!widget.hasFrame());

    // Autonomous pacing: motion repaints while shown, stops on hide and clear.
    SaverWidget pacing;
    pacing.resize(200, 100);
    pacing.setPresentationTimestamp(0);
    CHECK(pacing.presentFrame(frame));
    const QImage pacingSource = pacing.sourceImage().copy();
    pumpFor(160);
    CHECK(pacing.paintCount() == 0);
    pacing.show();
    CHECK(waitFor([&] { return pacing.isVisible(); }, 2000));
    const quint64 paintStart = pacing.paintCount();
    const quint64 motionStart = pacing.motionPaintCount();
    CHECK(waitFor([&] {
        return pacing.paintCount() >= paintStart + 3 &&
               pacing.motionPaintCount() >= motionStart + 3;
    }, 2000));
    CHECK(sameImageBytes(pacingSource, pacing.sourceImage()));
    CHECK(pacing.motion().saved.empty() && pacing.motion().regions.empty());
    CHECK(frame.pixels == inputBefore);

    pacing.hide();
    pumpFor(120);
    const quint64 hiddenPaint = pacing.paintCount();
    const quint64 hiddenMotion = pacing.motionPaintCount();
    pumpFor(300);
    CHECK(pacing.paintCount() == hiddenPaint);
    CHECK(pacing.motionPaintCount() == hiddenMotion);

    pacing.show();
    const quint64 reshownPaint = pacing.paintCount();
    const quint64 reshownMotion = pacing.motionPaintCount();
    CHECK(waitFor([&] {
        return pacing.paintCount() >= reshownPaint + 2 &&
               pacing.motionPaintCount() >= reshownMotion + 2;
    }, 2000));
    CHECK(sameImageBytes(pacingSource, pacing.sourceImage()));

    // A motionless frame stops pacing after its presenting repaint.
    SaverImage pacingStill = frame;
    pacingStill.motion.tracks.clear();
    pacingStill.motion.live = false;
    CHECK(pacing.presentFrame(pacingStill));
    pumpFor(120);
    const quint64 stillPaint = pacing.paintCount();
    const quint64 stillMotion = pacing.motionPaintCount();
    pumpFor(300);
    CHECK(pacing.paintCount() == stillPaint);
    CHECK(pacing.motionPaintCount() == stillMotion);

    // Motion reappearing restarts pacing, and clearFrame stops it again.
    CHECK(pacing.presentFrame(frame));
    const quint64 restartedPaint = pacing.paintCount();
    const quint64 restartedMotion = pacing.motionPaintCount();
    CHECK(waitFor([&] {
        return pacing.paintCount() >= restartedPaint + 3 &&
               pacing.motionPaintCount() >= restartedMotion + 3;
    }, 2000));
    CHECK(sameImageBytes(pacingSource, pacing.sourceImage()));
    CHECK(pacing.motion().saved.empty() && pacing.motion().regions.empty());
    CHECK(frame.pixels == inputBefore);

    pacing.clearFrame();
    CHECK(!pacing.hasFrame() && !pacing.hasMotion());
    CHECK(pacing.sourceImage().isNull());
    CHECK(pacing.brightness() == 100);
    pumpFor(120);
    const quint64 pacedClearedPaint = pacing.paintCount();
    const quint64 pacedClearedMotion = pacing.motionPaintCount();
    pumpFor(300);
    CHECK(pacing.paintCount() == pacedClearedPaint);
    CHECK(pacing.motionPaintCount() == pacedClearedMotion);
    CHECK(!pacing.hasFrame());
    pacing.hide();
    return true;
}

bool testSaverShellIntegrationAndRegressions() {
    const auto root = tempRoot("saver-shell");
    const auto profile = root / "saver-profile.json";
    Config seed;
    seed.windowed = false;
    seed.corner = 0;
    seed.margin = 12;
    seed.scale = 100;
    seed.columns = 1;
    seed.rows = 1;
    seed.setAllReadings(false);
    seed.setReading(Cpu, true);
    seed.setReading(Clock, true);
    CHECK(saveConfig(profile.wstring(), seed));

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    controller.start(false, false, false, false, false);
    CHECK(controller.saverWindow() != nullptr);
    CHECK(controller.saverWidget() != nullptr);
    CHECK(!controller.saverOpen());
    CHECK(controller.overlayVisible());

    // Wait for the local CPU sample so the held focus stays on real data.
    for (int i = 0; i < 80 && controller.model().sample[Cpu].digits.empty(); ++i) {
        if (i > 0) pumpFor(50);
        controller.updateModel(false, false);
    }
    CHECK(!controller.model().sample[Cpu].digits.empty());
    controller.model().layout.held = true;
    controller.model().layout.focus = Cpu;
    controller.model().layout.preview = Count;
    controller.updateModel(false, false);
    CHECK(controller.model().layout.held);
    CHECK(controller.model().layout.focus == Cpu);
    const Layout before = controller.model().layout;

    QAction* saverAction = nullptr;
    if (controller.trayMenu()) {
        for (QAction* action : controller.trayMenu()->actions()) {
            if (action->text() == QStringLiteral("Screensaver")) {
                saverAction = action;
                break;
            }
        }
    }
    CHECK(saverAction != nullptr);
    CHECK(!controller.saverWindow()->isVisible());
    CHECK(!controller.saverWidget()->hasFrame());

    // Tray action opens a modeless window and delivers a visible rendered frame.
    saverAction->trigger();
    CHECK(controller.saverOpen());
    SaverWindow* window = controller.saverWindow();
    SaverWidget* widget = controller.saverWidget();
    CHECK(window != nullptr && widget != nullptr);
    CHECK(window->isWindow());
    CHECK(!window->isModal());
    CHECK(window->windowModality() == Qt::NonModal);
    CHECK(window->isVisible());
    CHECK(widget->isVisible());
    CHECK(!widget->hasFrame()); // no stale frame from earlier cycles
    CHECK(window->size() == QSize(960, 540));
    CHECK(widget->size() == window->size());
    CHECK(!controller.overlayVisible());
    CHECK(controller.overlay() && !controller.overlay()->isVisible());
    CHECK(controller.model().layout.held == before.held);
    CHECK(controller.model().layout.focus == before.focus);
    const Grid initialGrid = SaverFrame::gridFor(widget->width(), widget->height());
    CHECK(controller.model().layout.grid.cell == initialGrid.cell);
    CHECK(controller.model().layout.grid.columns == initialGrid.columns);
    CHECK(controller.model().layout.grid.rows == initialGrid.rows);
    CHECK(threadObjectCount(controller) == 1);

    CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
    CHECK(widget->frameWidth() == widget->width());
    CHECK(widget->frameHeight() == widget->height());
    CHECK(widget->sourceImage().format() == QImage::Format_RGB32);
    CHECK(imageOpaqueAndVaried(widget->sourceImage()));
    CHECK(waitFor([&] { return widget->paintCount() > 0; }, 3000));
    const QImage grabbed = widget->grab().toImage();
    CHECK(imageHasContent(grabbed));

    window->close();
    CHECK(!controller.saverOpen());
    CHECK(!window->isVisible());
    CHECK(!widget->hasFrame() && !widget->hasMotion());
    CHECK(threadObjectCount(controller) == 0);
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());
    CHECK(sameLayout(controller.model().layout, before));
    const quint64 framesAtClose = widget->frameCount();
    pumpFor(120);
    CHECK(widget->frameCount() == framesAtClose);
    CHECK(!widget->hasFrame());

    // HUD hidden before opening remains hidden after closing.
    controller.hideHud();
    CHECK(controller.hidden());
    CHECK(!controller.overlayVisible());
    const Layout hiddenLayout = controller.model().layout;
    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    CHECK(window->isVisible());
    CHECK(!controller.overlayVisible());
    CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
    window->close();
    CHECK(!controller.saverOpen());
    CHECK(!window->isVisible());
    CHECK(!widget->hasFrame());
    CHECK(controller.hidden());
    CHECK(!controller.overlayVisible());
    CHECK(sameLayout(controller.model().layout, hiddenLayout));
    CHECK(threadObjectCount(controller) == 0);
    controller.showHud();
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());

    // Visible map pauses during the saver with no autonomous repaints and
    // resumes with fresh state after close.
    controller.openMap();
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow() != nullptr);
    CHECK(controller.mapWindow()->isVisible());
    CHECK(!controller.overlayVisible());
    MapCanvas* canvas = controller.mapWindow()->mapCanvas();
    CHECK(canvas != nullptr);
    CHECK(waitFor([&] { return canvas->hasFrame(); }, 10000));
    QTimer* mapTimer = canvas->findChild<QTimer*>();
    CHECK(mapTimer != nullptr);
    CHECK(!canvas->isPaused());
    CHECK(mapTimer->isActive());
    canvas->view().tracking = true;
    CHECK(canvas->view().animating());
    const qint64 pausedFrameKey = canvas->frameImage().cacheKey();
    const QSize pausedFrameSize = canvas->frameImage().size();
    const Layout mapLayout = controller.model().layout;

    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow()->isVisible());
    CHECK(canvas->isPaused());
    CHECK(!mapTimer->isActive());
    CHECK(canvas->view().animating());
    CHECK(!controller.overlayVisible());
    CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
    pumpFor(300);
    CHECK(canvas->isPaused());
    CHECK(!mapTimer->isActive());
    CHECK(canvas->frameImage().cacheKey() == pausedFrameKey);
    CHECK(canvas->frameImage().size() == pausedFrameSize);

    // Resize and snapshot work is deferred while paused.
    controller.mapWindow()->resize(720, 520);
    pumpFor(150);
    CHECK(canvas->isPaused());
    CHECK(!mapTimer->isActive());
    CHECK(canvas->frameImage().size() == pausedFrameSize);
    CHECK(canvas->frameImage().cacheKey() == pausedFrameKey);

    window->close();
    CHECK(!controller.saverOpen());
    CHECK(!canvas->isPaused());
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow()->isVisible());
    CHECK(!controller.overlayVisible());
    CHECK(threadObjectCount(controller) == 0);
    CHECK(sameLayout(controller.model().layout, mapLayout));
    CHECK(waitFor([&] {
        return canvas->hasFrame() && canvas->frameImage().size() == canvas->size() &&
               mapTimer->isActive();
    }, 5000));
    CHECK(canvas->frameImage().cacheKey() != pausedFrameKey);
    controller.closeMap();
    CHECK(!controller.mapOpen());
    CHECK(controller.overlayVisible());

    // closeMap() while the saver is open remains closed after closeSaver().
    controller.openMap();
    CHECK(controller.mapOpen());
    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
    controller.closeMap();
    CHECK(!controller.mapOpen());
    CHECK(!controller.mapWindow()->isVisible());
    window->close();
    CHECK(!controller.saverOpen());
    CHECK(!controller.mapOpen());
    CHECK(!controller.mapWindow()->isVisible());
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());
    // closeMap() restores the normal HUD; it must not leave the map-derived
    // layout/config active after the saver closes.
    CHECK(sameLayout(controller.model().layout, before));

    // showHud() during the saver after a pre-saver hidden HUD keeps the HUD
    // visible and the map closed after closeSaver().
    controller.openMap();
    CHECK(controller.mapOpen());
    controller.hideHud();
    CHECK(controller.hidden());
    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    controller.showHud();
    CHECK(!controller.mapOpen());
    CHECK(!controller.mapWindow()->isVisible());
    window->close();
    CHECK(!controller.saverOpen());
    CHECK(!controller.hidden());
    CHECK(!controller.mapOpen());
    CHECK(!controller.mapWindow()->isVisible());
    CHECK(controller.overlayVisible());
    CHECK(sameLayout(controller.model().layout, before));

    // hideHud() during the saver remains hidden after closeSaver().
    const Layout hideHudLayout = controller.model().layout;
    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    controller.hideHud();
    CHECK(!controller.overlayVisible());
    window->close();
    CHECK(!controller.saverOpen());
    CHECK(controller.hidden());
    CHECK(!controller.overlayVisible());
    CHECK(!controller.mapOpen());
    CHECK(sameLayout(controller.model().layout, hideHudLayout));
    controller.showHud();
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());

    // Repeated cycles reuse the window, join every worker thread, clear stale
    // frames, and restore exact layout/HUD state.
    const Layout baseline = controller.model().layout;
    const int topLevelsBefore = QApplication::topLevelWidgets().size();
    for (int cycle = 0; cycle < 4; ++cycle) {
        controller.openScreensaverPlaceholder();
        CHECK(controller.saverOpen());
        CHECK(window->isVisible() && widget->isVisible());
        CHECK(threadObjectCount(controller) == 1);
        CHECK(!widget->hasFrame());
        CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
        CHECK(widget->frameWidth() == widget->width());
        CHECK(widget->frameHeight() == widget->height());
        window->close();
        CHECK(!controller.saverOpen());
        CHECK(!window->isVisible());
        CHECK(!widget->hasFrame() && !widget->hasMotion());
        CHECK(threadObjectCount(controller) == 0);
        CHECK(sameLayout(controller.model().layout, baseline));
        CHECK(controller.overlayVisible());
        pumpFor(30);
    }
    CHECK(QApplication::topLevelWidgets().size() == topLevelsBefore);

    // Immediate close/reopen leaves no stale frame or duplicate worker.
    controller.openScreensaverPlaceholder();
    CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
    controller.closeSaver();
    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    CHECK(!widget->hasFrame());
    CHECK(threadObjectCount(controller) == 1);
    CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
    controller.closeSaver();
    CHECK(!controller.saverOpen());
    CHECK(!widget->hasFrame() && !widget->hasMotion());
    CHECK(threadObjectCount(controller) == 0);
    CHECK(sameLayout(controller.model().layout, baseline));
    CHECK(controller.overlayVisible());

    // Shutdown while open joins the worker, clears the frame, and restores
    // the layout; a second shutdown remains safe.
    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    CHECK(window->isVisible());
    CHECK(waitFor([&] { return widget->hasFrame(); }, 10000));
    controller.shutdown();
    CHECK(!controller.saverOpen());
    CHECK(!window->isVisible());
    CHECK(!widget->hasFrame() && !widget->hasMotion());
    CHECK(threadObjectCount(controller) == 0);
    CHECK(sameLayout(controller.model().layout, baseline));
    controller.shutdown();
    pumpFor(50);
    CHECK(QApplication::topLevelWidgets().size() == topLevelsBefore);

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testSaverCloseRestoresPlacementAndNormalState() {
    const auto root = tempRoot("saver-close-state");
    const auto profile = root / "saver-close-state.json";
    Config seed;
    seed.windowed = false;
    seed.corner = 0;
    seed.margin = 17;
    seed.scale = 100;
    seed.columns = 1;
    seed.rows = 1;
    seed.setAllReadings(false);
    seed.setReading(Cpu, true);
    seed.setReading(Clock, true);
    CHECK(saveConfig(profile.wstring(), seed));

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    controller.start(false, false, false, false, false);
    for (int i = 0; i < 80 && controller.model().sample[Cpu].digits.empty(); ++i) {
        if (i > 0) pumpFor(50);
        controller.updateModel(false, false);
    }
    CHECK(!controller.model().sample[Cpu].digits.empty());

    // Keep the normal layout otherwise stable while making its derived state
    // distinguishable from the saver's expanded-grid state.
    controller.model().layout.held = true;
    controller.model().layout.focus = Cpu;
    controller.updateModel(false, false);
    CHECK(controller.model().showTime);
    const Rect work = screenWork();
    CHECK(work.right > work.left && work.bottom > work.top);
    CHECK(controller.overlay()->x() == work.left + seed.margin);
    CHECK(controller.overlay()->y() == work.top + seed.margin);

    // Expire every deadline before taking the saver snapshot. closeSaver()
    // must settle these before the normal model resumes.
    controller.model().layout.moveAt = 1;
    controller.model().layout.focusAt = 1;
    controller.model().layout.graphAt = 1;
    controller.model().layout.meterAt = 1;
    controller.model().layout.stripAt = 1;
    controller.model().layout.stackAt = 1;
    controller.model().layout.sideAt = 1;

    controller.openScreensaverPlaceholder();
    CHECK(controller.saverOpen());
    CHECK(waitFor([&] { return controller.saverWidget()->hasFrame(); }, 10000));
    CHECK(!controller.model().showTime);

    // Placement requests made while the saver owns the screen must be replayed
    // when the normal HUD returns.
    controller.setCorner(3);
    CHECK(controller.config().corner == 3);
    controller.closeSaver();
    CHECK(!controller.saverOpen());
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());

    const int width = controller.overlay()->width();
    const int height = controller.overlay()->height();
    const Rect dest = anchor(work, width, height, controller.config().corner,
                             controller.config().margin);
    CHECK(width > 0 && height > 0);
    CHECK(controller.overlay()->x() == dest.left);
    CHECK(controller.overlay()->y() == dest.top);
    CHECK(controller.overlay()->x() + width == work.right - seed.margin);
    CHECK(controller.overlay()->y() + height == work.bottom - seed.margin);

    // A normal 1x1 clock enables the time strip, while the saver's expanded
    // grid does not. The close path must restore the normal derived state
    // before painting, not on the next one-second tick.
    CHECK(controller.model().showTime);
    const Tick now = defaultNowMs();
    CHECK(controller.model().layout.moveAt > now);
    CHECK(controller.model().layout.focusAt > now);
    CHECK(controller.model().layout.graphAt > now);
    CHECK(controller.model().layout.meterAt > now);
    CHECK(controller.model().layout.stripAt > now);
    CHECK(controller.model().layout.stackAt > now);
    CHECK(controller.model().layout.sideAt > now);
    CHECK(controller.model().layout.quietUntil == 0);

    controller.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}


class FakeSearchClient final : public HttpClient {
public:
    bool fail = false;
    int calls = 0;
    std::vector<HttpRequest> requests;
    HttpResponse fetch(const HttpRequest& request) override {
        ++calls;
        requests.push_back(request);
        HttpResponse response;
        if (fail) {
            response.status = 500;
            return response;
        }
        response.status = 200;
        response.body = R"({"results":[
            {"name":"Oslo","latitude":59.9139,"longitude":10.7522,
             "admin1":"Oslo","country_code":"NO"}]})";
        return response;
    }
};

bool testSettingsDialogGeneralPageContract() {
    const auto root = tempRoot("m5b-general");
    const auto profile = root / "profile.json";
    Config seed;
    seed.windowed = false;
    seed.setAllReadings(false);
    seed.setReading(Cpu, true);
    seed.setReading(Clock, true);
    seed.fahrenheit = true;
    seed.useUtc = false;
    seed.alertsOnly = false;
    seed.language = Language::English;
    seed.place = Place{L"Tokyo", 35.6895, 139.6917, L", JP"};
    CHECK(saveConfig(profile.wstring(), seed));

    FakeSearchClient fake;
    setHttpClient(&fake);
    {
        ShellController controller;
        CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
        controller.start(false, false, false, false, false);
        controller.openSettings();
        SettingsDialog* dlg = controller.settingsWindow();
        CHECK(dlg && dlg->isVisible());
        auto* tabs = dlg->findChild<QTabWidget*>(QStringLiteral("settingsTabs"));
        CHECK(tabs && tabs->count() == 4);
        CHECK(tabs->tabText(0) == translated(controller.config(), L"General"));
        CHECK(tabs->tabText(1) == translated(controller.config(), L"Readings"));
        CHECK(tabs->tabText(2) == translated(controller.config(), L"Widget"));
        CHECK(tabs->tabText(3) == translated(controller.config(), L"Screen Saver"));
        CHECK(dlg->findChild<QWidget*>(QStringLiteral("generalPage")) != nullptr);
        CHECK(dlg->findChild<QWidget*>(QStringLiteral("readingsPage")) != nullptr);
        CHECK(dlg->findChild<QWidget*>(QStringLiteral("widgetPage")) != nullptr);
        CHECK(dlg->findChild<QWidget*>(QStringLiteral("saverPage")) != nullptr);

        auto* startupCheck = dlg->findChild<QCheckBox*>(QStringLiteral("runAtStartupCheck"));
        CHECK(startupCheck != nullptr);
#ifdef Q_OS_WIN
        CHECK(startupCheck->isEnabled());
#else
        CHECK(!startupCheck->isEnabled());
#endif
        auto* useUtc = dlg->findChild<QCheckBox*>(QStringLiteral("useUtcCheck"));
        auto* alertsOnly = dlg->findChild<QCheckBox*>(QStringLiteral("alertsOnlyCheck"));
        auto* unitC = dlg->findChild<QPushButton*>(QStringLiteral("unitCButton"));
        auto* unitF = dlg->findChild<QPushButton*>(QStringLiteral("unitFButton"));
        auto* language = dlg->findChild<QComboBox*>(QStringLiteral("languageCombo"));
        auto* place = dlg->findChild<QLabel*>(QStringLiteral("currentPlaceLabel"));
        CHECK(useUtc && alertsOnly && unitC && unitF && language && place);
        CHECK(!useUtc->isChecked() && !alertsOnly->isChecked());
        CHECK(unitF->isChecked() && !unitC->isChecked());
        CHECK(language->currentIndex() == int(Language::English));
        CHECK(language->count() == int(std::size(locales)));
        CHECK(place->text() == QStringLiteral("Tokyo, JP"));

        useUtc->click();
        CHECK(controller.config().useUtc && useUtc->isChecked());
        auto* clockReading = dlg->findChild<QCheckBox*>(
            QStringLiteral("reading_%1").arg(int(Clock)));
        CHECK(clockReading &&
              clockReading->text() == translated(controller.config(), L"UTC clock"));
        alertsOnly->click();
        CHECK(controller.config().alertsOnly && alertsOnly->isChecked());
        unitC->click();
        CHECK(!controller.config().fahrenheit && unitC->isChecked() && !unitF->isChecked());
        unitF->click();
        CHECK(controller.config().fahrenheit && unitF->isChecked() && !unitC->isChecked());

        // Language changes retranslate the dialog immediately in place.
        language->setCurrentIndex(int(Language::Japanese));
        const Config& jp = controller.config();
        CHECK(jp.language == Language::Japanese);
        CHECK(tabs->tabText(0) == translated(jp, L"General"));
        CHECK(tabs->tabText(1) == translated(jp, L"Readings"));
        CHECK(tabs->tabText(2) == translated(jp, L"Widget"));
        CHECK(tabs->tabText(3) == translated(jp, L"Screen Saver"));
        CHECK(useUtc->text() == translated(jp, L"Use UTC (Zulu)"));
        CHECK(alertsOnly->text() == translated(jp, L"Alerts only"));
        CHECK(dlg->windowTitle().contains(translated(jp, L"Settings")));
        CHECK(hasButtonText(dlg, translated(jp, L"S&how HUD")));
        CHECK(hasButtonText(dlg, translated(jp, L"Map window")));
        CHECK(hasButtonText(dlg, translated(jp, L"Close window")));
        CHECK(clockReading->text() == translated(jp, L"UTC clock"));

        auto* cityEdit = dlg->findChild<QLineEdit*>(QStringLiteral("citySearchEdit"));
        auto* searchButton = dlg->findChild<QPushButton*>(QStringLiteral("citySearchButton"));
        auto* cityResults = dlg->findChild<QComboBox*>(QStringLiteral("cityResultsCombo"));
        auto* status = dlg->findChild<QLabel*>(QStringLiteral("locationStatusLabel"));
        CHECK(cityEdit && searchButton && cityResults && status);

        cityEdit->setText(QStringLiteral("A"));
        searchButton->click();
        CHECK(fake.calls == 0);
        CHECK(status->text() == translated(jp, L"Enter at least two characters."));
        CHECK(!cityResults->isEnabled() || cityResults->count() == 1);

        cityEdit->setText(QStringLiteral("Oslo"));
        searchButton->click();
        CHECK(waitFor([&] {
            return fake.calls == 1 && searchButton->isEnabled() &&
                   status->text() == translated(jp, L"Choose a matching city from the list.");
        }, 3000));
        CHECK(fake.requests.size() == 1);
        CHECK(fake.requests[0].url.rfind(
                  L"https://geocoding-api.open-meteo.com/v1/search?", 0) == 0);
        CHECK(fake.requests[0].url.find(L"name=Oslo") != wstring::npos);
        CHECK(cityResults->count() == 2);
        CHECK(cityResults->itemText(1) == QStringLiteral("Oslo, NO"));
        cityResults->setCurrentIndex(1);
        CHECK(controller.config().place.name == L"Oslo");
        CHECK(controller.config().place.region == L", NO");
        CHECK(std::abs(controller.config().place.lat - 59.9139) < 1e-9);
        CHECK(std::abs(controller.config().place.lon - 10.7522) < 1e-9);
        CHECK(place->text() == QStringLiteral("Oslo, NO"));
        CHECK(status->text() == translated(jp, L"Weather is off."));

        fake.fail = true;
        cityEdit->setText(QStringLiteral("Nowhere"));
        searchButton->click();
        CHECK(waitFor([&] {
            return fake.calls == 2 &&
                   status->text() ==
                       translated(jp, L"Search failed. Check your internet connection.");
        }, 3000));
        CHECK(cityResults->count() == 1);
        CHECK(cityResults->itemText(0) == translated(jp, L"No results"));

        // Selected values live-apply and persist through the debounced save.
        CHECK(waitFor([&] {
            Config onDisk;
            return loadConfig(profile.wstring(), onDisk) &&
                   onDisk.useUtc && onDisk.alertsOnly && onDisk.fahrenheit &&
                   onDisk.language == Language::Japanese &&
                   onDisk.place.name == L"Oslo";
        }, 3000));
        controller.saveNow();
        Config persisted;
        CHECK(loadConfig(profile.wstring(), persisted));
        CHECK(persisted.useUtc && persisted.alertsOnly && persisted.fahrenheit);
        CHECK(persisted.language == Language::Japanese);
        CHECK(persisted.place.name == L"Oslo");
        controller.shutdown();
    }
    setHttpClient(nullptr);
    {
        // Weather status is driven by the shell and cleared when weather is
        // off; forecast times follow the config timezone and language.
        Config weather;
        weather.language = Language::Japanese;
        weather.useUtc = true;
        weather.setAllReadings(false);
        weather.setReading(Weather, true);
        SettingsDialog::Callbacks callbacks;
        SettingsDialog dlg(weather, callbacks);
        auto* status = dlg.findChild<QLabel*>(QStringLiteral("locationStatusLabel"));
        CHECK(status != nullptr);
        dlg.setWeatherStatus(L"Updating forecast…");
        CHECK(status->text() == translated(weather, L"Updating forecast…"));
        dlg.setWeatherStatus({}, 1700000000);
        const CalendarTime shown = weather.displayTime(1700000000);
        CHECK(status->text() == toQString(format(weather.tr(
            L"Forecast updated at %02d:%02d. Hourly updates. Rain shows each day's highest hourly chance."),
            int(shown.wHour), int(shown.wMinute))));
        weather.setReading(Weather, false);
        dlg.sync();
        CHECK(status->text() == translated(weather, L"Weather is off."));
        weather.language = Language::German;
        dlg.sync();
        CHECK(status->text() == translated(weather, L"Weather is off."));
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testSettingsDialogReadingsPageContract() {
    Config cfg;
    cfg.windowed = false;
    cfg.setAllReadings(false);
    cfg.graph = false;
    cfg.meter = false;
    cfg.columns = 1;
    cfg.rows = 1;
    cfg.scale = 75;
    cfg.monitor = L"small";
    cfg.language = Language::English;
    cfg.setReading(Cpu, true);
    cfg.setReading(Ram, true);
    cfg.setReading(Aircraft, true);
    cfg.setReading(Marine, true);
    cfg.setReading(Satellites, true);
    cfg.setReading(Repeater, true);
    cfg.setReading(LaunchBar, true);

    int changes = 0;
    SettingsDialog::Callbacks callbacks;
    callbacks.changed = [&] { ++changes; };
    callbacks.screens = [] {
        Screen screen;
        screen.id = L"small";
        screen.work = {0, 0, 240, 240};
        screen.dpi = 96;
        screen.primary = true;
        return std::vector<Screen>{screen};
    };
    SettingsDialog dlg(cfg, callbacks);
    dlg.show();

    auto* tabs = dlg.findChild<QTabWidget*>(QStringLiteral("settingsTabs"));
    CHECK(tabs && tabs->count() == 4);
    auto* scroll = dlg.findChild<QWidget*>(QStringLiteral("readingsScroll"));
    CHECK(scroll != nullptr);
    for (int i = 0; i < ModeCount - 1; ++i) {
        CHECK(dlg.findChild<QPushButton*>(
                  QStringLiteral("readingCategory_%1").arg(i)) != nullptr);
        CHECK(dlg.findChild<QLabel*>(QStringLiteral("section_%1").arg(i)) != nullptr);
    }
    auto reading = [&](Metric id) {
        return dlg.findChild<QCheckBox*>(
            QStringLiteral("reading_%1").arg(int(id)));
    };
    auto lock = [&](Metric id) {
        return dlg.findChild<QPushButton*>(
            QStringLiteral("lock_%1").arg(int(id)));
    };

    auto* mode = dlg.findChild<QComboBox*>(QStringLiteral("modeCombo"));
    auto* priority = dlg.findChild<QCheckBox*>(QStringLiteral("eventPriorityCheck"));
    auto* tones = dlg.findChild<QCheckBox*>(QStringLiteral("soundEffectsCheck"));
    CHECK(mode && priority && tones);
    CHECK(mode->count() == ModeCount);
    mode->setCurrentIndex(int(TrafficMode));
    CHECK(cfg.mode == TrafficMode);
    CHECK(cfg.on(Aircraft) && cfg.on(Marine) && !cfg.on(Cpu));
    CHECK(reading(Aircraft)->isChecked() && !reading(Cpu)->isChecked());
    const int afterMode = changes;
    CHECK(afterMode > 0);
    priority->click();
    CHECK(!cfg.priority);
    tones->click();
    CHECK(cfg.tones);
    CHECK(changes == afterMode + 2);

    // Toggle-all clears every reading and surfaces the all-off warning.
    auto* toggleAll = dlg.findChild<QPushButton*>(QStringLiteral("toggleAllReadings"));
    auto* warning = dlg.findChild<QLabel*>(QStringLiteral("readingsWarning"));
    CHECK(toggleAll && warning);
    CHECK(toggleAll->text() == translated(cfg, L"Clear all"));
    toggleAll->click();
    CHECK(!cfg.anyReading());
    CHECK(toggleAll->text() == translated(cfg, L"Turn all on"));
    CHECK(warning->text() == translated(cfg,
        L"All off. “Turn all on” includes network probes, audio analysis and app names."));
    toggleAll->click();
    CHECK(cfg.anyReading());
    CHECK(toggleAll->text() == translated(cfg, L"Clear all"));
    CHECK(warning->text().isEmpty());

    // Reading-specific options follow their parent reading and preserve state.
    auto* airMap = dlg.findChild<QCheckBox*>(QStringLiteral("option_AirMap"));
    CHECK(airMap && airMap->isEnabled() && airMap->isChecked());
    reading(Aircraft)->click();
    CHECK(!cfg.on(Aircraft));
    CHECK(!airMap->isEnabled() && !airMap->isChecked());
    CHECK(cfg.aircraftMap);
    reading(Aircraft)->click();
    CHECK(cfg.on(Aircraft) && airMap->isEnabled() && airMap->isChecked());

    auto* government = dlg.findChild<QCheckBox*>(QStringLiteral("option_GovernmentOnly"));
    CHECK(government && government->isEnabled());
    government->click();
    CHECK(cfg.governmentAircraftOnly);

    // Repeater filters keep at least one mode selected and disable with Repeater.
    auto* fm = dlg.findChild<QCheckBox*>(QStringLiteral("radioFilter_0"));
    auto* dmr = dlg.findChild<QCheckBox*>(QStringLiteral("radioFilter_1"));
    auto* dstar = dlg.findChild<QCheckBox*>(QStringLiteral("radioFilter_2"));
    auto* fusion = dlg.findChild<QCheckBox*>(QStringLiteral("radioFilter_3"));
    auto* band2m = dlg.findChild<QCheckBox*>(QStringLiteral("radioFilter_4"));
    CHECK(fm && dmr && dstar && fusion && band2m);
    CHECK(fm->isEnabled() && fm->isChecked() && band2m->isChecked());
    fm->click();
    CHECK(cfg.radioModes == 14);
    dmr->click();
    CHECK(cfg.radioModes == 12);
    dstar->click();
    CHECK(cfg.radioModes == 8);
    fusion->click();
    CHECK(cfg.radioModes == 8);
    CHECK(fusion->isChecked());
    band2m->click();
    CHECK(cfg.radioBands == 6);
    reading(Repeater)->click();
    CHECK(!cfg.on(Repeater));
    CHECK(!fm->isEnabled() && !fm->isChecked() && !band2m->isEnabled());
    CHECK(cfg.radioModes == 8 && cfg.radioBands == 6);
    reading(Repeater)->click();
    CHECK(fm->isEnabled() && !fm->isChecked() && fusion->isChecked() &&
          !band2m->isChecked());

    // Launch options follow the launch reading and persist while disabled.
    auto* radius = dlg.findChild<QComboBox*>(QStringLiteral("launchRadiusCombo"));
    auto* spaceX = dlg.findChild<QCheckBox*>(QStringLiteral("option_SpaceXOnly"));
    auto* hideEmpty = dlg.findChild<QCheckBox*>(QStringLiteral("option_HideEmpty"));
    CHECK(radius && spaceX && hideEmpty);
    CHECK(radius->isEnabled() && radius->currentIndex() == 2);
    radius->setCurrentIndex(3);
    CHECK(cfg.launchRadius == 750);
    spaceX->click();
    CHECK(cfg.spaceXOnly);
    reading(LaunchBar)->click();
    CHECK(!cfg.launches);
    CHECK(!radius->isEnabled() && !spaceX->isEnabled() && !hideEmpty->isEnabled());
    CHECK(cfg.launchRadius == 750 && cfg.spaceXOnly);
    reading(LaunchBar)->click();
    CHECK(radius->isEnabled() && radius->currentIndex() == 3);

    // The single-slot grid allows one narrow lock; the next lock is rejected
    // with the legacy warning until the existing lock is released.
    cfg.setAllReadings(false);
    cfg.setReading(Cpu, true);
    cfg.setReading(Ram, true);
    cfg.setReading(LaunchBar, true);
    cfg.graph = false;
    cfg.meter = false;
    dlg.sync();
    auto* lockCpu = lock(Cpu);
    auto* lockRam = lock(Ram);
    auto* lockWeather = lock(Weather);
    CHECK(lockCpu && lockRam && lockWeather);
    CHECK(lockCpu->isEnabled() && lockRam->isEnabled());
    CHECK(!lockWeather->isEnabled());
    lockCpu->click();
    CHECK(cfg.locks[Cpu]);
    CHECK(warning->text().isEmpty());
    lockRam->click();
    CHECK(!cfg.locks[Ram]);
    CHECK(warning->text() == translated(cfg,
        L"No free slots. Unlock a reading or enlarge the grid."));
    lockCpu->click();
    CHECK(!cfg.locks[Cpu]);
    CHECK(warning->text().isEmpty());
    lockRam->click();
    CHECK(cfg.locks[Ram]);

    // Non-sensor rows (launch, music, meter, history) are lockable wide rows.
    auto* lockLaunch = lock(LaunchBar);
    CHECK(lockLaunch && lockLaunch->isEnabled());
    lockLaunch->click();
    CHECK(cfg.locks[LaunchBar]);

    // Explicit Default mode resets switches and locks.
    mode->setCurrentIndex(int(AllMode));
    CHECK(cfg.mode == AllMode);
    CHECK(!cfg.locks[Ram]);
    CHECK(cfg.on(Cpu) && cfg.on(Ram));

    // In-place retranslation updates tabs, reading labels and mode items.
    cfg.language = Language::German;
    dlg.sync();
    CHECK(tabs->tabText(0) == translated(cfg, L"General"));
    CHECK(tabs->tabText(1) == translated(cfg, L"Readings"));
    CHECK(mode->itemText(int(AllMode)) == translated(cfg, modes[AllMode]));
    CHECK(reading(Aircraft)->text() == translated(cfg, L"Flight grid"));
    CHECK(reading(Cpu)->text() == translated(cfg, L"CPU load"));
    CHECK(reading(Aircraft)->text() != QStringLiteral("Flight grid"));
    dlg.close();
    return true;
}

bool testSettingsDialogWidgetPageContract() {
    Config cfg;
    cfg.windowed = false;
    cfg.skin = Skin::Default;
    cfg.color = cfg.skinPrimary();
    cfg.screenSaver.skin = Skin::Quasar;
    cfg.screenSaver.color = cfg.screenSaver.skinPrimary();
    cfg.language = Language::English;
    const DisplayOptions saverBefore = cfg.screenSaver;

    const std::vector<Screen> screens = [] {
        Screen main;
        main.id = L"main";
        main.work = {0, 0, 1280, 720};
        main.dpi = 96;
        main.primary = true;
        Screen wall;
        wall.id = L"wall";
        wall.work = {1280, 0, 3200, 1080};
        wall.dpi = 96;
        return std::vector<Screen>{main, wall};
    }();
    CHECK(skins().size() > Skin::Quasar);

    int changes = 0;
    int widgetChanges = 0;
    int saverChanges = 0;
    int shuffleCalls = 0;
    SettingsDialog::Callbacks callbacks;
    callbacks.changed = [&] { ++changes; };
    callbacks.changedDisplay = [&](bool saverOnly) {
        ++changes;
        if (saverOnly) ++saverChanges;
        else ++widgetChanges;
    };
    callbacks.shuffleNow = [&] { ++shuffleCalls; };
    callbacks.screens = [&] { return screens; };

    SettingsDialog dlg(cfg, callbacks);
    dlg.show();
    auto* tabs = dlg.findChild<QTabWidget*>(QStringLiteral("settingsTabs"));
    CHECK(tabs && tabs->count() == 4);
    CHECK(dlg.findChild<QWidget*>(QStringLiteral("widgetPage")) != nullptr);
    CHECK(dlg.findChild<QWidget*>(QStringLiteral("saverPage")) != nullptr);
    CHECK(tabs->tabText(2) == translated(cfg, L"Widget"));
    CHECK(tabs->tabText(3) == translated(cfg, L"Screen Saver"));

    auto* widgetMode = dlg.findChild<QCheckBox*>(QStringLiteral("widgetModeCheck"));
    auto* colorButton = dlg.findChild<QPushButton*>(QStringLiteral("widgetColorButton"));
    auto* resetColorButton = dlg.findChild<QPushButton*>(QStringLiteral("widgetResetColorButton"));
    auto* brightness = dlg.findChild<QSlider*>(QStringLiteral("widgetBrightnessSlider"));
    auto* brightnessValue = dlg.findChild<QLabel*>(QStringLiteral("widgetBrightnessValue"));
    auto* monitor = dlg.findChild<QComboBox*>(QStringLiteral("widgetMonitorCombo"));
    auto* corner = dlg.findChild<QComboBox*>(QStringLiteral("widgetCornerCombo"));
    auto* scale = dlg.findChild<QComboBox*>(QStringLiteral("widgetScaleCombo"));
    auto* margin = dlg.findChild<QComboBox*>(QStringLiteral("widgetMarginCombo"));
    auto* columnsSlider = dlg.findChild<QSlider*>(QStringLiteral("widgetColumnsSlider"));
    auto* rowsSlider = dlg.findChild<QSlider*>(QStringLiteral("widgetRowsSlider"));
    auto* columnsValue = dlg.findChild<QLabel*>(QStringLiteral("widgetColumnsValue"));
    auto* rowsValue = dlg.findChild<QLabel*>(QStringLiteral("widgetRowsValue"));
    auto* switchPace = dlg.findChild<QComboBox*>(QStringLiteral("widgetSwitchCombo"));
    auto* shuffleNow = dlg.findChild<QPushButton*>(QStringLiteral("widgetShuffleNowButton"));
    auto* shuffle = dlg.findChild<QCheckBox*>(QStringLiteral("widgetShuffleCheck"));
    auto* animate = dlg.findChild<QCheckBox*>(QStringLiteral("widgetAnimateCheck"));
    auto* fullMap = dlg.findChild<QCheckBox*>(QStringLiteral("widgetFullMapCheck"));
    auto* highlights = dlg.findChild<QSpinBox*>(QStringLiteral("widgetMapHighlightsSpin"));
    auto* perReading = dlg.findChild<QLabel*>(QStringLiteral("widgetPerReadingLabel"));
    auto* skin = dlg.findChild<QComboBox*>(QStringLiteral("widgetSkinCombo"));
    CHECK(widgetMode && colorButton && resetColorButton && brightness &&
          brightnessValue && monitor && corner && scale && margin &&
          columnsSlider && rowsSlider && columnsValue && rowsValue &&
          switchPace && shuffleNow && shuffle && animate && fullMap &&
          highlights && perReading && skin);
    CHECK(dlg.findChild<QPushButton*>(QStringLiteral("widgetTestButton")) == nullptr);

    // Initial sync mirrors Config and the legacy widget layout rules.
    CHECK(widgetMode->isChecked());
    CHECK(!shuffle->isChecked());
    CHECK(shuffle->text() == QStringLiteral("Automatic shuffle"));
    CHECK(animate->isChecked());
    CHECK(!fullMap->isChecked());
    CHECK(brightness->minimum() == 20 && brightness->maximum() == 100);
    CHECK(brightness->value() == 100 && brightnessValue->text() == QStringLiteral("100%"));
    CHECK(monitor->count() == 3);
    CHECK(monitor->itemText(0) == QStringLiteral("Primary display"));
    CHECK(monitor->itemText(1) ==
          toQString(format(cfg.tr(L"Display %u   ·   %ld × %ld"),
                           1u, 1280L, 720L)));
    CHECK(monitor->currentIndex() == 0);
    CHECK(corner->count() == 4 && corner->currentIndex() == 0);
    CHECK(scale->currentIndex() == 4); // 125%
    CHECK(margin->count() == 25 && margin->currentIndex() == 4); // 20 px
    CHECK(columnsSlider->minimum() == 1 && columnsSlider->maximum() == maxGrid);
    CHECK(columnsSlider->value() == 1 && rowsSlider->value() == 1);
    CHECK(highlights->minimum() == 1 && highlights->maximum() == int(mapFeedLimit));
    CHECK(highlights->value() == int(mapHighlightLimit));
    CHECK(perReading->text() ==
          translated(cfg, L"Per reading") + QStringLiteral(" (1–64)"));
    auto gridLabel = [](int requested, int actual, int pixels) {
        if (requested == actual)
            return toQString(format(L"%d×  ·  %d px", actual, pixels));
        return toQString(format(L"%d× → %d× · %d px", requested, actual, pixels));
    };
    {
        const Grid grid = fitGrid(screens[0], cfg);
        CHECK(columnsValue->text() == gridLabel(cfg.columns, grid.columns, grid.width()));
        CHECK(rowsValue->text() == gridLabel(cfg.rows, grid.rows, grid.height()));
    }
    CHECK(skin->itemData(0).toInt() == int(Skin::Default));
    CHECK(skin->itemData(1).toInt() == int(Skin::Quasar));
    CHECK(skin->currentIndex() == 0);

    // Widget mode toggles the windowed-map flag (checked == widget mode).
    widgetMode->click();
    CHECK(cfg.windowed && !widgetMode->isChecked());
    widgetMode->click();
    CHECK(!cfg.windowed && widgetMode->isChecked());

    // Color reset follows the selected skin primary; brightness is live.
    cfg.color = rgb(1, 2, 3);
    dlg.sync();
    resetColorButton->click();
    CHECK(cfg.color == cfg.skinPrimary());
    brightness->setValue(63);
    CHECK(cfg.brightness == 63 && brightnessValue->text() == QStringLiteral("63%"));

    // Monitor selection resolves the configured display and updates the grid
    // readout using fitGrid() with requested-versus-actual clamping.
    monitor->setCurrentIndex(2);
    CHECK(cfg.monitor == L"wall");
    corner->setCurrentIndex(3);
    CHECK(cfg.corner == 3);
    scale->setCurrentIndex(3); // 110%
    CHECK(cfg.scale == 110);
    margin->setCurrentIndex(5);
    CHECK(cfg.margin == 25);
    columnsSlider->setValue(10);
    rowsSlider->setValue(2);
    CHECK(cfg.columns == 10 && cfg.rows == 2);
    {
        const Grid grid = fitGrid(screens[1], cfg);
        CHECK(columnsValue->text() == gridLabel(cfg.columns, grid.columns, grid.width()));
        CHECK(rowsValue->text() == gridLabel(cfg.rows, grid.rows, grid.height()));
    }

    // Pace, shuffle, animation, map and per-reading controls.
    switchPace->setCurrentIndex(6); // 45 s
    CHECK(cfg.switchSeconds == 45);
    shuffleNow->click();
    CHECK(shuffleCalls == 1 && !cfg.shuffle);
    shuffle->click();
    CHECK(cfg.shuffle && shuffle->isChecked());
    animate->click();
    CHECK(!cfg.animate && !animate->isChecked());
    fullMap->click();
    CHECK(cfg.fullMap && fullMap->isChecked());
    highlights->setValue(12);
    CHECK(cfg.mapHighlights == 12);
    highlights->setValue(64);
    CHECK(cfg.mapHighlights == 64);
    highlights->setValue(1);
    CHECK(cfg.mapHighlights == 1);

    // Selecting a skin resets the custom color to that skin's primary.
    cfg.color = rgb(9, 8, 7);
    dlg.sync();
    int polarIndex = -1;
    for (int i = 0; i < skin->count(); ++i)
        if (skin->itemData(i).toInt() == int(Skin::Polar)) polarIndex = i;
    CHECK(polarIndex >= 0);
    skin->setCurrentIndex(polarIndex);
    CHECK(cfg.skin == Skin::Polar);
    CHECK(cfg.color == cfg.skinPrimary());

    // Every Widget edit stayed desktop-only and reported saverOnly == false.
    CHECK(sameDisplayOptions(cfg.screenSaver, saverBefore));
    CHECK(widgetChanges > 0 && saverChanges == 0 && changes > 0);

    // In-place retranslation updates labels, buttons/checks and combo items.
    cfg.language = Language::Japanese;
    dlg.sync();
    const Config& jp = cfg;
    CHECK(tabs->tabText(0) == translated(jp, L"General"));
    CHECK(tabs->tabText(2) == translated(jp, L"Widget"));
    CHECK(tabs->tabText(3) == translated(jp, L"Screen Saver"));
    CHECK(widgetMode->text() == translated(jp, L"Widget mode"));
    CHECK(colorButton->text() == translated(jp, L"Choose color"));
    CHECK(resetColorButton->text() == translated(jp, L"Reset"));
    CHECK(shuffleNow->text() == translated(jp, L"Shuffle sections"));
    CHECK(shuffle->text() == translated(jp, L"Automatic shuffle"));
    CHECK(animate->text() == translated(jp, L"Fade between readings"));
    CHECK(fullMap->text() == translated(jp, L"Full size map"));
    CHECK(perReading->text() ==
          translated(jp, L"Per reading") + QStringLiteral(" (1–64)"));
    CHECK(corner->itemText(0) == translated(jp, L"Top left"));
    CHECK(monitor->itemText(0) == translated(jp, L"Primary display"));
    CHECK(monitor->itemText(1) ==
          toQString(format(jp.tr(L"Display %u   ·   %ld × %ld"),
                           1u, 1280L, 720L)));
    CHECK(switchPace->itemText(0) ==
          translated(jp, L"~4 s per shuffle (original)"));
    CHECK(switchPace->itemText(4) ==
          toQString(format(jp.tr(L"~%d s per shuffle"), 20)));
    CHECK(skin->itemText(0) ==
          translated(jp, skins()[Skin::Default].name.c_str()));

    dlg.close();
    return true;
}

bool testSettingsDialogSaverPageAndShellIntegration() {
    // Standalone saver page isolation: edits touch Config::screenSaver only.
    Config cfg;
    cfg.windowed = false;
    cfg.skin = Skin::Polar;
    cfg.color = cfg.skinPrimary();
    cfg.brightness = 80;
    cfg.scale = 110;
    cfg.switchSeconds = 30;
    cfg.shuffle = false;
    cfg.animate = true;
    cfg.fullMap = false;
    cfg.monitor = L"main";
    cfg.mapHighlights = 9;
    cfg.screenSaver.skin = Skin::Quasar;
    cfg.screenSaver.color = cfg.screenSaver.skinPrimary();
    cfg.screenSaver.brightness = 100;
    cfg.screenSaver.scale = defaultSaverScale;
    cfg.screenSaver.switchSeconds = defaultSwitchSeconds;
    cfg.screenSaver.shuffle = false;
    cfg.screenSaver.animate = true;
    cfg.screenSaver.fullMap = false;
    cfg.screenSaver.monitor.clear();
    cfg.screenSaver.mapHighlights = int(mapHighlightLimit);
    const DisplayOptions desktopBefore = static_cast<const DisplayOptions&>(cfg);
    CHECK(skins().size() > Skin::Quasar);

    const std::vector<Screen> screens = [] {
        Screen main;
        main.id = L"main";
        main.work = {0, 0, 1280, 720};
        main.dpi = 96;
        main.primary = true;
        Screen wall;
        wall.id = L"wall";
        wall.work = {1280, 0, 3200, 1080};
        wall.dpi = 96;
        return std::vector<Screen>{main, wall};
    }();

    int saverChanges = 0;
    int widgetChanges = 0;
    int testCalls = 0;
    SettingsDialog::Callbacks callbacks;
    callbacks.changedDisplay = [&](bool saverOnly) {
        if (saverOnly) ++saverChanges;
        else ++widgetChanges;
    };
    callbacks.testSaver = [&] { ++testCalls; };
    callbacks.screens = [&] { return screens; };

    SettingsDialog dlg(cfg, callbacks);
    dlg.show();
    auto* colorButton = dlg.findChild<QPushButton*>(QStringLiteral("saverColorButton"));
    auto* resetColorButton = dlg.findChild<QPushButton*>(QStringLiteral("saverResetColorButton"));
    auto* brightness = dlg.findChild<QSlider*>(QStringLiteral("saverBrightnessSlider"));
    auto* monitor = dlg.findChild<QComboBox*>(QStringLiteral("saverMonitorCombo"));
    auto* scale = dlg.findChild<QComboBox*>(QStringLiteral("saverScaleCombo"));
    auto* switchPace = dlg.findChild<QComboBox*>(QStringLiteral("saverSwitchCombo"));
    auto* shuffle = dlg.findChild<QCheckBox*>(QStringLiteral("saverShuffleCheck"));
    auto* animate = dlg.findChild<QCheckBox*>(QStringLiteral("saverAnimateCheck"));
    auto* fullMap = dlg.findChild<QCheckBox*>(QStringLiteral("saverFullMapCheck"));
    auto* highlights = dlg.findChild<QSpinBox*>(QStringLiteral("saverMapHighlightsSpin"));
    auto* perReading = dlg.findChild<QLabel*>(QStringLiteral("saverPerReadingLabel"));
    auto* skin = dlg.findChild<QComboBox*>(QStringLiteral("saverSkinCombo"));
    auto* testButton = dlg.findChild<QPushButton*>(QStringLiteral("saverTestButton"));
    CHECK(colorButton && resetColorButton && brightness && monitor && scale &&
          switchPace && shuffle && animate && fullMap && highlights &&
          perReading && skin && testButton);
    CHECK(shuffle->text() == QStringLiteral("Shuffle sections"));
    CHECK(monitor->count() == 3 && monitor->currentIndex() == 0);
    CHECK(brightness->value() == 100);
    CHECK(scale->currentIndex() == 6); // defaultSaverScale == 150% index 6
    CHECK(switchPace->currentIndex() == 4); // defaultSwitchSeconds == 20
    CHECK(skin->currentIndex() == 1); // Quasar follows Default
    CHECK(dlg.findChild<QComboBox*>(QStringLiteral("saverCornerCombo")) == nullptr);
    CHECK(dlg.findChild<QSlider*>(QStringLiteral("saverColumnsSlider")) == nullptr);
    CHECK(dlg.findChild<QCheckBox*>(QStringLiteral("saverModeCheck")) == nullptr);

    cfg.screenSaver.color = rgb(1, 2, 3);
    dlg.sync();
    resetColorButton->click();
    CHECK(cfg.screenSaver.color == cfg.screenSaver.skinPrimary());
    brightness->setValue(55);
    CHECK(cfg.screenSaver.brightness == 55 && cfg.brightness == 80);
    monitor->setCurrentIndex(2);
    CHECK(cfg.screenSaver.monitor == L"wall" && cfg.monitor == L"main");
    scale->setCurrentIndex(2); // 100%
    CHECK(cfg.screenSaver.scale == 100 && cfg.scale == 110);
    switchPace->setCurrentIndex(7); // 60 s
    CHECK(cfg.screenSaver.switchSeconds == 60 && cfg.switchSeconds == 30);
    shuffle->click();
    CHECK(cfg.screenSaver.shuffle && !cfg.shuffle);
    animate->click();
    CHECK(!cfg.screenSaver.animate && cfg.animate);
    fullMap->click();
    CHECK(cfg.screenSaver.fullMap && !cfg.fullMap);
    highlights->setValue(4);
    CHECK(cfg.screenSaver.mapHighlights == 4 && cfg.mapHighlights == 9);
    int defaultIndex = -1;
    for (int i = 0; i < skin->count(); ++i)
        if (skin->itemData(i).toInt() == int(Skin::Default)) defaultIndex = i;
    CHECK(defaultIndex >= 0);
    skin->setCurrentIndex(defaultIndex);
    CHECK(cfg.screenSaver.skin == Skin::Default);
    CHECK(cfg.screenSaver.color == cfg.screenSaver.skinPrimary());
    CHECK(sameDisplayOptions(static_cast<const DisplayOptions&>(cfg), desktopBefore));
    CHECK(saverChanges > 0 && widgetChanges == 0);

    testButton->click();
    CHECK(testCalls == 1);
    CHECK(sameDisplayOptions(static_cast<const DisplayOptions&>(cfg), desktopBefore));

    // Saver page retranslation keeps shared check/label/button semantics.
    cfg.language = Language::Japanese;
    dlg.sync();
    const Config& jp = cfg;
    CHECK(colorButton->text() == translated(jp, L"Choose color"));
    CHECK(resetColorButton->text() == translated(jp, L"Reset"));
    CHECK(shuffle->text() == translated(jp, L"Shuffle sections"));
    CHECK(animate->text() == translated(jp, L"Fade between readings"));
    CHECK(fullMap->text() == translated(jp, L"Full size map"));
    CHECK(perReading->text() ==
          translated(jp, L"Per reading") + QStringLiteral(" (1–64)"));
    CHECK(testButton->text() == translated(jp, L"Test"));
    CHECK(monitor->itemText(0) == translated(jp, L"Primary display"));
    CHECK(switchPace->itemText(0) ==
          translated(jp, L"~4 s per shuffle (original)"));
    dlg.close();

    // Shell integration: saver edits persist without reloading the desktop,
    // widget edits still live-apply placement, and Test opens the saver.
    const auto root = tempRoot("m5c-saver-shell");
    const auto profile = root / "profile.json";
    Config seed;
    seed.windowed = false;
    seed.corner = 0;
    seed.margin = 10;
    seed.scale = 100;
    seed.columns = 2;
    seed.rows = 2;
    seed.screenSaver.skin = Skin::Quasar;
    seed.screenSaver.brightness = 100;
    seed.screenSaver.scale = defaultSaverScale;
    seed.language = Language::English;
    seed.setAllReadings(false);
    seed.setReading(Cpu, true);
    seed.setReading(Clock, true);
    CHECK(saveConfig(profile.wstring(), seed));

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    controller.start(false, false, false, false, false);
    controller.openSettings();
    SettingsDialog* shellDlg = controller.settingsWindow();
    CHECK(shellDlg && shellDlg->isVisible());
    auto* saverBrightness = shellDlg->findChild<QSlider*>(QStringLiteral("saverBrightnessSlider"));
    auto* saverFullMap = shellDlg->findChild<QCheckBox*>(QStringLiteral("saverFullMapCheck"));
    auto* saverTest = shellDlg->findChild<QPushButton*>(QStringLiteral("saverTestButton"));
    auto* widgetCorner = shellDlg->findChild<QComboBox*>(QStringLiteral("widgetCornerCombo"));
    auto* widgetMargin = shellDlg->findChild<QComboBox*>(QStringLiteral("widgetMarginCombo"));
    CHECK(saverBrightness && saverFullMap && saverTest && widgetCorner && widgetMargin);

    const Config desktopBeforeShell = controller.config();
    const Rect work = screenWork();
    CHECK(work.right > work.left && work.bottom > work.top);
    auto overlayAtConfiguredAnchor = [&]() -> bool {
        const int width = controller.overlay()->width();
        const int height = controller.overlay()->height();
        if (width <= 0 || height <= 0) return false;
        const Rect dest = anchor(work, width, height, controller.config().corner,
                                 controller.config().margin);
        return controller.overlay()->x() == dest.left &&
               controller.overlay()->y() == dest.top;
    };
    CHECK(overlayAtConfiguredAnchor());
    const QPoint overlayPos = controller.overlay()->pos();

    saverBrightness->setValue(57);
    saverFullMap->click();
    CHECK(controller.config().screenSaver.brightness == 57);
    CHECK(controller.config().screenSaver.fullMap);
    CHECK(sameDisplayOptions(static_cast<const DisplayOptions&>(controller.config()),
                             static_cast<const DisplayOptions&>(desktopBeforeShell)));
    CHECK(controller.overlay()->pos() == overlayPos);
    CHECK(waitFor([&] {
        Config onDisk;
        return loadConfig(profile.wstring(), onDisk) &&
               onDisk.screenSaver.brightness == 57 &&
               onDisk.screenSaver.fullMap &&
               sameDisplayOptions(static_cast<const DisplayOptions&>(onDisk),
                                  static_cast<const DisplayOptions&>(desktopBeforeShell));
    }, 3000));

    widgetCorner->setCurrentIndex(1);
    widgetMargin->setCurrentIndex(6); // 30 px
    CHECK(controller.config().corner == 1 && controller.config().margin == 30);
    CHECK(overlayAtConfiguredAnchor());

    // Test opens the modeless saver; saver edits live-apply while it is open.
    saverTest->click();
    CHECK(controller.saverOpen());
    CHECK(controller.saverWindow() && controller.saverWindow()->isVisible());
    SaverWidget* saverWidget = controller.saverWidget();
    CHECK(saverWidget != nullptr);
    CHECK(waitFor([&] { return saverWidget->hasFrame(); }, 10000));
    CHECK(saverWidget->brightness() == 57);
    const quint64 framesBefore = saverWidget->frameCount();
    saverBrightness->setValue(61);
    CHECK(controller.config().screenSaver.brightness == 61);
    CHECK(waitFor([&] {
        return saverWidget->brightness() == 61 &&
               saverWidget->frameCount() > framesBefore;
    }, 10000));
    controller.closeSaver();
    CHECK(!controller.saverOpen());
    controller.saveNow();
    Config persisted;
    CHECK(loadConfig(profile.wstring(), persisted));
    CHECK(samePersistentConfig(controller.config(), persisted));
    CHECK(persisted.screenSaver.brightness == 61);
    CHECK(persisted.screenSaver.fullMap);
    CHECK(persisted.corner == 1 && persisted.margin == 30);

    controller.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testMapSearchPortableCore() {
    Config c;
    c.place = Place{L"Tokyo", 35.6895, 139.6917};
    c.setAllReadings(false);
    CHECK(search::fold(L"S\u00e3o-Paulo") == search::fold(L"sao paulo"));
    CHECK(search::cityQuery(L"  Mariposa CA ") == L"Mariposa, CA");
    CHECK(search::cityQuery(L"Paris, TX") == L"Paris, TX");
    CHECK(search::cityQuery(L"95338") == L"95338");
    CHECK(search::cityQuery(L"UAL123").empty());
    CHECK(search::cityQuery(L"33.5, -117.2").empty());
    CHECK(search::lookup(L"Princess", c).type == Count);
    CHECK(search::catalog(L"Princess", c).empty());

    c.setReading(Marine, true);
    auto shipQuery = search::lookup(L"Princess", c);
    CHECK(shipQuery.type == Marine && !shipQuery.path.empty());
    CHECK(shipQuery.path.find(L"mmsi=") != wstring::npos);
    auto liners = search::catalog(L"Princess", c);
    CHECK(!liners.empty() && liners.front().kind == search::Catalog);

    search::Atlas atlas;
    search::addPlaces(atlas, c.place);
    CHECK(!atlas.empty());
    auto places = search::localPlaces(atlas, c.place, L"tokyo");
    CHECK(!places.empty() && places.front().kind == search::City && places.front().miles < 1);
    auto vessels = search::localPlaces(atlas, c.place, L"KLAX");
    bool hasAirport = false;
    for (const auto& r : vessels) hasAirport |= r.kind == search::Airport;
    CHECK(hasAirport);

    c.setAllReadings(false);
    c.setReading(Aircraft, true);
    CHECK(search::lookup(L"UAL 123", c).path == L"/v2/callsign/UAL123");
    CHECK(search::lookup(L"N31114", c).path == L"/v2/reg/N31114");
    const auto utc = utcSeconds();
    const std::string flight =
        R"({"ac":[{"flight":"UAL123","hex":"abc123","lat":33.5,"lon":-118.1,"seen_pos":1,"r":"N1234","alt_baro":12300}]})";
    auto reply = search::decode(Aircraft, flight, c, utc);
    CHECK(reply.results.size() == 1 && reply.results[0].key.type == Aircraft);
    CHECK(std::abs(reply.results[0].place.lat - 33.5) < 0.001);
    CHECK(std::abs(reply.results[0].place.lon + 118.1) < 0.001);
    return true;
}

} // namespace

int main() {
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    int argc = 0;
    char** argv = nullptr;
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);

    struct Case { const char* name; bool (*run)(); };
    const Case cases[] = {
        {"overlay_placement_and_config", testOverlayPlacementAndConfigRoundTrip},
        {"legacy_profile_round_trip_qt_contract",
         testLegacyProfileRoundTripThroughQtController},
        {"settings_live_apply_and_persistence_contract",
         testSettingsLiveApplyAndPersistenceContract},
        {"settings_dialog_general_page_contract",
         testSettingsDialogGeneralPageContract},
        {"settings_dialog_readings_page_contract",
         testSettingsDialogReadingsPageContract},
        {"settings_dialog_widget_page_contract",
         testSettingsDialogWidgetPageContract},
        {"settings_dialog_saver_page_and_shell_integration",
         testSettingsDialogSaverPageAndShellIntegration},
        {"map_canvas_persistent_render_and_config", testMapCanvasPersistentRenderAndConfig},
        {"map_window_shell_controls_and_sidebar_contract",
         testMapWindowShellControlsAndSidebarContract},
        {"map_shell_navigation_selection_and_placement_contract",
         testMapShellNavigationSelectionAndPlacementContract},
        {"parent_directories_on_save", testParentDirectoriesCreatedOnSave},
        {"single_instance_ipc_and_quit", testSingleInstanceIpcAndQuit},
        {"qt_paths_and_xdg_locations", testQtPathsAndXdgLocations},
        {"qt_http_client_transport", testQtHttpClientTransport},
        {"shell_weather_fetch_and_cache", testShellWeatherFetchAndCache},
        {"saver_snapshot_isolation", testSaverSnapshotIsolation},
        {"saver_worker_render_handoff_reopen", testSaverWorkerRenderHandoffAndReopen},
        {"saver_worker_cancellation_join", testSaverWorkerCancellationAndJoin},
        {"saver_worker_fullmap_pacing", testSaverWorkerFullMapPacing},
        {"saver_widget_presentation_motion_pacing",
         testSaverWidgetPresentationMotionAndPacing},
        {"saver_shell_integration_regressions",
         testSaverShellIntegrationAndRegressions},
        {"saver_close_restores_placement_and_normal_state",
         testSaverCloseRestoresPlacementAndNormalState},
        {"map_search_portable_core", testMapSearchPortableCore},
    };
    int passed = 0;
    for (const auto& item : cases) {
        const bool ok = item.run();
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << item.name << std::endl;
        if (!ok) return 1;
        ++passed;
    }
    std::cout << passed << "/" << int(std::size(cases)) << " Qt shell tests passed." << std::endl;
    return 0;
}
