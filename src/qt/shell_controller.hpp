#pragma once

#include "hud.hpp"
#include "instruments.hpp"
#include "map-selection.hpp"
#include "platform/platform.hpp"

#include <QList>
#include <QObject>
#include <QString>

#include <future>
#include <vector>

class QAction;
class QMenu;
class QSystemTrayIcon;
class QThread;
class QTimer;

namespace hud { struct MapKey; }

namespace hud::qt {

class MapWindow;

class OverlayWidget;
class SaverWidget;
class SaverWindow;
class SaverWorker;
class SettingsDialog;

// Owns the M2 Qt application state: config load/save, screen placement,
// tray menu, placeholder overlay/windows and the model ticking clock.
class ShellController : public QObject {
public:
    explicit ShellController(QObject* parent = nullptr);
    ~ShellController() override;

    // Load config (portable + XDG or an explicit --config path), enumerate
    // screens, build tray/menu and placeholder windows. Safe to call once.
    bool initialize(const QString& configPath = {}, bool explicitConfig = false);

    // Start the event-loop work: place/show overlay or map window, apply
    // startup flags, and show Settings when requested or no tray is available.
    void start(bool openMapRequested, bool settingsRequested, bool startup,
               bool marine, bool satellites);

    // Save pending changes, hide tray and close placeholder windows.
    void shutdown();

    // Tray/IPC actions.
    void openMap();
    void closeMap();
    void openSettings();
    void openAbout();
    // M3B opens/focuses the modeless saver window. While it is open the
    // desktop overlay stays hidden and map refreshes pause, preserving their
    // state for exact restoration on closeSaver().
    void openScreensaverPlaceholder();
    void closeSaver();
    void toggleWidgetMode();
    void showHud();
    void hideHud();
    void toggleHud();
    void holdOrResume();
    void nextReading();
    void setMode(int index);
    void setCorner(int corner);
    // Settings edit contract (M5): mutate config()/screenSaver through the
    // dialog model, then call change() to persist with the legacy debounce and
    // refresh placement, map/saver views, tray text and visible windows live.
    // saverOnly edits skip desktop/map reloads unless the saver is open.
    void change(bool saverOnly = false);
    void placeOverlay();
    void updateModel(bool record, bool next);
    void updateWeather(Sample& sample, const Config& active, Tick utc);
    void refreshOverlay();
    void requestSave();
    void saveNow();
    void quit();

    // IPC command strings: "quit", "map", "settings", "open".
    void handleCommand(const QString& command);
    static QString commandForLaunch(bool mapFlag, bool settingsFlag, bool startupFlag);

    Config& config() { return config_; }
    const Config& config() const { return config_; }
    Model& model() { return model_; }
    const Model& model() const { return model_; }
    QString configPath() const { return configPath_; }
    QString displayId() const { return displayId_; }

    OverlayWidget* overlay() const { return overlay_; }
    MapWindow* mapWindow() const { return mapWindow_; }
    SettingsDialog* settingsWindow() const { return settingsWindow_; }
    SaverWindow* saverWindow() const { return saverWindow_; }
    SaverWidget* saverWidget() const { return saverWidget_; }
    bool saverOpen() const { return saverOpen_; }
    QSystemTrayIcon* tray() const { return tray_; }
    QMenu* trayMenu() const { return menu_; }
    bool trayAvailable() const { return trayAvailable_; }
    bool mapOpen() const { return mapOpen_; }
    bool hidden() const { return hidden_; }
    bool overlayVisible() const;

