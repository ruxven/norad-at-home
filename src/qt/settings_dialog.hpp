#pragma once

#include "hud.hpp"

#include <QDialog>

#include <functional>
#include <future>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QShowEvent;
class QSlider;
class QSpinBox;
class QTabWidget;
class QTimer;
class QWidget;

namespace hud::qt {

// Model-bound Qt Settings dialog. M5B implements the General and Readings
// pages over Config; M5C adds the Widget and Screen Saver presentation pages.
// Every edit mutates Config and calls Callbacks::changed/changedDisplay, which
// runs the same debounced save/live-apply path as the legacy settings window.
class SettingsDialog : public QDialog {
public:
    struct Callbacks {
        std::function<void()> changed;
        // Widget/Saver edits report whether only the inactive/active screen
        // saver display should be persisted without reloading the desktop.
        std::function<void(bool saverOnly)> changedDisplay;
        std::function<void()> shuffleNow;
        std::function<void()> testSaver;
        std::function<void()> showHud;
        std::function<void()> openMap;
        std::function<void()> openAbout;
        std::function<std::vector<Screen>()> screens;
    };

    SettingsDialog(Config& config, Callbacks callbacks, QWidget* parent = nullptr);
    ~SettingsDialog() override;

    // Refresh control values from Config, retranslating first if the language
    // changed. Called when opening and after ShellController::change().
    void sync();
    void retranslate();
    // Re-read the OS startup entry; called when the dialog is shown so an
    // external change to the shortcut is reflected without polling it.
    void reloadStartup();
    // Mirror the legacy General page weather status. status is a translation
    // key (empty clears it); fetched is a UTC timestamp for the last forecast.
    void setWeatherStatus(const std::wstring& status, Tick fetched = 0);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void buildGeneralPage();
    void buildReadingsPage();
    void buildDisplayPage(bool saver);
    void bindText(QWidget* widget, const std::wstring& key);
    void bindText(QWidget* widget, const wchar_t* key) { bindText(widget, std::wstring(key)); }
    void updateTexts();
    void updateReadingTexts();
    void updateDisplayTexts(bool saver);
    void updateStatus();
    void updateCityResults();
    void updateDisplayPage(bool saver);
    void updateColorIcon(bool saver);
    void updateDimensionLabels(bool saver);
    void populateMonitorCombo(QComboBox* combo, const std::wstring& monitor);
    void startSearch();
    void pollSearch();
    void notifyChanged();
    void notifyDisplayChanged(bool saverOnly);
    DisplayOptions& displayOptions(bool saver) {
        return saver ? config_.screenSaver : static_cast<DisplayOptions&>(config_);
    }
    const DisplayOptions& displayOptions(bool saver) const {
        return saver ? config_.screenSaver : static_cast<const DisplayOptions&>(config_);
    }

    Config& config_;
    Callbacks callbacks_;
    StartupShortcut startup_;
    bool runAtStartup_ = false;
    bool syncing_ = false;
    bool lockLimit_ = false;
    Language syncedLanguage_ = Language::English;

    std::vector<std::pair<QWidget*, std::wstring>> textEntries_;
    std::vector<QWidget*> categoryAnchors_;

    struct ReadingRow {
        Metric metric;
        QCheckBox* check = nullptr;
        QPushButton* lock = nullptr;
    };
    std::vector<ReadingRow> readingRows_;

    struct DisplayControls {
        bool saver = false;
        QCheckBox* widgetModeCheck = nullptr;
        QPushButton* colorButton = nullptr;
        QPushButton* resetColorButton = nullptr;
        QSlider* brightnessSlider = nullptr;
        QLabel* brightnessValue = nullptr;
        QComboBox* monitorCombo = nullptr;
        QComboBox* cornerCombo = nullptr;
        QComboBox* scaleCombo = nullptr;
        QComboBox* marginCombo = nullptr;
        QSlider* columnsSlider = nullptr;
        QSlider* rowsSlider = nullptr;
        QLabel* columnsValue = nullptr;
        QLabel* rowsValue = nullptr;
        QComboBox* switchCombo = nullptr;
        QPushButton* shuffleNowButton = nullptr;
        QCheckBox* shuffleCheck = nullptr;
        QCheckBox* animateCheck = nullptr;
        QCheckBox* fullMapCheck = nullptr;
        QSpinBox* mapHighlightsSpin = nullptr;
        QLabel* perReadingLabel = nullptr;
        QComboBox* skinCombo = nullptr;
        QPushButton* testButton = nullptr;
    };
    DisplayControls widget_;
    DisplayControls saver_;

    QTabWidget* tabs_ = nullptr;
    QPushButton* showHudButton_ = nullptr;
    QPushButton* mapButton_ = nullptr;
    QPushButton* aboutButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;

    // General page.
    QCheckBox* runAtStartupCheck_ = nullptr;
    QCheckBox* useUtcCheck_ = nullptr;
    QComboBox* languageCombo_ = nullptr;
    QPushButton* unitCButton_ = nullptr;
    QPushButton* unitFButton_ = nullptr;
    QCheckBox* alertsOnlyCheck_ = nullptr;
    QLabel* placeLabel_ = nullptr;
    QLineEdit* cityEdit_ = nullptr;
    QPushButton* searchButton_ = nullptr;
    QComboBox* cityResults_ = nullptr;
    QLabel* statusLabel_ = nullptr;

    // Readings page.
    QComboBox* modeCombo_ = nullptr;
    QCheckBox* priorityCheck_ = nullptr;
    QCheckBox* tonesCheck_ = nullptr;
    QPushButton* toggleAllButton_ = nullptr;
    QLabel* warningLabel_ = nullptr;
    QScrollArea* readingsScroll_ = nullptr;
    QWidget* readingsContent_ = nullptr;
    QCheckBox* publicIpCheck_ = nullptr;
    QCheckBox* airMapCheck_ = nullptr;
    QCheckBox* governmentOnlyCheck_ = nullptr;
    QCheckBox* marineMapCheck_ = nullptr;
    QCheckBox* hideStationaryCheck_ = nullptr;
    QCheckBox* hideStarlinkCheck_ = nullptr;
    QCheckBox* hideNoradCheck_ = nullptr;
    QCheckBox* satelliteMapCheck_ = nullptr;
    QCheckBox* spaceXOnlyCheck_ = nullptr;
    QCheckBox* hideEmptyCheck_ = nullptr;
    QComboBox* launchRadiusCombo_ = nullptr;
    std::vector<QCheckBox*> radioFilterChecks_;

    // Location search and weather state.
    std::wstring searchNotice_;
    std::wstring weatherStatus_;
    Tick weatherFetched_ = 0;
    std::vector<Place> searchResults_;
    bool searching_ = false;
    std::future<Report> searchTask_;
    QTimer* searchTimer_ = nullptr;
};

} // namespace hud::qt
