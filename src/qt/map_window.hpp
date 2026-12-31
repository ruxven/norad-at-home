#pragma once

#include "hud.hpp"
#include "full-map.hpp"
#include "map-selection.hpp"

#include <QMainWindow>

#include <functional>
#include <utility>
#include <vector>

class QAction;
class QCheckBox;
class QCloseEvent;
class QEvent;
class QKeyEvent;
class QLabel;
class QMenu;
class QMoveEvent;
class QPushButton;
class QResizeEvent;
class QScrollArea;
class QSlider;
class QToolButton;
class QVBoxLayout;
class QWidget;

namespace hud::qt {

class MapCanvas;

// Read-only navigation state supplied by ShellController. Config edits stay in
// the shared Config&; this covers the transient camera/focus state that is not
// persisted.
struct MapViewState {
    Place center;
    double radius = ManualMap::homeRadius;
    Metric focus = Count;
    bool panned = false;
};

// Qt map shell modeled on the legacy Win32 MapWindow. The window owns the
// header controls, sidebar rail, menus and window placement; MapCanvas owns
// the persistent FullMapView renderer and pointer/wheel interaction.
class MapWindow : public QMainWindow {
public:
    struct Callbacks {
        std::function<void()> changed;
        std::function<void()> saveWindow;
        std::function<void()> close;
        std::function<void()> widgetMode;
        std::function<void()> openSettings;
        std::function<void()> openSaver;
        std::function<void()> quit;
        std::function<void()> recenter;
        std::function<void(double)> zoom;
        std::function<void(double, double)> panBy;
        std::function<void(const hud::MapKey&)> select;
        // requested == Count clears focus; toggle flips the clicked row.
        std::function<void(Metric requested, bool toggle)> focusRequested;
        std::function<void(int)> setMode;
    };

    MapWindow(Config& config, Callbacks callbacks, QWidget* parent = nullptr);

    MapCanvas* mapCanvas() const { return canvas_; }
    QMenu* fileMenu() const { return fileMenu_; }
    QMenu* modeMenu() const { return modeMenu_; }

    // Apply the persisted window rectangle/display once before the first show.
    void applyPlacement();
    bool placementApplied() const { return placementApplied_; }
    bool sidebarVisible() const;
    void setSidebarVisible(bool visible);

    // Update and persist config.window* fields from the current window state.
    // Returns true when something changed.
    bool rememberWindow();

    int density() const { return config_.windowDensity; }
    void setDensity(int density);
    int ageMinutes() const { return config_.windowMinutes; }
    void setAgeMinutes(int minutes);

    void toggleGroup(Mode group);
    void toggleAllReadings();

    void refreshText(const QString& summary);
    void retranslate();
    void syncMap(const MapViewState& state);

protected:
    void closeEvent(QCloseEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void buildUi();
    void buildMenus();
    QString sidebarSignature() const;
    void rebuildSidebarIfNeeded();
    void rebuildSidebar();
    void syncSidebarState();
    void updateControls();
    void clearSidebar();
    void updateTexts();
    void updateHeader();
    void updateAgeLabel();
    void updateDensityLabel();
    int densityFromSlider(int position) const;
    int sliderFromDensity(int density) const;
    void applyModeMenu();
    bool modeAvailable(Mode mode) const;
    void notifyWindowChanged();
    bool belongs(Mode group, Metric id) const;

    Config& config_;
    Callbacks callbacks_;
    MapViewState state_;
    QString sidebarSignature_;
    bool sidebarBuilt_ = false;
    bool placementApplied_ = false;
    bool restoring_ = false;
    bool lastMaximized_ = false;
    QRect normalRect_;

    MapCanvas* canvas_ = nullptr;
    QWidget* sidebar_ = nullptr;
    QScrollArea* sidebarScroll_ = nullptr;
    QWidget* sidebarContent_ = nullptr;
    QVBoxLayout* sidebarLayout_ = nullptr;
    QToolButton* panelButton_ = nullptr;

    QPushButton* fileButton_ = nullptr;
    QPushButton* modeButton_ = nullptr;
    QMenu* fileMenu_ = nullptr;
    QMenu* modeMenu_ = nullptr;
    QAction* settingsAction_ = nullptr;
    QAction* widgetAction_ = nullptr;
    QAction* saverAction_ = nullptr;
    QAction* closeAction_ = nullptr;
    QAction* quitAction_ = nullptr;
    QAction* alertsAction_ = nullptr;
    QAction* priorityAction_ = nullptr;
    QAction* soundsAction_ = nullptr;
    QAction* allAction_ = nullptr;
    std::vector<QAction*> modeActions_;

    QLabel* densityLabel_ = nullptr;
    QSlider* densitySlider_ = nullptr;
    QLabel* densityValue_ = nullptr;
    QLabel* ageLabel_ = nullptr;
    QSlider* ageSlider_ = nullptr;
    QLabel* ageValue_ = nullptr;
    QLabel* placeLabel_ = nullptr;
    QLabel* rangeLabel_ = nullptr;
    QLabel* focusLabel_ = nullptr;
    QPushButton* homeButton_ = nullptr;

    QLabel* summaryLabel_ = nullptr;
    QPushButton* widgetButton_ = nullptr;
    QPushButton* saverButton_ = nullptr;
    QPushButton* settingsButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;

    std::vector<std::pair<Metric, QPushButton*>> readingButtons_;
    std::vector<std::pair<Metric, QCheckBox*>> readingSwitches_;
    QCheckBox* topoSwitch_ = nullptr;
    QCheckBox* waterSwitch_ = nullptr;
};

} // namespace hud::qt
