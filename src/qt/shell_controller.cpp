#include "shell_controller.hpp"
#include "map_canvas.hpp"
#include "overlay_widget.hpp"
#include "map_window.hpp"
#include "settings_dialog.hpp"
#include "qt_util.hpp"
#include "saver_window.hpp"
#include "screensaver_widget.hpp"
#include "screensaver_worker.hpp"

#include "instruments.hpp"
#include "platform/platform.hpp"

#include <QAction>
#include <QApplication>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QScreen>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace hud::qt {
namespace {

void updateClocks(Model& model, const Config& config, Tick utc) {
    // clocks() appends WorldTime rows; replace its entries instead of growing
    // the map forever. No other feeds are populated by the M2 placeholder.
    static const Metric clockReadings[] = {
        Zulu, GpsWeek, Julian, Sidereal, Position, Locator, Antipode, Declination, WorldTime
    };
    for (Metric id : clockReadings) model.instruments.erase(id);
    clocks(model.instruments, config, utc);
}

Rect toRect(const QRect& r) {
    Rect out;
    out.left = r.left();
    out.top = r.top();
    out.right = r.left() + r.width();
    out.bottom = r.top() + r.height();
    return out;
}

template<class T>
bool readyFuture(std::future<T>& future) {
    return future.valid() &&
           future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

QString aboutCredits(const Config& config) {
    QString text;
    text += QStringLiteral("NORAD@home   /   1.30.0   /   ZIPFX\n");
    text += QStringLiteral("Independent project. No affiliation with or endorsement by NORAD.\n");
    text += QStringLiteral("github.com/ChrisToumanian/norad-at-home\n\n");
    text += QStringLiteral("FairGazette · GDACS · NASA EONET · Caltrans · DriveBC · IMF PortWatch · World Bank\n");
    text += translated(config, L"Weather by Open-Meteo.com") + QStringLiteral("  ·  CC BY 4.0\n");
    text += QStringLiteral("Power plants · WRI et al. 2021 · reduced Global Power Plant Database · CC BY 4.0\n");
    text += translated(config, L"City data by GeoNames") + QStringLiteral("  ·  geonames.org  ·  selected, ranked and tiled\n");
    text += QStringLiteral("CC BY 4.0  ·  creativecommons.org/licenses/by/4.0/\n");
    text += QStringLiteral("Coastlines  ·  Natural Earth  ·  naturalearthdata.com\n");
    text += QStringLiteral("Launch Library 2  ·  The Space Devs  ·  thespacedevs.com\n");
    text += QStringLiteral("CelesTrak  ·  celestrak.org  ·  SGP4  ·  github.com/aholinch/sgp4\n");
    text += translated(config, L"Public IP") + QStringLiteral("  ·  ipify.org\n");
    text += QStringLiteral("Astronomy Engine  ·  Don Cross  ·  github.com/cosinekitty/astronomy\n");
    text += QStringLiteral("Sky catalog  ·  D3-Celestial  ·  © 2015 Olaf Frohn  ·  BSD-3-Clause\n");
    text += QStringLiteral("HearHam  ·  OurAirports  ·  GeoNames CC BY 4.0  ·  Natural Earth\n");
    text += QStringLiteral("NOAA  ·  NASA  ·  USGS  ·  NIFC WFIGS  ·  RainViewer  ·  CAMS / Open-Meteo\n");
    text += QStringLiteral("TeleGeography  ·  submarinecablemap.com  ·  IODA  ·  CAISO\n");
    text += QStringLiteral("FAA TFR  ·  tfr.faa.gov  ·  APRS World  ·  aprs.world  ·  Wikidata CC0\n");
    text += QStringLiteral("OpenFreeMap  ·  © OpenMapTiles  ·  © OpenStreetMap contributors  ·  openstreetmap.org/copyright\n");
    text += QStringLiteral("Terrain  ·  Mapzen  ·  SRTM, GMTED, NED and ETOPO1  ·  registry.opendata.aws/terrain-tiles/\n");
    text += QStringLiteral("Sea routes  ·  Eurostat / ORNL  ·  EUPL 1.2  ·  github.com/eurostat/searoute\n");
    text += QStringLiteral("Additional sources and licenses in INSTRUMENTS.md\n");
    text += QStringLiteral("Open Waters AIS  ·  openwaters.io/ais/  ·  Data: AISHub contributors  ·  www.aishub.net\n");
    text += QStringLiteral("adsb.lol  ·  ODbL 1.0  ·  opendatacommons.org/licenses/odbl/1-0/");
    return text;
}

} // namespace

ShellController::ShellController(QObject* parent) : QObject(parent) {}

ShellController::~ShellController() {
    if (tickTimer_) tickTimer_->stop();
    if (saveTimer_) saveTimer_->stop();
    closeSaver();
    stopSaverWorker();
    delete saverWindow_;
    saverWindow_ = nullptr;
    saverWidget_ = nullptr;
    delete overlay_;
    overlay_ = nullptr;
    delete mapWindow_;
    mapWindow_ = nullptr;
    delete settingsWindow_;
    settingsWindow_ = nullptr;
    // The tray icon and its context menu otherwise outlive the shell windows;
    // menu animations can then still be active during QApplication teardown.
    delete tray_;
    tray_ = nullptr;
    delete menu_;
    menu_ = nullptr;
}

bool ShellController::initialize(const QString& configPath, bool explicitConfig) {
    explicitConfig_ = explicitConfig;
    customConfigPath_ = configPath;
    if (explicitConfig_) {
        configPath_ = configPath;
        const auto wide = toWString(configPath_);
        restorePreferences(wide, wide, config_);
    } else {
        const auto local = settingsPath(true);
        const auto portable = settingsPath(false);
        const auto chosen = restorePreferences(portable, local, config_);
        configPath_ = toQString(chosen);
    }
    if (configPath_.isEmpty()) configPath_ = toQString(settingsPath(true));
    {
        const auto profile = toWString(configPath_);
        if (!profile.empty()) {
            const auto slash = profile.find_last_of(L"/\\");
            const auto dot = profile.find_last_of(L'.');
            const bool hasExtension = dot != wstring::npos &&
                (slash == wstring::npos || dot > slash);
            const auto prefix = hasExtension ? profile.substr(0, dot) : profile;
            weatherPath_ = toQString(prefix + L".weather.json");
            orbitPath_ = prefix + L".satellites.csv";
        } else if (const auto dir = paths()->configDir(); !dir.empty()) {
            weatherPath_ = toQString(dir + L"/norad-at-home.weather.json");
            orbitPath_ = dir + L"/norad-at-home.satellites.csv";
        }
        const auto local = settingsPath(true);
        if (!local.empty()) {
            const auto slash = local.find_last_of(L"/\\");
            if (slash != wstring::npos) flightLedger_ = local.substr(0, slash + 1) + L"norad-at-home.flight-budget";
        }
        weatherPlace_ = config_.place;
        weather_.load(toWString(weatherPath_), weatherPlace_, utcSeconds());
    }

    wasWindowed_ = config_.windowed;
    activeMask_ = config_.active().mask;
    activeMode_ = config_.active().mode;
    activeMusic_ = config_.active().nowPlaying;
    hidden_ = false;
    mapOpen_ = false;
    beforeMapHidden_ = false;
    mapSelection_ = MapSelectionState{};
    mapSelectionValid_ = false;
    dirty_ = false;

    ensurePlaceholderWindows();
    overlay_ = new OverlayWidget();
    buildTray();

    tickTimer_ = new QTimer(this);
    tickTimer_->setInterval(1000);
    connect(tickTimer_, &QTimer::timeout, this, [this] {
        updateModel(true, false);
    });

    saveTimer_ = new QTimer(this);
    saveTimer_->setSingleShot(true);
    saveTimer_->setInterval(400);
    connect(saveTimer_, &QTimer::timeout, this, [this] { saveNow(); });

    auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (gui) {
        auto watchScreen = [this](QScreen* screen) {
            if (!screen) return;
            connect(screen, &QScreen::geometryChanged, this, [this](const QRect&) { placeOverlay(); });
            connect(screen, &QScreen::availableGeometryChanged, this, [this](const QRect&) { placeOverlay(); });
        };
        for (QScreen* screen : gui->screens()) watchScreen(screen);
        connect(gui, &QGuiApplication::screenAdded, this, [this, watchScreen](QScreen* screen) {
            watchScreen(screen);
            placeOverlay();
        });
        connect(gui, &QGuiApplication::screenRemoved, this, [this](QScreen*) { placeOverlay(); });
        connect(gui, &QGuiApplication::primaryScreenChanged, this, [this](QScreen*) { placeOverlay(); });
    }
    return true;
}

void ShellController::buildTray() {
    menu_ = new QMenu();
    connect(menu_, &QMenu::aboutToShow, this, [this] { refreshTrayMenu(); });

    auto addAction = [this](const QString& text, std::function<void()> fn) {
        QAction* action = menu_->addAction(text);
        connect(action, &QAction::triggered, this, [fn = std::move(fn)] { fn(); });
        return action;
    };

    mapAction_ = addAction(translated(config_, L"Map window"), [this] { openMap(); });
    settingsAction_ = addAction(translated(config_, L"&Settings…"), [this] { openSettings(); });
    saverAction_ = addAction(translated(config_, L"Screensaver"), [this] { openScreensaverPlaceholder(); });

    modeMenu_ = menu_->addMenu(translated(config_, L"Operating mode"));
    modeActions_.clear();
    for (int i = 0; i < ModeCount; ++i) {
        QAction* action = modeMenu_->addAction(translated(config_, modes[i]));
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, i] { setMode(i); });
        modeActions_.append(action);
    }

    cornerMenu_ = menu_->addMenu(translated(config_, L"&Corner"));
    cornerActions_.clear();
    for (int i = 0; i < 4; ++i) {
        QAction* action = cornerMenu_->addAction(translated(config_, corners[i]));
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, i] { setCorner(i); });
        cornerActions_.append(action);
    }

    widgetSeparator_ = menu_->addSeparator();
    holdAction_ = addAction(translated(config_, L"&Hold layout"), [this] { holdOrResume(); });
    nextAction_ = addAction(translated(config_, L"&Next reading"), [this] { nextReading(); });
    hideAction_ = addAction(translated(config_, L"H&ide HUD"), [this] { toggleHud(); });
    menu_->addSeparator();
    aboutAction_ = addAction(translated(config_, L"&About && credits"), [this] { openAbout(); });
    quitAction_ = addAction(translated(config_, L"&Quit"), [this] { quit(); });

    tray_ = new QSystemTrayIcon(this);
    QIcon icon(QStringLiteral(":/norad/hud.ico"));
    if (icon.isNull() || icon.availableSizes().isEmpty()) {
        icon = QApplication::style()->standardIcon(QStyle::SP_ComputerIcon);
    }
    tray_->setIcon(icon);
    tray_->setContextMenu(menu_);
    updateTrayTooltip();
    trayAvailable_ = QSystemTrayIcon::isSystemTrayAvailable();
    if (trayAvailable_) {
        tray_->show();
        connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                if (config_.windowed) openMap();
                else openSettings();
            }
        });
    }
    refreshTrayMenu();
}

