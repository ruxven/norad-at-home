#include "map_window.hpp"
#include "map_canvas.hpp"
#include "qt_util.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QMoveEvent>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace hud::qt {
namespace {

constexpr Mode kGroups[] = {
    TrafficMode, EnvironmentMode, SpaceMode, RadioMode,
    NetworkMode, InfrastructureMode, NewsMode
};

QString formatRange(const Config& config, double miles) {
    const wchar_t* pattern = miles < 10 ? L"%.1f %ls" : L"%.0f %ls";
    return toQString(format(pattern, miles, config.tr(L"MI")));
}

QString formatAge(int minutes) {
    if (minutes < 60) return toQString(format(L"%d min", minutes));
    return toQString(format(L"%d h", minutes / 60));
}

QList<QScreen*> orderedScreens(QGuiApplication* gui) {
    QList<QScreen*> ordered;
    if (!gui) return ordered;
    QScreen* primary = gui->primaryScreen();
    if (primary) ordered.append(primary);
    for (QScreen* screen : gui->screens()) {
        if (screen && screen != primary) ordered.append(screen);
    }
    return ordered;
}

QString displayIdFor(QGuiApplication* gui, QScreen* target) {
    if (!target) return {};
    int fallback = 0;
    for (QScreen* screen : orderedScreens(gui)) {
        QString id = screen->name();
        if (id.isEmpty()) id = QStringLiteral("display-%1").arg(++fallback);
        if (screen == target) return id;
    }
    return target->name();
}

QScreen* screenForDisplay(QGuiApplication* gui, const std::wstring& wanted) {
    int fallback = 0;
    for (QScreen* screen : orderedScreens(gui)) {
        QString id = screen->name();
        if (id.isEmpty()) id = QStringLiteral("display-%1").arg(++fallback);
        if (toWString(id) == wanted) return screen;
    }
    return nullptr;
}

} // namespace

MapWindow::MapWindow(Config& config, Callbacks callbacks, QWidget* parent)
    : QMainWindow(parent), config_(config), callbacks_(std::move(callbacks)) {
    setWindowTitle(QStringLiteral("NORAD@home"));
    setMinimumSize(810, 520);
    resize(1400, 866);
    buildUi();
    buildMenus();
    retranslate();
    updateControls();
}

