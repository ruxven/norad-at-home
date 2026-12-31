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
class QTabWidget;
class QTimer;
class QWidget;

namespace hud::qt {

// Model-bound Qt Settings dialog. M5B implements the General and Readings
// pages over Config; Widget and Screen Saver tabs are filled in by M5C.
// Every edit mutates Config and calls Callbacks::changed, which runs the same
// debounced save/live-apply path as the legacy settings window.
class SettingsDialog : public QDialog {
public:
    struct Callbacks {
        std::function<void()> changed;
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
    void buildPlaceholderPages();
    void bindText(QWidget* widget, const std::wstring& key);
    void bindText(QWidget* widget, const wchar_t* key) { bindText(widget, std::wstring(key)); }
    void updateTexts();
    void updateReadingTexts();
    void updateStatus();
    void updateCityResults();
    void startSearch();
    void pollSearch();
    void notifyChanged();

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