void ShellController::ensurePlaceholderWindows() {
    if (!mapWindow_) {
        MapWindow::Callbacks callbacks;
        callbacks.changed = [this] { change(); };
        callbacks.saveWindow = [this] { requestSave(); };
        callbacks.close = [this] { closeMap(); };
        callbacks.widgetMode = [this] { toggleWidgetMode(); };
        callbacks.openSettings = [this] { openSettings(); };
        callbacks.openSaver = [this] { openScreensaverPlaceholder(); };
        callbacks.quit = [this] { quit(); };
        callbacks.recenter = [this] { recenterMap(); };
        callbacks.zoom = [this](double steps) { zoomMap(steps); };
        callbacks.panBy = [this](double east, double north) { panMapBy(east, north); };
        callbacks.select = [this](const MapKey& key) { selectMap(key); };
        callbacks.focusRequested = [this](Metric metric, bool toggle) {
            mapFocusRequested(metric, toggle);
        };
        callbacks.setMode = [this](int index) { setMode(index); };
        mapWindow_ = new MapWindow(config_, std::move(callbacks));
        if (mapWindow_->mapCanvas()) {
            mapWindow_->mapCanvas()->setOnResize([this] {
                if (mapOpen_) updateMap();
            });
        }
    }
    if (!settingsWindow_) {
        SettingsDialog::Callbacks callbacks;
        callbacks.changed = [this] { change(); };
        callbacks.changedDisplay = [this](bool saverOnly) { change(saverOnly); };
        callbacks.shuffleNow = [this] {
            if (saverOpen_) {
                model_.shuffleOnce(config_.saverView());
                submitSaverFrame();
            } else if (mapOpen_) {
                model_.shuffleOnce(mapConfig());
                updateModel(false, false);
            } else {
                model_.shuffleOnce(config_.active());
                refreshOverlay();
            }
        };
        callbacks.testSaver = [this] { openScreensaverPlaceholder(); };
        callbacks.showHud = [this] { showHud(); };
        callbacks.openMap = [this] { openMap(); };
        callbacks.openAbout = [this] { openAbout(); };
        callbacks.screens = [this] { return enumerateScreens(); };
        settingsWindow_ = new SettingsDialog(config_, std::move(callbacks));
    }
    ensureSaverWindow();
}

void ShellController::ensureSaverWindow() {
    if (saverWindow_) return;
    saverWindow_ = new SaverWindow();
    saverWidget_ = saverWindow_->saverWidget();
    saverWindow_->onClose = [this] { closeSaver(); };
    saverWindow_->onResize = [this](int width, int height) {
        handleSaverResize(width, height);
    };
}