void MapWindow::buildUi() {
    auto* central = new QWidget(this);
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* header = new QWidget(central);
    header->setObjectName(QStringLiteral("mapHeader"));
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(8, 6, 8, 6);
    headerLayout->setSpacing(8);

    panelButton_ = new QToolButton(header);
    panelButton_->setObjectName(QStringLiteral("mapPanelButton"));
    panelButton_->setText(QString::fromUtf8("\xE2\x98\xB0"));
    panelButton_->setCheckable(true);
    panelButton_->setChecked(true);
    panelButton_->setToolTip(QStringLiteral("Sidebar"));
    connect(panelButton_, &QToolButton::toggled, this, [this](bool on) {
        setSidebarVisible(on);
    });
    headerLayout->addWidget(panelButton_);

    fileButton_ = new QPushButton(header);
    fileButton_->setObjectName(QStringLiteral("mapFileButton"));
    fileButton_->setFlat(true);
    headerLayout->addWidget(fileButton_);

    modeButton_ = new QPushButton(header);
    modeButton_->setObjectName(QStringLiteral("mapModeButton"));
    modeButton_->setFlat(true);
    headerLayout->addWidget(modeButton_);

    densityLabel_ = new QLabel(header);
    densityLabel_->setObjectName(QStringLiteral("mapDensityLabel"));
    headerLayout->addWidget(densityLabel_);
    densitySlider_ = new QSlider(Qt::Horizontal, header);
    densitySlider_->setObjectName(QStringLiteral("mapDensitySlider"));
    densitySlider_->setRange(0, 1000);
    densitySlider_->setMinimumWidth(110);
    densitySlider_->setMaximumWidth(220);
    densitySlider_->setFocusPolicy(Qt::NoFocus);
    headerLayout->addWidget(densitySlider_);
    densityValue_ = new QLabel(header);
    densityValue_->setObjectName(QStringLiteral("mapDensityValue"));
    densityValue_->setMinimumWidth(34);
    headerLayout->addWidget(densityValue_);

    ageLabel_ = new QLabel(header);
    ageLabel_->setObjectName(QStringLiteral("mapAgeLabel"));
    headerLayout->addWidget(ageLabel_);
    ageSlider_ = new QSlider(Qt::Horizontal, header);
    ageSlider_->setObjectName(QStringLiteral("mapAgeSlider"));
    ageSlider_->setRange(0, int(std::size(reportMinutes)) - 1);
    ageSlider_->setMinimumWidth(90);
    ageSlider_->setMaximumWidth(180);
    ageSlider_->setFocusPolicy(Qt::NoFocus);
    headerLayout->addWidget(ageSlider_);
    ageValue_ = new QLabel(header);
    ageValue_->setObjectName(QStringLiteral("mapAgeValue"));
    ageValue_->setMinimumWidth(48);
    headerLayout->addWidget(ageValue_);

    headerLayout->addStretch(1);
    rangeLabel_ = new QLabel(header);
    rangeLabel_->setObjectName(QStringLiteral("mapRangeLabel"));
    headerLayout->addWidget(rangeLabel_);
    placeLabel_ = new QLabel(header);
    placeLabel_->setObjectName(QStringLiteral("mapPlaceLabel"));
    placeLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    headerLayout->addWidget(placeLabel_);
    focusLabel_ = new QLabel(header);
    focusLabel_->setObjectName(QStringLiteral("mapFocusLabel"));
    headerLayout->addWidget(focusLabel_);
    homeButton_ = new QPushButton(header);
    homeButton_->setObjectName(QStringLiteral("mapHomeButton"));
    homeButton_->setText(QString::fromUtf8("\xE2\x8C\x82"));
    homeButton_->setFlat(true);
    homeButton_->setFixedWidth(32);
    connect(homeButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.recenter) callbacks_.recenter();
    });
    headerLayout->addWidget(homeButton_);
    root->addWidget(header);

    auto* body = new QHBoxLayout();
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    sidebar_ = new QWidget(central);
    sidebar_->setObjectName(QStringLiteral("mapSidebar"));
    sidebar_->setFixedWidth(240);
    auto* sideLayout = new QVBoxLayout(sidebar_);
    sideLayout->setContentsMargins(4, 4, 4, 4);
    sidebarScroll_ = new QScrollArea(sidebar_);
    sidebarScroll_->setWidgetResizable(true);
    sidebarScroll_->setFrameShape(QFrame::NoFrame);
    sidebarContent_ = new QWidget(sidebarScroll_);
    sidebarContent_->setObjectName(QStringLiteral("mapSidebarContent"));
    sidebarLayout_ = new QVBoxLayout(sidebarContent_);
    sidebarLayout_->setContentsMargins(0, 0, 0, 0);
    sidebarLayout_->setSpacing(2);
    sidebarLayout_->addStretch(1);
    sidebarScroll_->setWidget(sidebarContent_);
    sideLayout->addWidget(sidebarScroll_);
    body->addWidget(sidebar_);

    canvas_ = new MapCanvas(central);
    body->addWidget(canvas_, 1);
    root->addLayout(body, 1);

    auto* footer = new QWidget(central);
    auto* footerLayout = new QVBoxLayout(footer);
    footerLayout->setContentsMargins(8, 4, 8, 6);
    footerLayout->setSpacing(4);
    summaryLabel_ = new QLabel(footer);
    summaryLabel_->setObjectName(QStringLiteral("mapSummaryLabel"));
    summaryLabel_->setWordWrap(true);
    summaryLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summaryLabel_->setMaximumHeight(38);
    footerLayout->addWidget(summaryLabel_);
    auto* buttons = new QHBoxLayout();
    widgetButton_ = new QPushButton(footer);
    widgetButton_->setObjectName(QStringLiteral("mapWidgetButton"));
    saverButton_ = new QPushButton(footer);
    saverButton_->setObjectName(QStringLiteral("mapSaverButton"));
    settingsButton_ = new QPushButton(footer);
    settingsButton_->setObjectName(QStringLiteral("mapSettingsButton"));
    closeButton_ = new QPushButton(footer);
    closeButton_->setObjectName(QStringLiteral("mapCloseButton"));
    buttons->addWidget(widgetButton_);
    buttons->addWidget(saverButton_);
    buttons->addWidget(settingsButton_);
    buttons->addStretch(1);
    buttons->addWidget(closeButton_);
    footerLayout->addLayout(buttons);
    root->addWidget(footer);

    connect(widgetButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.widgetMode) callbacks_.widgetMode();
    });
    connect(saverButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.openSaver) callbacks_.openSaver();
    });
    connect(settingsButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.openSettings) callbacks_.openSettings();
    });
    connect(closeButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.close) callbacks_.close();
        else close();
    });

    connect(densitySlider_, &QSlider::valueChanged, this, [this](int value) {
        const int next = densityFromSlider(value);
        if (!restoring_ && next != config_.windowDensity) {
            config_.windowDensity = next;
            updateDensityLabel();
            updateHeader();
            if (callbacks_.changed) callbacks_.changed();
        }
    });
    connect(ageSlider_, &QSlider::valueChanged, this, [this](int index) {
        if (index < 0 || index >= int(std::size(reportMinutes))) return;
        const int next = reportMinutes[index];
        if (!restoring_ && next != config_.windowMinutes) {
            config_.windowMinutes = next;
            updateAgeLabel();
            if (callbacks_.changed) callbacks_.changed();
        }
    });

    canvas_->onZoom = [this](double steps) {
        if (callbacks_.zoom) callbacks_.zoom(steps);
    };
    canvas_->onPanBy = [this](double east, double north) {
        if (callbacks_.panBy) callbacks_.panBy(east, north);
    };
    canvas_->onSelect = [this](const hud::MapKey& key) {
        if (callbacks_.select) callbacks_.select(key);
    };

    setCentralWidget(central);
}