    // Build the QMenu entries in a stable order; used by tests as well.
    void refreshTrayMenu();

private:
    void buildTray();
    void ensurePlaceholderWindows();
    void ensureSaverWindow();
    void startSaverWorker();
    void stopSaverWorker();
    void submitSaverFrame();
    void pollSaverFrame();
    void handleSaverResize(int width, int height);
    std::vector<Screen> enumerateScreens() const;
    Screen targetScreen() const;
    void updateOverlayVisibility();
    void refreshPlaceholderWindows();
    void applyChangedActiveView();
    void updateTrayTooltip();
    QString placeholderSummary() const;
    Config mapConfig();
    void updateMap();
    void mapFocusRequested(Metric requested, bool toggle);
    void zoomMap(double steps);
    void panMapBy(double eastMiles, double northMiles);
    void selectMap(const hud::MapKey& key);
    void recenterMap();
    void resetMapViewState();
    void pollSample(const Config& active, Tick now);
    void updateTraffic(const Config& active, Tick now, Tick utc);
    void updateLaunch(const Config& active, Tick now);
    void updateAddress(Sample& sample, const Config& active, Tick now);

    Config config_;
    Model model_;
    QString configPath_;
    QString displayId_;
    QString customConfigPath_;
    bool explicitConfig_ = false;
    bool hidden_ = false;
    bool mapOpen_ = false;
    bool beforeMapHidden_ = false;
    bool dirty_ = false;
    bool wasWindowed_ = true;
    bool trayAvailable_ = false;
    bool waylandNoticeLogged_ = false;
    bool saveFailedNotified_ = false;
    MapSelectionState mapSelection_;
    bool mapSelectionValid_ = false;
    bool mapAlertFilter_ = false;
    unsigned activeMask_ = 0;
    Mode activeMode_ = AllMode;
    bool activeMusic_ = true;
    Tick lastSample_ = 0;

    QString weatherPath_;
    WeatherCache weather_;
    Place weatherPlace_;
    std::future<Report> weatherTask_;

    Sampler sampler_;
    Sample latestSample_;
    std::future<Sample> sampleTask_;
    bool haveSample_ = false;
    Settings settings_;
    Instruments board_;
    OrbitCatalog orbitCatalog_;
    wstring orbitPath_;
    wstring flightLedger_;
    std::future<LaunchFeed> launchTask_;
    LaunchTracker launchTracker_;
    std::future<AircraftFeed> aircraftTask_;
    std::future<MarineFeed> marineTask_;
    std::future<SatelliteSky> satelliteTask_;
    MapSweep flightSweep_;
    MapSweep vesselSweep_;
    Place aircraftRequest_;
    Place marineRequest_;
    int marineRequested_ = 0;
    bool regionalRequest_ = false;
    bool marineChanged_ = false;
    Tick nextFlightRequest_ = 0;
    CruiseService liners_;
    PublicAddress publicAddress_;
    std::future<wstring> addressTask_;
    bool discardAddress_ = false;

    OverlayWidget* overlay_ = nullptr;
    MapWindow* mapWindow_ = nullptr;
    SettingsDialog* settingsWindow_ = nullptr;
    SaverWindow* saverWindow_ = nullptr;
    SaverWidget* saverWidget_ = nullptr;
    QThread* saverThread_ = nullptr;
    SaverWorker* saverWorker_ = nullptr;
    Layout saverSavedLayout_;
    bool saverOpen_ = false;
    bool saverWasHidden_ = false;
    QSystemTrayIcon* tray_ = nullptr;
    QMenu* menu_ = nullptr;
    QTimer* tickTimer_ = nullptr;
    QTimer* saveTimer_ = nullptr;

    QAction* mapAction_ = nullptr;
    QAction* settingsAction_ = nullptr;
    QAction* saverAction_ = nullptr;
    QMenu* modeMenu_ = nullptr;
    QMenu* cornerMenu_ = nullptr;
    QList<QAction*> modeActions_;
    QList<QAction*> cornerActions_;
    QAction* widgetSeparator_ = nullptr;
    QAction* holdAction_ = nullptr;
    QAction* nextAction_ = nullptr;
    QAction* hideAction_ = nullptr;
    QAction* aboutAction_ = nullptr;
    QAction* quitAction_ = nullptr;
};

} // namespace hud::qt