std::vector<Screen> ShellController::enumerateScreens() const {
    std::vector<Screen> out;
    auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (!gui) return out;
    QScreen* primary = gui->primaryScreen();
    QList<QScreen*> ordered;
    if (primary) ordered.append(primary);
    for (QScreen* screen : gui->screens()) {
        if (screen && screen != primary) ordered.append(screen);
    }
    int fallbackIndex = 0;
    for (QScreen* screen : ordered) {
        Screen item;
        item.id = toWString(screen->name());
        if (item.id.empty()) item.id = toWString(QStringLiteral("display-%1").arg(++fallbackIndex));
        // Qt works in device-independent pixels and scales windows per DPR.
        // Feed those DIPs to fitGrid/anchor with dpi=96 so legacy 96-DPI
        // margins and 320-unit panels keep the same visual proportions.
        const QRect area = screen->availableGeometry();
        item.work = toRect(area);
        item.dpi = 96;
        item.primary = (screen == primary);
        out.push_back(item);
    }
    return out;
}

Screen ShellController::targetScreen() const {
    const auto list = enumerateScreens();
    if (list.empty()) return {};
    for (const auto& item : list) {
        if (!config_.monitor.empty() && item.id == config_.monitor) return item;
    }
    return list.front();
}

void ShellController::placeOverlay() {
    if (!overlay_ || saverOpen_) return;
    const auto platform = QGuiApplication::platformName();
    if (platform.startsWith(QLatin1String("wayland")) && !waylandNoticeLogged_) {
        waylandNoticeLogged_ = true;
        qWarning().noquote()
            << "NORAD@home: Wayland compositors do not let clients position top-level overlays; "
               "corner/margin placement and click-through are best-effort. "
               "Run with QT_QPA_PLATFORM=xcb (XWayland) for X11-style positioning.";
    }
    const Screen target = targetScreen();
    if (target.work.right <= target.work.left || target.work.bottom <= target.work.top) return;
    displayId_ = toQString(target.id);
    const Config active = config_.active();
    Grid grid = fitGrid(target, config_);
    if (grid.columns <= 0 || grid.rows <= 0) return;
    if (model_.layout.grid.columns == grid.columns && model_.layout.grid.rows == grid.rows) {
        grid.stacks = model_.layout.grid.stacks;
    }
    model_.layout.grid = grid;
    model_.arrange(active);
    model_.layout.grid.pack(model_, active);
    const int width = model_.layout.grid.width();
    int height = model_.layout.grid.visibleHeight();
    if (height <= 0) height = model_.layout.grid.height();
    if (width <= 0 || height <= 0) return;
    const int edgeMargin = int((static_cast<long long>(config_.margin) * target.dpi + 48) / 96);
    const Rect dest = anchor(target.work, width, height, config_.corner, edgeMargin);
    overlay_->setGeometry(dest.left, dest.top, width, height);
    refreshOverlay();
}

void ShellController::refreshOverlay() {
    if (!overlay_ || saverOpen_) return;
    const Tick utc = utcSeconds();
    if (overlay_->renderFrame(model_, config_, utc)) {
        // Surface::render packs its own grid; use the presented size so the
        // overlay crop follows strip rotation and collapse exactly.
        const int width = overlay_->frameWidth();
        const int height = overlay_->frameHeight();
        if (width > 0 && height > 0 && overlay_->size() != QSize(width, height)) {
            const Screen target = targetScreen();
            const int edgeMargin = target.work.right > target.work.left
                ? int((static_cast<long long>(config_.margin) * target.dpi + 48) / 96)
                : 0;
            const Rect dest = anchor(target.work, width, height, config_.corner, edgeMargin);
            overlay_->setGeometry(dest.left, dest.top, width, height);
        }
        return;
    }
    PlaceholderFrame frame;
    frame.model = &model_;
    frame.config = &config_;
    frame.skin = &config_.selectedSkin();
    frame.utc = utc;
    frame.columns = std::max(1, model_.layout.grid.columns);
    frame.rows = std::max(1, model_.layout.grid.rows);
    overlay_->setPlaceholder(frame);
}

Config ShellController::mapConfig() {
    if (!mapSelectionValid_) {
        mapSelection_ = MapSelectionState{};
        mapSelection_.window = true;
        mapSelection_.home = config_.place;
        mapSelection_.density = config_.windowDensity;
        mapSelection_.minutes = config_.windowMinutes;
        mapAlertFilter_ = config_.alertsOnly;
        mapSelectionValid_ = true;
    }
    MapCanvas* canvas = mapWindow_ ? mapWindow_->mapCanvas() : nullptr;
    // Mirror legacy MapWindow::refresh() selection/focus invalidation.
    if (mapAlertFilter_ != config_.alertsOnly) {
        mapAlertFilter_ = config_.alertsOnly;
        if (canvas && canvas->selection().type != Parks &&
            canvas->selection().type != Count) {
            canvas->setSelection(hud::MapKey{});
        }
    }
    // The map window follows the configured home location, but a feed/config
    // edit must not silently keep an old panned origin or disabled focus.
    if (mapSelection_.home.name != config_.place.name ||
        mapSelection_.home.lat != config_.place.lat ||
        mapSelection_.home.lon != config_.place.lon) {
        mapSelection_.home = config_.place;
        mapSelection_.location = {};
        mapSelection_.newsTown = {};
        mapSelection_.radius = ManualMap::homeRadius;
        if (canvas) canvas->setSelection(hud::MapKey{});
    }
    if (mapSelection_.focus != Count &&
        (!mapSelectionSupports(mapSelection_.focus) ||
         !config_.readingOn(mapSelection_.focus))) {
        mapSelection_.focus = Count;
    }
    if (canvas) {
        const MapKey& selected = canvas->selection();
        if (selected.type != Count &&
            (!config_.readingOn(selected.type) ||
             (mapSelection_.focus != Count && selected.type != mapSelection_.focus))) {
            canvas->setSelection(hud::MapKey{});
        }
    }
    MapSelectionState state = mapSelection_;
    state.window = true;
    state.density = config_.windowDensity;
    state.minutes = config_.windowMinutes;
    if (canvas) state.plotAspect = canvas->prepare(state);
    mapSelection_.plotAspect = state.plotAspect;
    return mapSelection(config_, state);
}

void ShellController::updateMap() {
    if (saverOpen_ || !mapOpen_ || !mapWindow_ || !mapWindow_->mapCanvas()) return;
    const Config selected = mapConfig();
    MapSelectionState state = mapSelection_;
    state.window = true;
    state.density = config_.windowDensity;
    state.minutes = config_.windowMinutes;
    mapWindow_->mapCanvas()->showSnapshot(model_, selected, state, utcSeconds());
}

void ShellController::mapFocusRequested(Metric requested, bool toggle) {
    if (!mapSelectionValid_) mapConfig();
    Metric next = requested;
    if (toggle && requested != Count && mapSelection_.focus == requested) next = Count;
    bool turnedOn = false;
    if (next != Count && !config_.readingOn(next)) {
        config_.setReading(next, true);
        turnedOn = true;
    }
    mapSelection_.focus = next;
    if (mapWindow_ && mapWindow_->mapCanvas() && (toggle || requested != Count))
        mapWindow_->mapCanvas()->setSelection(hud::MapKey{});
    if (turnedOn) {
        change();
        return;
    }
    updateModel(false, false);
    refreshPlaceholderWindows();
    refreshTrayMenu();
    updateOverlayVisibility();
}