void MapWindow::buildMenus() {
    fileMenu_ = new QMenu(this);
    modeMenu_ = new QMenu(this);

    settingsAction_ = fileMenu_->addAction(QString());
    settingsAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
    connect(settingsAction_, &QAction::triggered, this, [this] {
        if (callbacks_.openSettings) callbacks_.openSettings();
    });
    widgetAction_ = fileMenu_->addAction(QString());
    connect(widgetAction_, &QAction::triggered, this, [this] {
        if (callbacks_.widgetMode) callbacks_.widgetMode();
    });
    saverAction_ = fileMenu_->addAction(QString());
    connect(saverAction_, &QAction::triggered, this, [this] {
        if (callbacks_.openSaver) callbacks_.openSaver();
    });
    closeAction_ = fileMenu_->addAction(QString());
    closeAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));
    connect(closeAction_, &QAction::triggered, this, [this] {
        if (callbacks_.close) callbacks_.close();
    });
    quitAction_ = fileMenu_->addAction(QString());
    quitAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Q")));
    connect(quitAction_, &QAction::triggered, this, [this] {
        if (callbacks_.quit) callbacks_.quit();
    });
    fileButton_->setMenu(fileMenu_);

    alertsAction_ = modeMenu_->addAction(QString());
    alertsAction_->setCheckable(true);
    connect(alertsAction_, &QAction::triggered, this, [this](bool checked) {
        config_.alertsOnly = checked;
        if (callbacks_.changed) callbacks_.changed();
    });
    priorityAction_ = modeMenu_->addAction(QString());
    priorityAction_->setCheckable(true);
    connect(priorityAction_, &QAction::triggered, this, [this](bool checked) {
        config_.priority = checked;
        if (callbacks_.changed) callbacks_.changed();
    });
    soundsAction_ = modeMenu_->addAction(QString());
    soundsAction_->setCheckable(true);
    connect(soundsAction_, &QAction::triggered, this, [this](bool checked) {
        config_.tones = checked;
        if (callbacks_.changed) callbacks_.changed();
    });
    allAction_ = modeMenu_->addAction(QString());
    connect(allAction_, &QAction::triggered, this, [this] { toggleAllReadings(); });
    modeMenu_->addSeparator();
    modeActions_.clear();
    for (int i = 0; i < ModeCount; ++i) {
        QAction* action = modeMenu_->addAction(QString());
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, i] {
            if (callbacks_.setMode) callbacks_.setMode(i);
        });
        modeActions_.push_back(action);
    }
    modeButton_->setMenu(modeMenu_);
    connect(modeMenu_, &QMenu::aboutToShow, this, [this] { applyModeMenu(); });
}

void MapWindow::retranslate() {
    setWindowTitle(QStringLiteral("NORAD@home — ") + translated(config_, L"Map window"));
    updateTexts();
    rebuildSidebarIfNeeded();
    syncSidebarState();
    updateHeader();
}

void MapWindow::updateTexts() {
    if (fileButton_) fileButton_->setText(translated(config_, L"File"));
    if (modeButton_) modeButton_->setText(translated(config_, L"Mode"));
    if (densityLabel_) densityLabel_->setText(translated(config_, L"Density"));
    if (ageLabel_) ageLabel_->setText(translated(config_, L"Updated within"));
    if (widgetButton_) widgetButton_->setText(translated(config_, L"Widget mode"));
    if (saverButton_) saverButton_->setText(translated(config_, L"Screensaver"));
    if (settingsButton_) settingsButton_->setText(translated(config_, L"&Settings…"));
    if (closeButton_) closeButton_->setText(translated(config_, L"Close window"));
    if (settingsAction_) settingsAction_->setText(translated(config_, L"&Settings…"));
    if (widgetAction_) widgetAction_->setText(translated(config_, L"Widget mode"));
    if (saverAction_) saverAction_->setText(translated(config_, L"Screensaver"));
    if (closeAction_) closeAction_->setText(translated(config_, L"Close window"));
    if (quitAction_) quitAction_->setText(translated(config_, L"&Quit"));
    if (alertsAction_) alertsAction_->setText(translated(config_, L"Alerts only"));
    if (priorityAction_) priorityAction_->setText(translated(config_, L"Event priority"));
    if (soundsAction_) soundsAction_->setText(translated(config_, L"Sound effects"));
    applyModeMenu();
}

void MapWindow::applyModeMenu() {
    if (alertsAction_) alertsAction_->setChecked(config_.alertsOnly);
    if (priorityAction_) priorityAction_->setChecked(config_.priority);
    if (soundsAction_) soundsAction_->setChecked(config_.tones);
    if (allAction_) {
        allAction_->setText(translated(config_, config_.anyReading() ? L"Clear all" : L"Turn all on"));
    }
    for (int i = 0; i < int(modeActions_.size()) && i < ModeCount; ++i) {
        QAction* action = modeActions_[size_t(i)];
        action->setText(translated(config_, modes[i]));
        action->setChecked(int(config_.mode) == i);
        action->setVisible(modeAvailable(Mode(i)));
    }
}

bool MapWindow::modeAvailable(Mode mode) const {
    if (mode == AllMode) return true;
    if (std::find(std::begin(kGroups), std::end(kGroups), mode) == std::end(kGroups))
        return false;
    for (int i = 0; i < ReadingEnd; ++i)
        if (belongs(mode, Metric(i))) return true;
    return false;
}

int MapWindow::densityFromSlider(int position) const {
    const double t = std::clamp(double(position) / 1000.0, 0.0, 1.0);
    const double raw = 10.0 * std::pow(maxDensity / 10.0, t);
    const int step = raw < 100.0 ? 5 : 10;
    if (raw >= 505.0) return maxDensity;
    return std::max(10, int(std::round(raw / step)) * step);
}

int MapWindow::sliderFromDensity(int density) const {
    const double clamped = std::clamp(double(density), 10.0, double(maxDensity));
    const double fraction = std::log(clamped / 10.0) / std::log(maxDensity / 10.0);
    return std::clamp(int(std::round(fraction * 1000.0)), 0, 1000);
}

void MapWindow::updateDensityLabel() {
    if (densityValue_) densityValue_->setText(QString::number(config_.windowDensity));
}

void MapWindow::updateAgeLabel() {
    if (ageValue_) ageValue_->setText(formatAge(config_.windowMinutes));
}