void ShellController::zoomMap(double steps) {
    if (!mapSelectionValid_) mapConfig();
    const MapCanvas* canvas = mapWindow_ ? mapWindow_->mapCanvas() : nullptr;
    if (!canvas || steps == 0.0) return;
    const auto& view = canvas->view();
    const RECT plot = canvas->picks().plot;
    const double plotW = plot.right > plot.left ? plot.right - plot.left : view.mapWidth;
    const double plotH = plot.bottom > plot.top ? plot.bottom - plot.top : view.mapHeight;
    const double limit = ManualMap::limit(plotW, plotH);
    mapSelection_.radius = std::clamp(mapSelection_.radius * std::pow(1.25, -steps),
                                      1.0, std::clamp(limit, 1.0, 2000.0));
    updateModel(false, false);
    refreshPlaceholderWindows();
}

void ShellController::panMapBy(double eastMiles, double northMiles) {
    if (!mapSelectionValid_) mapConfig();
    const Place origin = mapSelection_.location.valid() ? mapSelection_.location
                                                        : config_.place;
    if (!origin.valid()) return;
    mapSelection_.location = offsetPlace(origin, eastMiles, northMiles);
    updateModel(false, false);
    refreshPlaceholderWindows();
}

void ShellController::selectMap(const hud::MapKey& key) {
    if (!mapWindow_ || !mapWindow_->mapCanvas()) return;
    MapCanvas* canvas = mapWindow_->mapCanvas();
    const hud::MapKey next = (!(canvas->selection() == key) && key.type != Count)
                            ? key : hud::MapKey{};
    canvas->setSelection(next);
    if (mapOpen_) updateMap();
    else canvas->update();
    refreshPlaceholderWindows();
}

void ShellController::recenterMap() {
    if (!mapSelectionValid_) mapConfig();
    mapSelection_.location = {};
    mapSelection_.newsTown = {};
    mapSelection_.radius = ManualMap::homeRadius;
    if (mapWindow_ && mapWindow_->mapCanvas())
        mapWindow_->mapCanvas()->setSelection(hud::MapKey{});
    updateModel(false, false);
    refreshPlaceholderWindows();
}

void ShellController::resetMapViewState() {
    if (!mapSelectionValid_) {
        mapSelection_ = MapSelectionState{};
        mapSelection_.window = true;
        mapSelectionValid_ = true;
    }
    mapSelection_.home = config_.place;
    mapSelection_.location = {};
    mapSelection_.newsTown = {};
    mapSelection_.radius = ManualMap::homeRadius;
    mapSelection_.focus = Count;
    mapSelection_.density = config_.windowDensity;
    mapSelection_.minutes = config_.windowMinutes;
    mapAlertFilter_ = config_.alertsOnly;
    if (mapWindow_ && mapWindow_->mapCanvas())
        mapWindow_->mapCanvas()->setSelection(hud::MapKey{});
}

void ShellController::pollSample(const Config& active, Tick now) {
    (void)now;
    if (readyFuture(sampleTask_)) {
        try {
            latestSample_ = sampleTask_.get();
            haveSample_ = true;
        } catch (...) {
            sampleTask_ = {};
        }
    }
    if (!hidden_ && active.anyReading() && !sampleTask_.valid()) {
        const unsigned mask = active.mask;
        const wstring monitor = toWString(displayId_);
        const bool music = active.nowPlaying;
        sampleTask_ = std::async(std::launch::async, [this, mask, monitor, music] {
            return sampler_.poll(mask, monitor, false, music);
        });
    }
}

void ShellController::updateLaunch(const Config& active, Tick now) {
    if (readyFuture(launchTask_)) {
        try {
            launchTracker_.accept(launchTask_.get(), now);
        } catch (...) {
            launchTask_ = {};
        }
    }
    if (active.launches && !launchTask_.valid() && now >= launchTracker_.refreshAt && !hidden_) {
        launchTracker_.refreshAt = now + LaunchTracker::hour;
        launchTask_ = std::async(std::launch::async, fetchLaunches, false);
    }
}

void ShellController::updateTraffic(const Config& active, Tick now, Tick utc) {
    const Place center = active.place;
    auto& air = model_.air;
    if (!active.browsingMap || !air.center.valid()) air.select(center, active.governmentAircraftOnly);
    else air.select(air.center, active.governmentAircraftOnly);
    if (readyFuture(aircraftTask_)) {
        try {
            auto result = aircraftTask_.get();
            if (result.retrySeconds && !flightLedger_.empty())
                flightAllowance(flightLedger_, utcSeconds(), result.retrySeconds);
            if (active.browsingMap && result.ok)
                air.select(aircraftRequest_, active.governmentAircraftOnly);
            air.accept(std::move(result), aircraftRequest_, now);
        } catch (...) {
            aircraftTask_ = {};
        }
    }
    const bool airWanted = active.on(Aircraft) || active.on(AirEmergency);
    const bool full = active.browsingMap;
    const bool airVisible = !hidden_ && (active.on(AirEmergency) || (active.on(Aircraft) &&
        (full || board_.demand[Aircraft] || model_.layout.shows(Aircraft))));
    if (airWanted) {
        bool changedArea = full && !flightSweep_.matches(active) && !flightLedger_.empty() &&
            now >= air.blockedUntil && now + FlightGrid::interval >= air.refreshAt + FlightGrid::areaPoll;
        bool periodicAir = full && air.feed.ok && !flightLedger_.empty() && now >= air.blockedUntil &&
            now + FlightGrid::interval >= air.refreshAt + FlightGrid::windowPoll;
        bool widen = full && airVisible && air.matches(center) && !regionalRequest_ && air.feed.ok &&
            air.feed.mapPlanes.size() < FlightGrid::limit && !flightLedger_.empty() &&
            now >= air.blockedUntil && now + FlightGrid::interval >= air.refreshAt + FlightGrid::burst;
        if (!aircraftTask_.valid() && now >= nextFlightRequest_ &&
            (changedArea || periodicAir || widen || air.due(now, airVisible, false))) {
            Tick wait = flightLedger_.empty() ? 0 : flightAllowance(flightLedger_, utcSeconds());
            nextFlightRequest_ = now + wait * 1000;
            if (!wait) {
                int requestedDensity = full && localNewsMiles(active) > 250 ? maxDensity : active.windowDensity;
                int reach = FlightGrid::regionalReach(requestedDensity);
                aircraftRequest_ = full ? flightSweep_.next(active, Aircraft, reach) : air.center;
                regionalRequest_ = full;
                aircraftTask_ = std::async(std::launch::async, fetchMapAircraft,
                    aircraftRequest_, regionalRequest_, full ? requestedDensity : 0);
            }
        }
    }

    auto& sea = model_.marine;
    if (!active.browsingMap || !sea.center.valid()) sea.select(center, active.hideStationary);
    else sea.select(sea.center, active.hideStationary);
    marineChanged_ = false;
    if (readyFuture(marineTask_)) {
        try {
            auto result = marineTask_.get();
            if (active.browsingMap && result.ok)
                sea.select(marineRequest_, active.hideStationary);
            sea.accept(std::move(result), marineRequest_, now);
            if (sea.center.lat == marineRequest_.lat && sea.center.lon == marineRequest_.lon)
                marineChanged_ = true;
        } catch (...) {
            marineTask_ = {};
        }
    }
    const bool showShips = active.on(Marine) && !hidden_ &&
        (full || board_.demand[Marine] || model_.layout.shows(Marine));
    const size_t shipLimit = full ? maxDensity : mapFeedLimit;
    liners_.update(sea, now, showShips, marineChanged_, shipLimit);
    if (active.on(Marine)) {
        bool changed = !vesselSweep_.matches(active);
        bool windowDue = full && showShips && now >= sea.blockedUntil && (changed || sea.feed.ok) &&
            now + MarineGrid::interval >= sea.refreshAt + (changed ? MarineGrid::areaPoll : MarineGrid::windowPoll);
        if (!marineTask_.valid() && (windowDue || sea.due(now, showShips, full))) {
            auto span = localNewsMiles(active);
            marineRequest_ = full ? vesselSweep_.next(active, Marine, marineRadius(center, span)) : sea.center;
            marineRequested_ = full ? marineRadius(marineRequest_, span) : MarineGrid::radius;
            marineTask_ = std::async(std::launch::async, fetchMapMarine,
                marineRequest_, shipLimit, marineRequested_);
        }
    }

    auto& sat = model_.satellites;
    if (!active.browsingMap || !sat.sky.computed) sat.select(center, active.hideStarlink, active.hideNorad);
    else sat.select(sat.sky.center, active.hideStarlink, active.hideNorad);
    if (readyFuture(satelliteTask_)) {
        try {
            auto result = satelliteTask_.get();
            if (active.browsingMap && result.computed)
                sat.select(result.center, active.hideStarlink, active.hideNorad);
            if (active.browsingMap && !result.computed && sat.sky.computed && utc < sat.sky.computed + 60)
                sat.nextAt = utc + 5;
            else {
                if (active.browsingMap && !result.computed)
                    sat.select(result.center, active.hideStarlink, active.hideNorad);
                sat.accept(std::move(result), now);
            }
        } catch (...) {
            satelliteTask_ = {};
        }
    }
    const bool passData = active.on(Iss) || (active.on(HamPass) && board_.demand[HamPass]) ||
        (active.on(TrainsSky) && board_.demand[TrainsSky]) ||
        (active.on(TotalSats) && board_.demand[TotalSats]) ||
        (active.on(CrewStations) && board_.demand[CrewStations]) ||
        (active.on(Orbitals) && board_.demand[Orbitals]);
    if (active.on(Satellites) || passData) {
        const bool showing = active.on(Satellites) && !hidden_ &&
            (full || board_.demand[Satellites] || model_.layout.shows(Satellites));
        const bool catalogDue = passData && !hidden_ &&
            (!sat.sky.computed || utc >= sat.sky.computed + 1800);
        if ((showing || catalogDue) && !satelliteTask_.valid() &&
            (utc >= sat.nextAt || utc < sat.sky.computed)) {
            orbitCatalog_.markerLimit = full ? maxDensity : mapFeedLimit;
            orbitCatalog_.markerArea = active.extraCapacity();
            satelliteTask_ = std::async(std::launch::async, &OrbitCatalog::poll, &orbitCatalog_,
                center, orbitPath_, active.hideStarlink, active.hideNorad);
        }
    }
}

void ShellController::updateAddress(Sample& sample, const Config& active, Tick now) {
    if (!active.on(Adapter)) sample.adapter = {};
    if (publicAddress_.select(active.publicIp ? sample.adapter : AdapterInfo{}, now))
        discardAddress_ = true;
    if (readyFuture(addressTask_)) {
        try {
            auto reply = addressTask_.get();
            if (!discardAddress_) publicAddress_.accept(std::move(reply), now);
        } catch (...) {
            addressTask_ = {};
        }
    }
    if (!hidden_ && board_.demand[Adapter] && !publicAddress_.local.empty() &&
        !addressTask_.valid() && now >= publicAddress_.due) {
        discardAddress_ = false;
        addressTask_ = std::async(std::launch::async, fetchAddress,
            publicAddress_.local.find(L':') != wstring::npos);
    }
    sample.adapter.publicIp = publicAddress_.address;
}

void ShellController::updateModel(bool record, bool next) {
    const Tick now = defaultNowMs();
    const Tick utc = utcSeconds();
    // While the saver is open it has its own layout, and its view drives the
    // model update so the worker sees consistent data. The map is paused (its
    // state is preserved) until the saver closes, matching the legacy handoff.
    const bool mapping = mapOpen_ && !saverOpen_;
    const Config active = saverOpen_ ? config_.saverView()
                                     : mapping ? mapConfig() : config_.active();
    if (record && lastSample_ && now - lastSample_ > 5000) {
        for (auto& history : model_.history) history.clear();
    }
    if (record) lastSample_ = now;
    pollSample(active, now);
    updateTraffic(active, now, utc);
    updateLaunch(active, now);
    updateClocks(model_, active, utc);
    Sample sample = latestSample_;
    // Weather is a HUD/cache concern, not a map-layer source. Keep forecast
    // updates on the user's normal active view: never fetch from the map's
    // reduced config or the saver's derived display config.
    const Config weatherView = (mapping || saverOpen_) ? config_.active() : active;
    updateWeather(sample, weatherView, utc);
    ReadingSet wall;
    const ReadingSet* wallPtr = nullptr;
    if (mapping) {
        for (int i = 0; i < ReadingEnd; ++i) {
            const auto id = Metric(i);
            if (mapSelectionSupports(id) && active.on(id)) wall.set(i);
        }
        wallPtr = &wall;
    }
    board_.update(model_, active, settings_, now, orbitPath_, hidden_, wallPtr);
    updateAddress(sample, active, now);
    model_.update(active, std::move(sample), now, record, next);
    const bool expanded = model_.layout.grid.capacity() > 1 || model_.customBars(active);
    auto strip = launchTracker_.display(active, now, utc, !expanded && model_.layout.graph != Count,
                                        model_.layout.held,
                                        !expanded && model_.sample.song.available(),
                                        !expanded && model_.sample.cooling.available(),
                                        !expanded && model_.sample.adapter.available(),
                                        !expanded && active.timeEnabled());
    const bool music = expanded ? model_.sample.song.available()
                                : launchTracker_.band == LaunchTracker::Band::Music;
    const bool cooling = !expanded && launchTracker_.band == LaunchTracker::Band::Cooling;
    const bool network = !expanded && launchTracker_.band == LaunchTracker::Band::Network;
    const bool time = !expanded && launchTracker_.band == LaunchTracker::Band::Time;
    const bool changed = time != model_.showTime || network != model_.showNetwork ||
                         cooling != model_.showCooling || music != model_.showSong ||
                         strip.key != model_.strip.key || strip.urgent != model_.strip.urgent;
    model_.showTime = time;
    model_.showCooling = cooling;
    model_.showNetwork = network;
    if (music && !model_.showSong) model_.songSince = now;
    model_.showSong = music;
    model_.strip = std::move(strip);
    if (expanded && changed) model_.arrange(active, now);
    board_.transitions(model_, active, now);
    if (saverOpen_) submitSaverFrame();
    else if (mapping) updateMap();
    else refreshOverlay();
}