void MapWindow::setDensity(int density) {
    const int next = std::clamp(density, 10, maxDensity);
    if (config_.windowDensity == next) {
        updateControls();
        return;
    }
    config_.windowDensity = next;
    updateControls();
    if (callbacks_.changed) callbacks_.changed();
}

void MapWindow::setAgeMinutes(int minutes) {
    const int clamped = std::clamp(minutes, 5, maxReportMinutes);
    int best = reportMinutes[0];
    int bestDistance = std::abs(clamped - best);
    for (int value : reportMinutes) {
        const int distance = std::abs(clamped - value);
        if (distance < bestDistance) {
            best = value;
            bestDistance = distance;
        }
    }
    if (config_.windowMinutes == best) {
        updateControls();
        return;
    }
    config_.windowMinutes = best;
    updateControls();
    if (callbacks_.changed) callbacks_.changed();
}

void MapWindow::updateControls() {
    if (densitySlider_) {
        QSignalBlocker block(densitySlider_);
        densitySlider_->setValue(sliderFromDensity(config_.windowDensity));
        updateDensityLabel();
    }
    if (ageSlider_) {
        QSignalBlocker block(ageSlider_);
        int index = 0;
        int bestDistance = std::abs(reportMinutes[0] - config_.windowMinutes);
        for (int i = 1; i < int(std::size(reportMinutes)); ++i) {
            const int distance = std::abs(reportMinutes[i] - config_.windowMinutes);
            if (distance < bestDistance) { index = i; bestDistance = distance; }
        }
        ageSlider_->setValue(index);
        updateAgeLabel();
    }
    applyModeMenu();
    updateHeader();
    rebuildSidebarIfNeeded();
    syncSidebarState();
}

void MapWindow::updateHeader() {
    const Place center = state_.center.valid() ? state_.center : config_.place;
    if (placeLabel_) placeLabel_->setText(toQString(center.name));
    if (rangeLabel_) rangeLabel_->setText(formatRange(config_, state_.radius));
    if (focusLabel_) {
        if (state_.focus != Count) {
            focusLabel_->setText(translated(config_, readingName(state_.focus)));
            focusLabel_->setVisible(true);
        } else {
            focusLabel_->clear();
            focusLabel_->setVisible(false);
        }
    }
    if (homeButton_) {
        const bool away = state_.panned || std::abs(state_.radius - ManualMap::homeRadius) > 1e-6;
        homeButton_->setEnabled(away);
    }
}

void MapWindow::refreshText(const QString& summary) {
    if (summaryLabel_) summaryLabel_->setText(summary);
}

void MapWindow::syncMap(const MapViewState& state) {
    state_ = state;
    updateControls();
}

bool MapWindow::sidebarVisible() const {
    return sidebar_ && !sidebar_->isHidden();
}

void MapWindow::setSidebarVisible(bool visible) {
    if (!sidebar_) return;
    sidebar_->setVisible(visible);
    if (panelButton_) {
        QSignalBlocker block(panelButton_);
        panelButton_->setChecked(visible);
    }
}

void MapWindow::clearSidebar() {
    sidebarBuilt_ = false;
    readingButtons_.clear();
    readingSwitches_.clear();
    topoSwitch_ = nullptr;
    waterSwitch_ = nullptr;
    if (!sidebarLayout_) return;
    while (QLayoutItem* item = sidebarLayout_->takeAt(0)) {
        if (QWidget* widget = item->widget()) delete widget;
        delete item;
    }
}

void MapWindow::syncSidebarState() {
    if (topoSwitch_) {
        QSignalBlocker block(topoSwitch_);
        topoSwitch_->setChecked(config_.topography);
    }
    if (waterSwitch_) {
        QSignalBlocker block(waterSwitch_);
        waterSwitch_->setChecked(config_.waterways);
    }
    for (auto& [id, toggle] : readingSwitches_) {
        if (!toggle) continue;
        QSignalBlocker block(toggle);
        toggle->setChecked(config_.readingOn(id));
    }
    for (auto& [id, button] : readingButtons_) {
        if (!button) continue;
        button->setStyleSheet(state_.focus == id
            ? QStringLiteral("text-align:left; padding:4px; border:0; font-weight:600; background:#302d30;")
            : QStringLiteral("text-align:left; padding:4px; border:0;"));
    }
}