void ShellController::updateWeather(Sample& sample, const Config& active, Tick utc) {
    if (active.wantsWeather() && active.place.valid()) {
        const Place place = active.place;
        if (place.name != weatherPlace_.name || place.lat != weatherPlace_.lat ||
            place.lon != weatherPlace_.lon) {
            weatherTask_ = {};
            weatherPlace_ = place;
            weather_ = WeatherCache{};
            weather_.load(toWString(weatherPath_), place, utc);
        }
        if (weatherTask_.valid() &&
            weatherTask_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto report = weatherTask_.get();
            weather_.accept(std::move(report.weather), utc);
            weather_.save(toWString(weatherPath_), place);
        }
        if (!weatherTask_.valid() && weather_.due(utc)) {
            weather_.attempted = utc;
            weather_.save(toWString(weatherPath_), place);
            weatherTask_ = std::async(std::launch::async, forecast, place);
        }
        applyWeather(sample, weather_.data, config_, utc);
        sample.weatherUnavailable = weather_.failed() && !weatherTask_.valid();
    }
    // Keep the Settings General page status in sync with the legacy dialog.
    if (settingsWindow_) {
        std::wstring status;
        Tick fetched = 0;
        if (active.wantsWeather() && active.place.valid()) {
            if (weatherTask_.valid()) status = L"Updating forecast…";
            else if (weather_.failed()) status = L"Forecast unavailable. Next check in an hour.";
            else fetched = weather_.data.fetched;
        }
        settingsWindow_->setWeatherStatus(status, fetched);
    }
}

void ShellController::applyChangedActiveView() {
    const Config active = config_.active();
    const Tick now = defaultNowMs();
    const bool switched = activeMode_ != active.mode;
    if (switched) {
        board_.requested = Count;
        model_.layout.preview = Count;
    }
    if (switched && active.mode == TrafficMode && active.on(Aircraft)) {
        model_.showAircraft(now);
    } else if (active.on(Aircraft) && !(activeMask_ & bit(Aircraft))) {
        model_.showAircraft(now);
    } else if (active.on(Satellites) && (!(activeMask_ & bit(Satellites)) ||
               model_.satellites.sky.hideStarlink != config_.hideStarlink ||
               model_.satellites.sky.hideNorad != config_.hideNorad)) {
        model_.showSatellites(now);
    } else if (active.on(Marine) && (!(activeMask_ & bit(Marine)) ||
               model_.marine.hideStationary != config_.hideStationary)) {
        model_.showMarine(now);
    }
    activeMask_ = active.mask;
    activeMusic_ = active.nowPlaying;
    activeMode_ = active.mode;
}

void ShellController::change(bool saverOnly) {
    requestSave();
    // Editing an inactive screen saver only updates persistence; it must not
    // reload the map or desktop widget.
    if (saverOnly && !saverOpen_) return;
    updateTrayTooltip();
    if (config_.windowed != wasWindowed_) {
        wasWindowed_ = config_.windowed;
        if (config_.windowed) {
            openMap();
            if (!mapOpen_) {
                config_.windowed = wasWindowed_ = false;
            }
        } else {
            mapOpen_ = false;
            if (mapWindow_) {
                if (mapWindow_->rememberWindow()) requestSave();
                mapWindow_->hide();
            }
            resetMapViewState();
            showHud();
        }
    }
    if (mapOpen_) {
        if (activeMode_ != config_.mode) {
            if (!mapSelectionValid_) mapConfig();
            mapSelection_.focus = Count;
            board_.requested = Count;
            model_.layout.preview = Count;
            activeMode_ = config_.mode;
        }
        // Map mode has its own derived config; recompute selection/home state
        // and refresh map-aware feed demand before repainting.
        updateModel(false, false);
        refreshPlaceholderWindows();
        refreshTrayMenu();
        updateOverlayVisibility();
        return;
    }
    applyChangedActiveView();
    placeOverlay();
    updateModel(false, false);
    updateOverlayVisibility();
    refreshPlaceholderWindows();
    refreshTrayMenu();
}

void ShellController::start(bool openMapRequested, bool settingsRequested, bool startup,
                            bool marine, bool satellites) {
    (void)startup;
    const Tick now = defaultNowMs();
    const Config active = config_.active();
    if (marine && active.on(Marine)) model_.showMarine(now);
    else if (satellites && active.on(Satellites)) model_.showSatellites(now);
    else if (active.mode == TrafficMode && active.on(Aircraft)) model_.showAircraft(now);
    activeMask_ = active.mask;
    activeMusic_ = active.nowPlaying;
    activeMode_ = active.mode;
    hidden_ = false;
    mapOpen_ = false;
    beforeMapHidden_ = false;

    placeOverlay();
    updateModel(true, false);
    if (config_.windowed || openMapRequested) openMap();
    else updateOverlayVisibility();
    if (settingsRequested || !trayAvailable_) openSettings();
    refreshPlaceholderWindows();
    refreshTrayMenu();
    if (tickTimer_) tickTimer_->start();
}

void ShellController::shutdown() {
    if (tickTimer_) tickTimer_->stop();
    if (saveTimer_) saveTimer_->stop();
    saveNow();
    closeSaver();
    if (tray_) tray_->hide();
    if (menu_) menu_->hide();
    if (overlay_) overlay_->hide();
    if (mapWindow_) {
        if (mapWindow_->rememberWindow()) requestSave();
        mapWindow_->hide();
    }
    if (settingsWindow_) settingsWindow_->hide();
}

void ShellController::openMap() {
    ensurePlaceholderWindows();
    if (saverOpen_) closeSaver();
    if (!mapOpen_) {
        beforeMapHidden_ = hidden_;
        if (!mapSelectionValid_) {
            mapSelection_ = MapSelectionState{};
            mapSelection_.window = true;
            mapSelection_.home = config_.place;
            mapSelection_.density = config_.windowDensity;
            mapSelection_.minutes = config_.windowMinutes;
            mapSelectionValid_ = true;
        }
    }
    mapOpen_ = true;
    hidden_ = false;
    if (overlay_) overlay_->hide();
    refreshPlaceholderWindows();
    refreshTrayMenu();
    if (mapWindow_) {
        const bool firstShow = !mapWindow_->placementApplied();
        if (firstShow) mapWindow_->applyPlacement();
        // Mirror legacy MapWindow::open(): the first show starts maximized
        // when persisted, and reopening a minimized window restores it.
        if (config_.windowMaximized) mapWindow_->showMaximized();
        else if (!firstShow && mapWindow_->isMinimized()) mapWindow_->showNormal();
        else mapWindow_->show();
        mapWindow_->raise();
        mapWindow_->activateWindow();
    }
    updateModel(false, false);
    updateOverlayVisibility();
}

void ShellController::closeMap() {
    const bool wasOpen = mapOpen_;
    mapOpen_ = false;
    if (mapWindow_) {
        if (mapWindow_->rememberWindow()) requestSave();
        mapWindow_->hide();
    }
    if (!wasOpen) return;
    resetMapViewState();
    const bool nextHidden = config_.windowed || beforeMapHidden_;
    if (saverOpen_) {
        if (!nextHidden) {
            // showHud records the post-saver HUD state while the saver keeps
            // its forced active view until closeSaver().
            showHud();
        } else {
            saverWasHidden_ = true;
            hidden_ = false;
            updateOverlayVisibility();
        }
    } else {
        hidden_ = nextHidden;
        if (!hidden_) showHud();
        else updateOverlayVisibility();
    }
    refreshPlaceholderWindows();
    refreshTrayMenu();
}

void ShellController::toggleWidgetMode() {
    if (config_.windowed) {
        config_.windowed = false;
        change();
    } else {
        beforeMapHidden_ = false;
        closeMap();
    }
}

void ShellController::showHud() {
    hidden_ = false;
    if (saverOpen_) saverWasHidden_ = false;
    if (mapOpen_) {
        mapOpen_ = false;
        if (mapWindow_) mapWindow_->hide();
        resetMapViewState();
    }
    placeOverlay();
    model_.layout.settle(defaultNowMs());
    updateModel(false, false);
    updateOverlayVisibility();
    refreshTrayMenu();
    refreshPlaceholderWindows();
}

void ShellController::hideHud() {
    if (saverOpen_) {
        // Keep the saver's active view forced visible; record the HUD state
        // that closeSaver() should restore.
        saverWasHidden_ = true;
        hidden_ = false;
        updateOverlayVisibility();
        refreshTrayMenu();
        return;
    }
    hidden_ = true;
    updateOverlayVisibility();
    refreshTrayMenu();
}

void ShellController::toggleHud() {
    const bool hudHidden = saverOpen_ ? saverWasHidden_ : hidden_;
    if (hudHidden) showHud();
    else hideHud();
}

void ShellController::holdOrResume() {
    model_.layout.held = !model_.layout.held;
    model_.layout.settle(defaultNowMs());
    updateModel(false, false);
    refreshTrayMenu();
    refreshPlaceholderWindows();
}

void ShellController::nextReading() {
    updateModel(false, true);
    refreshOverlay();
}

void ShellController::setMode(int index) {
    if (index < 0 || index >= ModeCount) return;
    config_.selectMode(Mode(index));
    board_.requested = Count;
    model_.layout.preview = Count;
    if (!mapSelectionValid_) mapConfig();
    mapSelection_.focus = Count;
    if (mapWindow_ && mapWindow_->mapCanvas())
        mapWindow_->mapCanvas()->setSelection(hud::MapKey{});
    change();
}

void ShellController::setCorner(int corner) {
    if (corner < 0 || corner >= 4) return;
    config_.corner = corner;
    change();
}

void ShellController::openSettings() {
    ensurePlaceholderWindows();
    if (!settingsWindow_) return;
    settingsWindow_->reloadStartup();
    settingsWindow_->sync();
    settingsWindow_->show();
    settingsWindow_->raise();
    settingsWindow_->activateWindow();
}

void ShellController::openAbout() {
    auto* box = new QMessageBox(QMessageBox::Information,
                                translated(config_, L"About NORAD@home"),
                                aboutCredits(config_), QMessageBox::Ok,
                                settingsWindow_ ? static_cast<QWidget*>(settingsWindow_) : nullptr);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    box->setModal(false);
    box->show();
}

void ShellController::openScreensaverPlaceholder() {
    ensureSaverWindow();
    if (!saverWindow_ || !saverWidget_) return;
    if (saverOpen_) {
        saverWindow_->show();
        saverWindow_->raise();
        saverWindow_->activateWindow();
        saverWindow_->setFocus(Qt::OtherFocusReason);
        return;
    }

    // Keep the normal desktop layout aside for exact restoration. The saver
    // gets its own layout with the wall grid and the preserved hold/focus
    // state, exactly like the legacy saver handoff.
    saverWasHidden_ = hidden_;
    // Saver rendering is an active view even when the desktop HUD was hidden;
    // restore the prior visibility on close unless an explicit HUD/map action
    // updated it while the saver was open.
    hidden_ = false;
    saverSavedLayout_ = std::move(model_.layout);
    model_.layout = Layout{};
    saverWindow_->setWindowTitle(translated(config_, L"Screensaver"));
    saverWindow_->resize(960, 540);
    saverWidget_->setGeometry(saverWindow_->rect());
    model_.layout.grid = SaverFrame::gridFor(saverWidget_->width(), saverWidget_->height());
    model_.layout.held = saverSavedLayout_.held;
    model_.layout.focus = saverSavedLayout_.focus;

    startSaverWorker();
    saverOpen_ = true;
    if (mapWindow_ && mapWindow_->mapCanvas())
        mapWindow_->mapCanvas()->setPaused(true);
    saverWindow_->show();
    saverWindow_->raise();
    saverWindow_->activateWindow();
    saverWindow_->setFocus(Qt::OtherFocusReason);
    updateOverlayVisibility();

    // Populate/arrange the saver layout and submit the first snapshot after
    // the worker thread is running.
    updateModel(false, false);
}

void ShellController::closeSaver() {
    if (!saverOpen_ && !saverWorker_ && !saverThread_) return;
    const bool wasOpen = saverOpen_;
    saverOpen_ = false;
    stopSaverWorker();
    if (saverWidget_) saverWidget_->clearFrame();
    if (saverWindow_) saverWindow_->hide();
    if (!wasOpen) return;

    model_.layout = std::move(saverSavedLayout_);
    saverSavedLayout_ = Layout{};
    hidden_ = saverWasHidden_;
    // The saver used a different grid/configuration and may have run long
    // enough for the saved normal deadlines to expire. Match legacy endSaver:
    // restart normal cadence before placement and the first normal update.
    model_.layout.settle(defaultNowMs());
    if (mapWindow_ && mapWindow_->mapCanvas())
        mapWindow_->mapCanvas()->setPaused(false);
    updateOverlayVisibility();
    if (mapOpen_) {
        updateMap();
    } else {
        // Corner/monitor changes made while the saver was open were ignored by
        // placeOverlay(), so reapply placement now. placeOverlay() also refreshes
        // with the normal active config; the update below recomputes derived
        // strips/visibility before the next paint instead of one tick later.
        placeOverlay();
        if (!hidden_) updateModel(false, false);
    }
    refreshPlaceholderWindows();
    refreshTrayMenu();
}

void ShellController::startSaverWorker() {
    stopSaverWorker();
    saverThread_ = new QThread(this);
    saverWorker_ = new SaverWorker();
    saverWorker_->moveToThread(saverThread_);
    connect(saverWorker_, &SaverWorker::frameReady, this,
            [this] { pollSaverFrame(); }, Qt::QueuedConnection);
    saverThread_->start();
}

void ShellController::stopSaverWorker() {
    if (saverWorker_) {
        disconnect(saverWorker_, nullptr, this, nullptr);
        saverWorker_->cancel();
        if (saverThread_) {
            saverThread_->quit();
            saverThread_->wait();
        }
        delete saverWorker_;
        saverWorker_ = nullptr;
    }
    if (saverThread_) {
        delete saverThread_;
        saverThread_ = nullptr;
    }
}

void ShellController::submitSaverFrame() {
    if (!saverOpen_ || !saverWorker_ || !saverWidget_) return;
    const int width = saverWidget_->width();
    const int height = saverWidget_->height();
    if (width <= 0 || height <= 0) return;
    const Config view = config_.saverView();
    saverWorker_->submit(model_, view, width, height, utcSeconds(), view.animate);
}