QString MapWindow::sidebarSignature() const {
    // Structural state only. Checkbox values and focus styling are synced in
    // place so toggling a reading does not destroy the widget that emitted it.
    QString sig = QString::number(int(config_.language));
    sig += QLatin1Char('|');
    sig += QString::number(config_.windowGroups);
    return sig;
}

void MapWindow::rebuildSidebarIfNeeded() {
    if (sidebarBuilt_ && sidebarSignature_ == sidebarSignature()) return;
    rebuildSidebar();
}

bool MapWindow::belongs(Mode group, Metric id) const {
    if (id == LaunchBar) return group == SpaceMode;
    if (id > EndMetric) return false;
    return mapSelectionSupports(id) && inMode(group, id);
}

void MapWindow::rebuildSidebar() {
    if (!sidebarLayout_) return;
    clearSidebar();
    for (Mode group : kGroups) {
        bool hasMember = false;
        for (int i = 0; i < ReadingEnd; ++i)
            if (belongs(group, Metric(i))) { hasMember = true; break; }
        if (!hasMember) continue;
        const bool expanded = (config_.windowGroups & (1u << int(group))) != 0;
        auto* header = new QToolButton(sidebarContent_);
        header->setObjectName(QStringLiteral("mapGroupHeader"));
        header->setProperty("mode", int(group));
        header->setText((expanded ? QStringLiteral("▾ ") : QStringLiteral("▸ ")) +
                        translated(config_, modes[int(group)]));
        header->setToolButtonStyle(Qt::ToolButtonTextOnly);
        header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        header->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(header, &QToolButton::clicked, this, [this, group] {
            config_.windowGroups ^= (1u << int(group));
            if (callbacks_.saveWindow) callbacks_.saveWindow();
            rebuildSidebarIfNeeded();
        });
        // Legacy right-click on a group row toggles every reading in that
        // category directly, without opening a popup menu.
        connect(header, &QWidget::customContextMenuRequested, this, [this, group] {
            toggleGroup(group);
        });
        sidebarLayout_->addWidget(header);
        if (!expanded) continue;

        if (group == EnvironmentMode) {
            auto addLayer = [&](bool topography, const wchar_t* key, bool checked) {
                auto* row = new QWidget(sidebarContent_);
                auto* rowLayout = new QHBoxLayout(row);
                rowLayout->setContentsMargins(14, 0, 0, 0);
                auto* check = new QCheckBox(translated(config_, key), row);
                check->setObjectName(topography ? QStringLiteral("mapTopographySwitch")
                                                : QStringLiteral("mapWaterwaysSwitch"));
                check->setChecked(checked);
                if (topography) topoSwitch_ = check;
                else waterSwitch_ = check;
                connect(check, &QCheckBox::toggled, this, [this, topography](bool on) {
                    if (topography) config_.topography = on;
                    else config_.waterways = on;
                    if (callbacks_.changed) callbacks_.changed();
                });
                rowLayout->addWidget(check);
                sidebarLayout_->addWidget(row);
            };
            addLayer(true, L"Topography", config_.topography);
            addLayer(false, L"Waterways", config_.waterways);
        }

        auto addReadingRow = [&](Metric id) {
            auto* row = new QWidget(sidebarContent_);
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(14, 0, 0, 0);
            rowLayout->setSpacing(4);
            auto* button = new QPushButton(row);
            button->setObjectName(QStringLiteral("mapReadingButton"));
            button->setProperty("metric", int(id));
            button->setFlat(true);
            button->setText(translated(config_, readingName(id)));
            button->setStyleSheet(state_.focus == id
                ? QStringLiteral("text-align:left; padding:4px; border:0; font-weight:600; background:#302d30;")
                : QStringLiteral("text-align:left; padding:4px; border:0;"));
            connect(button, &QPushButton::clicked, this, [this, id] {
                if (callbacks_.focusRequested) callbacks_.focusRequested(id, true);
            });
            rowLayout->addWidget(button, 1);
            auto* toggle = new QCheckBox(row);
            toggle->setObjectName(QStringLiteral("mapReadingSwitch"));
            toggle->setProperty("metric", int(id));
            toggle->setChecked(config_.readingOn(id));
            connect(toggle, &QCheckBox::toggled, this, [this, id](bool on) {
                if (config_.readingOn(id) == on) return;
                config_.setReading(id, on);
                if (callbacks_.changed) callbacks_.changed();
            });
            rowLayout->addWidget(toggle);
            readingButtons_.push_back({id, button});
            readingSwitches_.push_back({id, toggle});
            sidebarLayout_->addWidget(row);
        };
        for (int i = 0; i < ReadingEnd; ++i) {
            const Metric id = Metric(i);
            if (!belongs(group, id)) continue;
            if (mapOnly(id)) continue;
            addReadingRow(id);
            if (id == Road && group == TrafficMode) {
                addReadingRow(Roads);
                addReadingRow(RoadCameras);
            }
        }
    }
    sidebarLayout_->addStretch(1);
    sidebarSignature_ = sidebarSignature();
    sidebarBuilt_ = true;
}