void ShellController::pollSaverFrame() {
    if (!saverOpen_ || !saverWorker_ || !saverWidget_) return;
    SaverImage image;
    if (saverWorker_->takeFrame(image)) saverWidget_->presentFrame(image);
}

void ShellController::handleSaverResize(int width, int height) {
    if (!saverOpen_ || width <= 0 || height <= 0) return;
    model_.layout.grid = SaverFrame::gridFor(width, height);
    model_.arrange(config_.saverView());
    submitSaverFrame();
}

void ShellController::updateOverlayVisibility() {
    if (!overlay_) return;
    if (!hidden_ && !mapOpen_ && !saverOpen_) {
        overlay_->show();
    } else {
        overlay_->hide();
    }
}

bool ShellController::overlayVisible() const {
    return overlay_ && overlay_->isVisible() && !hidden_ && !mapOpen_ && !saverOpen_;
}

void ShellController::refreshPlaceholderWindows() {
    ensurePlaceholderWindows();
    const QString summary = placeholderSummary();
    if (mapWindow_) {
        // Recompute derived map selection/navigation state before syncing the
        // shell chrome. mapConfig() mirrors legacy refresh() invalidation.
        mapConfig();
        mapWindow_->retranslate();
        MapViewState view;
        view.center = mapSelection_.location.valid() ? mapSelection_.location
                                                      : mapSelection_.home;
        view.radius = mapSelection_.radius;
        view.focus = mapSelection_.focus;
        view.panned = mapSelection_.location.valid();
        mapWindow_->syncMap(view);
        mapWindow_->refreshText(summary);
    }
    if (settingsWindow_ && settingsWindow_->isVisible()) {
        settingsWindow_->sync();
    }
    if (saverWindow_)
        saverWindow_->setWindowTitle(translated(config_, L"Screensaver"));
}

QString ShellController::placeholderSummary() const {
    QStringList lines;
    lines << QStringLiteral("Profile: %1").arg(configPath_);
    lines << QStringLiteral("Mode: %1").arg(translated(config_, modes[int(config_.mode)]));
    lines << QStringLiteral("Corner: %1  ·  margin: %2  ·  scale: %3%")
                 .arg(translated(config_, corners[std::clamp(config_.corner, 0, 3)]))
                 .arg(config_.margin)
                 .arg(config_.scale);
    const bool hudHidden = saverOpen_ ? saverWasHidden_ : hidden_;
    lines << QStringLiteral("Columns: %1  ·  rows: %2  ·  windowed map: %3  ·  HUD hidden: %4")
                 .arg(config_.columns)
                 .arg(config_.rows)
                 .arg(config_.windowed ? QStringLiteral("yes") : QStringLiteral("no"))
                 .arg(hudHidden ? QStringLiteral("yes") : QStringLiteral("no"));
    lines << QStringLiteral("Monitor: %1").arg(displayId_.isEmpty() ? QStringLiteral("(auto)") : displayId_);
    lines << QStringLiteral("Skin: %1  ·  language: %2")
                 .arg(toQString(config_.selectedSkin().name), toQString(config_.locale().name));
    lines << QStringLiteral("Layout: %1  ·  focus: %2")
                 .arg(model_.layout.held ? QStringLiteral("held") : QStringLiteral("shuffling"),
                      model_.layout.focus == Count
                          ? QStringLiteral("(idle)")
                          : translated(config_, readingName(model_.layout.focus)));
    return lines.join(QLatin1Char('\n'));
}

void ShellController::requestSave() {
    dirty_ = true;
    if (saveTimer_) saveTimer_->start();
}

void ShellController::saveNow() {
    if (!dirty_) return;
    if (!configPath_.isEmpty() && saveConfig(toWString(configPath_), config_)) {
        dirty_ = false;
        return;
    }
    const auto fallback = settingsPath(true);
    if (!fallback.empty() && saveConfig(fallback, config_)) {
        configPath_ = toQString(fallback);
        dirty_ = false;
        return;
    }
    if (!saveFailedNotified_) {
        saveFailedNotified_ = true;
        qWarning().noquote()
            << "NORAD@home: could not save settings; changes will last until Quit.";
    }
}

void ShellController::refreshTrayMenu() {
    if (!menu_) return;
    if (mapAction_) mapAction_->setText(translated(config_, L"Map window"));
    if (settingsAction_) settingsAction_->setText(translated(config_, L"&Settings…"));
    if (saverAction_) saverAction_->setText(translated(config_, L"Screensaver"));
    if (modeMenu_) modeMenu_->setTitle(translated(config_, L"Operating mode"));
    for (int i = 0; i < modeActions_.size() && i < ModeCount; ++i) {
        modeActions_[i]->setText(translated(config_, modes[i]));
        modeActions_[i]->setChecked(i == int(config_.mode));
    }
    if (cornerMenu_) cornerMenu_->setTitle(translated(config_, L"&Corner"));
    for (int i = 0; i < cornerActions_.size() && i < 4; ++i) {
        cornerActions_[i]->setText(translated(config_, corners[i]));
        cornerActions_[i]->setChecked(i == config_.corner);
    }
    const bool showWidgetActions = !mapOpen_ && !config_.windowed;
    if (cornerMenu_) cornerMenu_->menuAction()->setVisible(showWidgetActions);
    if (widgetSeparator_) widgetSeparator_->setVisible(showWidgetActions);
    if (holdAction_) {
        holdAction_->setVisible(showWidgetActions);
        holdAction_->setText(translated(config_, model_.layout.held ? L"&Resume shuffle" : L"&Hold layout"));
    }
    if (nextAction_) {
        nextAction_->setVisible(showWidgetActions);
        nextAction_->setText(translated(config_, L"&Next reading"));
    }
    if (hideAction_) {
        const bool hudHidden = saverOpen_ ? saverWasHidden_ : hidden_;
        hideAction_->setVisible(showWidgetActions);
        hideAction_->setText(translated(config_, hudHidden ? L"S&how HUD" : L"H&ide HUD"));
    }
    if (aboutAction_) aboutAction_->setText(translated(config_, L"&About && credits"));
    if (quitAction_) quitAction_->setText(translated(config_, L"&Quit"));
    updateTrayTooltip();
}

void ShellController::updateTrayTooltip() {
    if (!tray_) return;
    tray_->setToolTip(translated(config_, L"NORAD@home  ·  Right-click for Settings"));
}

void ShellController::quit() {
    shutdown();
    QCoreApplication::quit();
}

QString ShellController::commandForLaunch(bool mapFlag, bool settingsFlag, bool startupFlag) {
    if (startupFlag) return {};
    if (mapFlag) return QStringLiteral("map");
    if (settingsFlag) return QStringLiteral("settings");
    return QStringLiteral("open");
}

void ShellController::handleCommand(const QString& command) {
    if (command == QLatin1String("quit")) quit();
    else if (command == QLatin1String("map")) openMap();
    else if (command == QLatin1String("settings")) openSettings();
    else if (command == QLatin1String("open")) {
        if (config_.windowed) {
            openMap();
        } else {
            if (!mapOpen_) showHud();
            openSettings();
        }
    }
}

} // namespace hud::qt