void MapWindow::toggleAllReadings() {
    config_.setAllReadings(!config_.anyReading());
    config_.topography = config_.waterways = config_.anyReading();
    if (callbacks_.focusRequested) callbacks_.focusRequested(Count, true);
    if (callbacks_.changed) callbacks_.changed();
}

void MapWindow::toggleGroup(Mode group) {
    ReadingSet members;
    bool any = false;
    for (int i = 0; i < ReadingEnd; ++i) {
        const Metric id = Metric(i);
        if (!belongs(group, id)) continue;
        members.set(i);
        any |= config_.readingOn(id);
    }
    if (group == EnvironmentMode) {
        any |= config_.topography || config_.waterways;
        config_.topography = config_.waterways = !any;
    }
    for (int i = 0; i < ReadingEnd; ++i)
        if (members[i]) config_.setReading(Metric(i), !any);
    if (callbacks_.focusRequested) callbacks_.focusRequested(Count, false);
    if (callbacks_.changed) callbacks_.changed();
}

void MapWindow::applyPlacement() {
    auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (!gui) return;
    QScreen* target = nullptr;
    // A saved map position is only restored when its display still exists.
    // Otherwise legacy MapWindow::open() centers on the configured monitor.
    if (!config_.windowDisplay.empty())
        target = screenForDisplay(gui, config_.windowDisplay);
    const bool restore = target != nullptr;
    if (!target && !config_.monitor.empty())
        target = screenForDisplay(gui, config_.monitor);
    if (!target) {
        const auto screens = orderedScreens(gui);
        if (!screens.isEmpty()) target = screens.first();
    }
    if (!target) target = gui->primaryScreen();
    if (!target) return;
    const QRect work = target->availableGeometry();
    if (work.width() <= 0 || work.height() <= 0) return;
    const int minW = std::min(810, work.width());
    const int minH = std::min(520, work.height());
    restoring_ = true;
    setMinimumSize(minW, minH);
    const int width = std::clamp(config_.windowWidth, minW, work.width());
    const int height = std::clamp(config_.windowHeight, minH, work.height());
    const int x = restore
        ? std::clamp(config_.windowLeft, 0, std::max(0, work.width() - width))
        : (work.width() - width) / 2;
    const int y = restore
        ? std::clamp(config_.windowTop, 0, std::max(0, work.height() - height))
        : (work.height() - height) / 2;
    const QRect placed(work.left() + x, work.top() + y, width, height);
    resize(width, height);
    move(placed.topLeft());
    normalRect_ = placed;
    lastMaximized_ = false;
    placementApplied_ = true;
    restoring_ = false;
}

bool MapWindow::rememberWindow() {
    if (!placementApplied_ || restoring_ || !isVisible()) return false;
    auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (!gui) return false;
    Qt::WindowStates states = windowState();
    if (QWindow* handle = windowHandle()) states |= handle->windowStates();
    const bool maximized = states.testFlag(Qt::WindowMaximized) || lastMaximized_;
    const bool minimized = states.testFlag(Qt::WindowMinimized);
    // Store the frame position (legacy GetWindowRect left/top) with the
    // client size applied through resize(). Qt top-level geometry() reports a
    // frame-offset position on some platforms, so never use it for placement.
    QRect r = normalRect_;
    if (!r.isValid() || r.width() <= 0 || r.height() <= 0) {
        const QRect frame = (maximized || minimized) ? normalGeometry() : frameGeometry();
        r = QRect(frame.topLeft(), geometry().size());
    }
    if (!r.isValid() || r.width() <= 0 || r.height() <= 0)
        r = QRect(frameGeometry().topLeft(), geometry().size());
    if (r.width() <= 0 || r.height() <= 0) return false;
    QScreen* screen = gui->screenAt(r.center());
    if (!screen) screen = this->screen();
    if (!screen) screen = gui->primaryScreen();
    if (!screen) return false;
    const QRect work = screen->availableGeometry();
    const QString display = displayIdFor(gui, screen);
    const int width = r.width();
    const int height = r.height();
    if (width < 810 || height < 520) return false;
    const int left = r.left() - work.left();
    const int top = r.top() - work.top();
    const std::wstring wideDisplay = toWString(display);
    const bool changed = width != config_.windowWidth || height != config_.windowHeight ||
        maximized != config_.windowMaximized ||
        wideDisplay != config_.windowDisplay ||
        left != config_.windowLeft || top != config_.windowTop;
    if (!changed) return false;
    config_.windowWidth = width;
    config_.windowHeight = height;
    config_.windowMaximized = maximized;
    config_.windowDisplay = wideDisplay;
    config_.windowLeft = left;
    config_.windowTop = top;
    return true;
}

void MapWindow::notifyWindowChanged() {
    if (placementApplied_ && !restoring_) {
        Qt::WindowStates states = windowState();
        if (QWindow* handle = windowHandle()) states |= handle->windowStates();
        const bool minimized = states.testFlag(Qt::WindowMinimized);
        const bool maximized = states.testFlag(Qt::WindowMaximized);
        if (!minimized) lastMaximized_ = maximized;
        if (!minimized && !maximized) {
            const QRect frame = frameGeometry();
            const QSize size = geometry().size();
            if (frame.isValid() && size.width() > 0 && size.height() > 0)
                normalRect_ = QRect(frame.topLeft(), size);
        }
    }
    if (rememberWindow() && callbacks_.saveWindow) callbacks_.saveWindow();
}

void MapWindow::moveEvent(QMoveEvent* event) {
    QMainWindow::moveEvent(event);
    notifyWindowChanged();
}

void MapWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    notifyWindowChanged();
}

void MapWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event && event->type() == QEvent::WindowStateChange) notifyWindowChanged();
}

void MapWindow::keyPressEvent(QKeyEvent* event) {
    if (!event) {
        QMainWindow::keyPressEvent(event);
        return;
    }
    const bool ctrl = event->modifiers().testFlag(Qt::ControlModifier);
    if (ctrl) {
        switch (event->key()) {
        case Qt::Key_Home:
            if (callbacks_.recenter) callbacks_.recenter();
            event->accept();
            return;
        case Qt::Key_B:
            setSidebarVisible(!sidebarVisible());
            event->accept();
            return;
        case Qt::Key_Comma:
            if (callbacks_.openSettings) callbacks_.openSettings();
            event->accept();
            return;
        case Qt::Key_W:
            if (callbacks_.close) callbacks_.close();
            event->accept();
            return;
        case Qt::Key_Q:
            if (callbacks_.quit) callbacks_.quit();
            event->accept();
            return;
        // Ctrl+F opens map search in M5E.
        default:
            break;
        }
    }
    if (event->key() == Qt::Key_Escape) {
        if (callbacks_.select) callbacks_.select(hud::MapKey{});
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F10 && fileButton_) {
        fileButton_->showMenu();
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void MapWindow::closeEvent(QCloseEvent* event) {
    if (rememberWindow() && callbacks_.saveWindow) callbacks_.saveWindow();
    QMainWindow::closeEvent(event);
    if (callbacks_.close) callbacks_.close();
}

} // namespace hud::qt
