#include "settings_dialog.hpp"
#include "qt_util.hpp"

#include <QAbstractButton>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>

namespace hud::qt {
namespace {

QString fmt(const wchar_t* pattern, int value) {
    return toQString(format(pattern, value));
}

const QString kClosedLock = QString::fromUtf8("\xF0\x9F\x94\x92");
const QString kOpenLock = QString::fromUtf8("\xF0\x9F\x94\x93");

} // namespace

SettingsDialog::SettingsDialog(Config& config, Callbacks callbacks, QWidget* parent)
    : QDialog(parent), config_(config), callbacks_(std::move(callbacks)) {
    setModal(false);
    setMinimumSize(700, 560);
    resize(760, 640);
    startup_ = StartupShortcut::currentUser();
    runAtStartup_ = startup_.enabled();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("settingsTabs"));
    layout->addWidget(tabs_, 1);

    buildGeneralPage();
    buildReadingsPage();
    buildDisplayPage(false);
    buildDisplayPage(true);

    auto* buttons = new QHBoxLayout();
    showHudButton_ = new QPushButton(this);
    showHudButton_->setObjectName(QStringLiteral("showHudButton"));
    bindText(showHudButton_, L"S&how HUD");
    mapButton_ = new QPushButton(this);
    mapButton_->setObjectName(QStringLiteral("mapWindowButton"));
    bindText(mapButton_, L"Map window");
    aboutButton_ = new QPushButton(this);
    aboutButton_->setObjectName(QStringLiteral("aboutButton"));
    bindText(aboutButton_, L"&About && credits");
    closeButton_ = new QPushButton(this);
    closeButton_->setObjectName(QStringLiteral("closeSettingsButton"));
    bindText(closeButton_, L"Close window");
    buttons->addWidget(showHudButton_);
    buttons->addWidget(mapButton_);
    buttons->addWidget(aboutButton_);
    buttons->addStretch(1);
    buttons->addWidget(closeButton_);
    layout->addLayout(buttons);

    connect(showHudButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.showHud) callbacks_.showHud();
    });
    connect(mapButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.openMap) callbacks_.openMap();
    });
    connect(aboutButton_, &QPushButton::clicked, this, [this] {
        if (callbacks_.openAbout) callbacks_.openAbout();
    });
    connect(closeButton_, &QPushButton::clicked, this, [this] { close(); });

    retranslate();
    reloadStartup();
    sync();
}

SettingsDialog::~SettingsDialog() {
    if (searchTimer_) searchTimer_->stop();
    if (searchTask_.valid()) searchTask_.wait();
}

void SettingsDialog::bindText(QWidget* widget, const std::wstring& key) {
    if (!widget) return;
    textEntries_.push_back({widget, key});
}

void SettingsDialog::buildGeneralPage() {
    auto* page = new QWidget(tabs_);
    page->setObjectName(QStringLiteral("generalPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(10);

    auto* top = new QHBoxLayout();
    runAtStartupCheck_ = new QCheckBox(page);
    runAtStartupCheck_->setObjectName(QStringLiteral("runAtStartupCheck"));
    bindText(runAtStartupCheck_, L"Run at startup");
    runAtStartupCheck_->setEnabled(!startup_.path.empty());
    useUtcCheck_ = new QCheckBox(page);
    useUtcCheck_->setObjectName(QStringLiteral("useUtcCheck"));
    bindText(useUtcCheck_, L"Use UTC (Zulu)");
    top->addWidget(runAtStartupCheck_, 1);
    top->addWidget(useUtcCheck_, 1);
    layout->addLayout(top);

    connect(runAtStartupCheck_, &QCheckBox::clicked, this, [this](bool checked) {
        if (syncing_ || startup_.path.empty()) return;
        const bool requested = checked;
        const bool changed = startup_.setEnabled(requested);
        runAtStartup_ = startup_.enabled();
        reloadStartup();
        sync();
        if (!changed || runAtStartup_ != requested) {
            QMessageBox::warning(this, QStringLiteral("NORAD@home"),
                translated(config_, L"Could not update the startup shortcut. Check NORAD@home.lnk in shell:startup."));
        }
    });
    connect(useUtcCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncing_) return;
        lockLimit_ = false;
        config_.useUtc = on;
        notifyChanged();
    });

    auto* languageRow = new QHBoxLayout();
    auto* languageLabel = new QLabel(page);
    bindText(languageLabel, L"Language");
    languageCombo_ = new QComboBox(page);
    languageCombo_->setObjectName(QStringLiteral("languageCombo"));
    for (const auto& locale : locales)
        languageCombo_->addItem(toQString(locale.name));
    languageRow->addWidget(languageLabel);
    languageRow->addWidget(languageCombo_, 1);
    layout->addLayout(languageRow);
    connect(languageCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (syncing_ || index < 0 || index >= int(std::size(locales)) ||
            index == int(config_.language))
            return;
        config_.language = Language(index);
        lockLimit_ = false;
        retranslate();
        notifyChanged();
    });

    auto* unitRow = new QHBoxLayout();
    auto* unitLabel = new QLabel(page);
    bindText(unitLabel, L"Temperature unit");
    unitCButton_ = new QPushButton(QStringLiteral("°C"), page);
    unitCButton_->setObjectName(QStringLiteral("unitCButton"));
    unitCButton_->setCheckable(true);
    unitFButton_ = new QPushButton(QStringLiteral("°F"), page);
    unitFButton_->setObjectName(QStringLiteral("unitFButton"));
    unitFButton_->setCheckable(true);
    unitRow->addWidget(unitLabel);
    unitRow->addWidget(unitCButton_);
    unitRow->addWidget(unitFButton_);
    unitRow->addStretch(1);
    layout->addLayout(unitRow);
    connect(unitCButton_, &QPushButton::clicked, this, [this] {
        if (syncing_) return;
        lockLimit_ = false;
        config_.fahrenheit = false;
        notifyChanged();
    });
    connect(unitFButton_, &QPushButton::clicked, this, [this] {
        if (syncing_) return;
        lockLimit_ = false;
        config_.fahrenheit = true;
        notifyChanged();
    });

    alertsOnlyCheck_ = new QCheckBox(page);
    alertsOnlyCheck_->setObjectName(QStringLiteral("alertsOnlyCheck"));
    bindText(alertsOnlyCheck_, L"Alerts only");
    layout->addWidget(alertsOnlyCheck_);
    connect(alertsOnlyCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncing_) return;
        lockLimit_ = false;
        config_.alertsOnly = on;
        notifyChanged();
    });

    auto* rule = new QFrame(page);
    rule->setFrameShape(QFrame::HLine);
    rule->setFrameShadow(QFrame::Sunken);
    layout->addWidget(rule);

    auto* placeRow = new QHBoxLayout();
    auto* placeHeading = new QLabel(page);
    QFont headingFont = placeHeading->font();
    headingFont.setBold(true);
    placeHeading->setFont(headingFont);
    bindText(placeHeading, L"Current location");
    placeLabel_ = new QLabel(page);
    placeLabel_->setObjectName(QStringLiteral("currentPlaceLabel"));
    placeLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    placeLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    placeRow->addWidget(placeHeading);
    placeRow->addWidget(placeLabel_, 1);
    layout->addLayout(placeRow);

    auto* sharedLocation = new QLabel(page);
    sharedLocation->setWordWrap(true);
    bindText(sharedLocation, L"Weather, launches, aircraft, satellites and vessels share this location.");
    layout->addWidget(sharedLocation);

    auto* searchLabel = new QLabel(page);
    bindText(searchLabel, L"Find a city or postal code");
    layout->addWidget(searchLabel);

    auto* searchRow = new QHBoxLayout();
    cityEdit_ = new QLineEdit(page);
    cityEdit_->setObjectName(QStringLiteral("citySearchEdit"));
    cityEdit_->setMaxLength(100);
    searchButton_ = new QPushButton(page);
    searchButton_->setObjectName(QStringLiteral("citySearchButton"));
    bindText(searchButton_, L"Search");
    searchRow->addWidget(cityEdit_, 1);
    searchRow->addWidget(searchButton_);
    layout->addLayout(searchRow);
    connect(searchButton_, &QPushButton::clicked, this, [this] { startSearch(); });
    connect(cityEdit_, &QLineEdit::returnPressed, this, [this] { startSearch(); });

    cityResults_ = new QComboBox(page);
    cityResults_->setObjectName(QStringLiteral("cityResultsCombo"));
    layout->addWidget(cityResults_);
    connect(cityResults_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (syncing_ || searching_ || index <= 0 || index > int(searchResults_.size()))
            return;
        config_.place = searchResults_[size_t(index - 1)];
        searchNotice_.clear();
        if (config_.wantsWeather()) {
            weatherStatus_ = L"Updating forecast…";
            weatherFetched_ = 0;
        }
        notifyChanged();
    });

    statusLabel_ = new QLabel(page);
    statusLabel_->setObjectName(QStringLiteral("locationStatusLabel"));
    statusLabel_->setWordWrap(true);
    layout->addWidget(statusLabel_);

    auto* privacy = new QLabel(page);
    privacy->setWordWrap(true);
    bindText(privacy,
        L"Open-Meteo receives searches and weather coordinates, adsb.lol receives flight coordinates and Open Waters receives the marine search area. Launch and satellite distances stay local.");
    layout->addWidget(privacy);
    layout->addStretch(1);

    tabs_->addTab(page, QString());
}

void SettingsDialog::buildReadingsPage() {
    auto* page = new QWidget(tabs_);
    page->setObjectName(QStringLiteral("readingsPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* top = new QHBoxLayout();
    auto* modeLabel = new QLabel(page);
    bindText(modeLabel, L"Operating mode");
    modeCombo_ = new QComboBox(page);
    modeCombo_->setObjectName(QStringLiteral("modeCombo"));
    for (const wchar_t* mode : modes)
        modeCombo_->addItem(translated(config_, mode));
    top->addWidget(modeLabel);
    top->addWidget(modeCombo_);
    priorityCheck_ = new QCheckBox(page);
    priorityCheck_->setObjectName(QStringLiteral("eventPriorityCheck"));
    bindText(priorityCheck_, L"Event priority");
    tonesCheck_ = new QCheckBox(page);
    tonesCheck_->setObjectName(QStringLiteral("soundEffectsCheck"));
    bindText(tonesCheck_, L"Sound effects");
    top->addWidget(priorityCheck_);
    top->addWidget(tonesCheck_);
    top->addStretch(1);
    layout->addLayout(top);

    connect(modeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (syncing_ || index < 0 || index >= ModeCount) return;
        lockLimit_ = false;
        config_.selectMode(Mode(index));
        notifyChanged();
    });
    connect(priorityCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncing_) return;
        lockLimit_ = false;
        config_.priority = on;
        notifyChanged();
    });
    connect(tonesCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncing_) return;
        lockLimit_ = false;
        config_.tones = on;
        notifyChanged();
    });

    auto* body = new QHBoxLayout();
    body->setSpacing(10);
    auto* nav = new QVBoxLayout();
    nav->setSpacing(6);
    toggleAllButton_ = new QPushButton(page);
    toggleAllButton_->setObjectName(QStringLiteral("toggleAllReadings"));
    nav->addWidget(toggleAllButton_);
    connect(toggleAllButton_, &QPushButton::clicked, this, [this] {
        if (syncing_) return;
        lockLimit_ = false;
        config_.setAllReadings(!config_.anyReading());
        notifyChanged();
    });
    for (int i = 0; i < ModeCount - 1; ++i) {
        auto* button = new QPushButton(page);
        button->setObjectName(QStringLiteral("readingCategory_%1").arg(i));
        bindText(button, modes[i + 1]);
        nav->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, i] {
            if (i >= 0 && i < int(categoryAnchors_.size()) && categoryAnchors_[size_t(i)] &&
                readingsScroll_) {
                readingsScroll_->ensureWidgetVisible(categoryAnchors_[size_t(i)], 0, 10);
            }
        });
    }
    nav->addStretch(1);
    body->addLayout(nav);

    readingsScroll_ = new QScrollArea(page);
    readingsScroll_->setObjectName(QStringLiteral("readingsScroll"));
    readingsScroll_->setWidgetResizable(true);
    readingsContent_ = new QWidget(readingsScroll_);
    readingsContent_->setObjectName(QStringLiteral("readingsContent"));
    auto* content = new QVBoxLayout(readingsContent_);
    content->setContentsMargins(8, 4, 12, 12);
    content->setSpacing(5);
    readingsScroll_->setWidget(readingsContent_);
    body->addWidget(readingsScroll_, 1);
    layout->addLayout(body, 1);

    warningLabel_ = new QLabel(page);
    warningLabel_->setObjectName(QStringLiteral("readingsWarning"));
    warningLabel_->setWordWrap(true);
    layout->addWidget(warningLabel_);

    auto addSection = [this, content](int categoryIndex) {
        content->addSpacing(8);
        auto* heading = new QLabel(readingsContent_);
        QFont font = heading->font();
        font.setBold(true);
        heading->setFont(font);
        heading->setObjectName(QStringLiteral("section_%1").arg(categoryIndex));
        bindText(heading, modes[categoryIndex + 1]);
        content->addWidget(heading);
        categoryAnchors_.push_back(heading);
    };

    auto makeReadingCell = [this](Metric id, QWidget* parent) -> QWidget* {
        auto* cell = new QWidget(parent);
        auto* row = new QHBoxLayout(cell);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        auto* check = new QCheckBox(cell);
        check->setObjectName(QStringLiteral("reading_%1").arg(int(id)));
        row->addWidget(check, 1);
        QPushButton* lock = nullptr;
        if (int(id) < int(ReadingEnd) && !mapOnly(id)) {
            lock = new QPushButton(cell);
            lock->setObjectName(QStringLiteral("lock_%1").arg(int(id)));
            lock->setCheckable(true);
            lock->setFixedWidth(32);
            row->addWidget(lock);
            connect(lock, &QPushButton::clicked, this, [this, id] {
                if (syncing_ || !config_.readingOn(id)) return;
                const auto screens = callbacks_.screens ? callbacks_.screens() : std::vector<Screen>{};
                Grid grid{0, std::clamp(config_.columns, 1, maxGrid),
                          std::clamp(config_.rows, 1, maxGrid)};
                for (const auto& screen : screens) {
                    if (screen.id == config_.monitor) {
                        grid = fitGrid(screen, config_);
                        break;
                    }
                }
                lockLimit_ = !config_.toggleLock(id, grid.capacity(),
                                                  grid.columns * grid.lanes());
                notifyChanged();
            });
        }
        readingRows_.push_back({id, check, lock});
        connect(check, &QCheckBox::toggled, this, [this, id](bool on) {
            if (syncing_) return;
            lockLimit_ = false;
            config_.setReading(id, on);
            notifyChanged();
        });
        return cell;
    };

    auto addPair = [this, content, &makeReadingCell](Metric a, Metric b) {
        auto* row = new QWidget(readingsContent_);
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        line->setSpacing(8);
        line->addWidget(makeReadingCell(a, row), 1);
        line->addWidget(makeReadingCell(b, row), 1);
        content->addWidget(row);
    };

    auto addReading = [this, content, &makeReadingCell](Metric id) {
        content->addWidget(makeReadingCell(id, readingsContent_));
    };

    auto addOption = [this, content](QWidget* check, bool indent) {
        auto* wrapper = new QWidget(readingsContent_);
        auto* row = new QHBoxLayout(wrapper);
        row->setContentsMargins(indent ? 18 : 0, 0, 0, 0);
        row->addWidget(check, 1);
        content->addWidget(wrapper);
    };
    auto optionCheck = [this](const wchar_t* key, const QString& name,
                              std::function<void(bool)> setter) -> QCheckBox* {
        auto* check = new QCheckBox(readingsContent_);
        check->setObjectName(QStringLiteral("option_") + name);
        bindText(check, key);
        connect(check, &QCheckBox::toggled, this, [this, setter](bool on) {
            if (syncing_) return;
            lockLimit_ = false;
            setter(on);
            notifyChanged();
        });
        return check;
    };
    // 0: System.
    addSection(0);
    addPair(Cpu, Ram);
    addPair(Gpu, Disk);
    addPair(SystemInfo, Processes);
    addPair(Audio, Idle);
    addPair(MusicBar, Battery);
    addPair(MeterBar, GraphBar);

    // 1: Hardware.
    addSection(1);
    addPair(Temperatures, Fans);
    for (const auto& spec : channels) {
        if (spec.group == HardwareGroup && !mapOnly(spec.id))
            addReading(spec.id);
    }

    // 2: Network.
    addSection(2);
    addPair(Rx, Tx);
    {
        auto* row = new QWidget(readingsContent_);
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        line->addWidget(makeReadingCell(Adapter, row), 1);
        publicIpCheck_ = optionCheck(L"Public IP", QStringLiteral("PublicIp"),
            [this](bool on) { config_.publicIp = on; });
        line->addWidget(publicIpCheck_, 1);
        content->addWidget(row);
    }
    for (const auto& spec : channels) {
        if (spec.group == NetworkGroup && !mapOnly(spec.id))
            addReading(spec.id);
    }

    // 3: Traffic.
    addSection(3);
    addReading(Aircraft);
    airMapCheck_ = optionCheck(L"Flight map", QStringLiteral("AirMap"),
        [this](bool on) { config_.aircraftMap = on; });
    addOption(airMapCheck_, true);
    governmentOnlyCheck_ = optionCheck(L"Government aircraft only", QStringLiteral("GovernmentOnly"),
        [this](bool on) { config_.governmentAircraftOnly = on; });
    addOption(governmentOnlyCheck_, true);
    addReading(Marine);
    marineMapCheck_ = optionCheck(L"Marine map", QStringLiteral("MarineMap"),
        [this](bool on) { config_.marineMap = on; });
    addOption(marineMapCheck_, true);
    hideStationaryCheck_ = optionCheck(L"Hide stationary vessels", QStringLiteral("HideStationary"),
        [this](bool on) { config_.hideStationary = on; });
    addOption(hideStationaryCheck_, true);
    {
        auto* credit = new QPushButton(readingsContent_);
        credit->setObjectName(QStringLiteral("marineCreditButton"));
        credit->setFlat(true);
        bindText(credit, L"Data: AISHub contributors   ·   www.aishub.net ↗");
        connect(credit, &QPushButton::clicked, this, [] {
            QDesktopServices::openUrl(QUrl(QStringLiteral("https://www.aishub.net/")));
        });
        addOption(credit, true);
    }
    for (const auto& spec : channels) {
        if (spec.group == TrafficGroup && !mapOnly(spec.id)) {
            addReading(spec.id);
            if (spec.id == Road) {
                addReading(channel(Roads).id);
                addReading(channel(RoadCameras).id);
            }
        }
    }

    // 4: Radio.
    addSection(4);
    for (const auto& spec : channels) {
        if (spec.group == RadioGroup && !mapOnly(spec.id))
            addReading(spec.id);
    }
    {
        auto* heading = new QLabel(readingsContent_);
        QFont font = heading->font();
        font.setBold(true);
        heading->setFont(font);
        bindText(heading, L"Repeater filters");
        content->addSpacing(6);
        content->addWidget(heading);
        auto* filters = new QWidget(readingsContent_);
        auto* grid = new QGridLayout(filters);
        grid->setContentsMargins(0, 0, 0, 0);
        const wchar_t* keys[] = {L"FM", L"DMR", L"D-STAR", L"Fusion", L"2 m", L"70 cm", L"Other"};
        for (int k = 0; k < 7; ++k) {
            auto* check = new QCheckBox(filters);
            check->setObjectName(QStringLiteral("radioFilter_%1").arg(k));
            bindText(check, keys[k]);
            connect(check, &QCheckBox::toggled, this, [this, k](bool) {
                if (syncing_) return;
                lockLimit_ = false;
                const bool bands = k >= 4;
                const unsigned toggle = 1u << (bands ? (k - 4) : k);
                auto& bits = bands ? config_.radioBands : config_.radioModes;
                if (bits != toggle) bits ^= toggle;
                notifyChanged();
            });
            radioFilterChecks_.push_back(check);
            grid->addWidget(check, k / 4, k % 4);
        }
        content->addWidget(filters);
    }

    // 5: Space (launch options stay inside this section, like legacy).
    addSection(5);
    addReading(LaunchBar);
    spaceXOnlyCheck_ = optionCheck(L"SpaceX only", QStringLiteral("SpaceXOnly"),
        [this](bool on) { config_.spaceXOnly = on; });
    addOption(spaceXOnlyCheck_, true);
    hideEmptyCheck_ = optionCheck(L"Hide strip when no launches match", QStringLiteral("HideEmpty"),
        [this](bool on) { config_.hideEmptyLaunches = on; });
    addOption(hideEmptyCheck_, true);
    {
        auto* radiusRow = new QWidget(readingsContent_);
        auto* row = new QHBoxLayout(radiusRow);
        row->setContentsMargins(18, 0, 0, 0);
        auto* label = new QLabel(radiusRow);
        bindText(label, L"Search radius");
        launchRadiusCombo_ = new QComboBox(radiusRow);
        launchRadiusCombo_->setObjectName(QStringLiteral("launchRadiusCombo"));
        for (int value : launchRadii)
            launchRadiusCombo_->addItem(fmt(config_.tr(L"%d miles"), value));
        row->addWidget(label);
        row->addWidget(launchRadiusCombo_, 1);
        content->addWidget(radiusRow);
        connect(launchRadiusCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this](int index) {
            if (syncing_ || index < 0 || index >= int(std::size(launchRadii))) return;
            lockLimit_ = false;
            config_.launchRadius = launchRadii[index];
            notifyChanged();
        });
    }
    addReading(Satellites);
    hideStarlinkCheck_ = optionCheck(L"Hide Starlink", QStringLiteral("HideStarlink"),
        [this](bool on) { config_.hideStarlink = on; });
    addOption(hideStarlinkCheck_, true);
    hideNoradCheck_ = optionCheck(L"Hide NORAD-only satellites", QStringLiteral("HideNorad"),
        [this](bool on) { config_.hideNorad = on; });
    addOption(hideNoradCheck_, true);
    satelliteMapCheck_ = optionCheck(L"Ground map with cities", QStringLiteral("SatelliteMap"),
        [this](bool on) { config_.satelliteMap = on; });
    addOption(satelliteMapCheck_, true);
    for (const auto& spec : channels) {
        if (spec.group == SpaceGroup && !mapOnly(spec.id))
            addReading(spec.id);
    }

    // 6: Environment.
    addSection(6);
    addPair(Weather, Weekly);
    for (const auto& spec : channels) {
        if (spec.group == EarthGroup && !mapOnly(spec.id))
            addReading(spec.id);
    }

    // 7: Time and place.
    addSection(7);
    addPair(Clock, LocalDate);
    addReading(Uptime);
    for (const auto& spec : channels) {
        if (spec.group == TimeGroup && !mapOnly(spec.id))
            addReading(spec.id);
    }

    // 8: Infrastructure.
    addSection(8);
    addReading(PcPower);
    addReading(EnergyUse);
    for (const auto& spec : channels) {
        if (spec.group == InfrastructureGroup && spec.id != PcPower &&
            spec.id != EnergyUse && !mapOnly(spec.id))
            addReading(spec.id);
    }

    // 9: News.
    addSection(9);
    for (const auto& spec : channels) {
        if (spec.group == NewsGroup && !mapOnly(spec.id))
            addReading(spec.id);
    }

    content->addStretch(1);

    tabs_->addTab(page, QString());
}

void SettingsDialog::buildDisplayPage(bool saver) {
    DisplayControls& c = saver ? saver_ : widget_;
    c.saver = saver;
    const QString prefix = saver ? QStringLiteral("saver") : QStringLiteral("widget");
    auto* page = new QWidget(tabs_);
    page->setObjectName(saver ? QStringLiteral("saverPage") : QStringLiteral("widgetPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(10);

    auto makeField = [this, page](const wchar_t* key, QWidget* control,
                                  const QString& name) -> QWidget* {
        auto* box = new QWidget(page);
        auto* column = new QVBoxLayout(box);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4);
        auto* label = new QLabel(box);
        if (!name.isEmpty()) label->setObjectName(name + QStringLiteral("Label"));
        bindText(label, key);
        column->addWidget(label);
        column->addWidget(control);
        return box;
    };

    if (!saver) {
        c.widgetModeCheck = new QCheckBox(page);
        c.widgetModeCheck->setObjectName(prefix + QStringLiteral("ModeCheck"));
        bindText(c.widgetModeCheck, L"Widget mode");
        layout->addWidget(c.widgetModeCheck);
        connect(c.widgetModeCheck, &QCheckBox::toggled, this, [this](bool checked) {
            if (syncing_) return;
            config_.windowed = !checked;
            notifyDisplayChanged(false);
        });
    }

    // Primary color and brightness.
    auto* colorRow = new QHBoxLayout();
    auto* colorBox = new QWidget(page);
    auto* colorColumn = new QVBoxLayout(colorBox);
    colorColumn->setContentsMargins(0, 0, 0, 0);
    colorColumn->setSpacing(4);
    auto* colorLabel = new QLabel(colorBox);
    colorLabel->setObjectName(prefix + QStringLiteral("PrimaryColorLabel"));
    bindText(colorLabel, L"Primary color");
    colorColumn->addWidget(colorLabel);
    auto* colorButtons = new QHBoxLayout();
    colorButtons->setSpacing(6);
    c.colorButton = new QPushButton(colorBox);
    c.colorButton->setObjectName(prefix + QStringLiteral("ColorButton"));
    bindText(c.colorButton, L"Choose color");
    c.resetColorButton = new QPushButton(colorBox);
    c.resetColorButton->setObjectName(prefix + QStringLiteral("ResetColorButton"));
    bindText(c.resetColorButton, L"Reset");
    colorButtons->addWidget(c.colorButton);
    colorButtons->addWidget(c.resetColorButton);
    colorButtons->addStretch(1);
    colorColumn->addLayout(colorButtons);
    colorRow->addWidget(colorBox, 1);

    auto* brightnessBox = new QWidget(page);
    auto* brightnessColumn = new QVBoxLayout(brightnessBox);
    brightnessColumn->setContentsMargins(0, 0, 0, 0);
    brightnessColumn->setSpacing(4);
    auto* brightnessHeader = new QHBoxLayout();
    auto* brightnessLabel = new QLabel(brightnessBox);
    brightnessLabel->setObjectName(prefix + QStringLiteral("BrightnessLabel"));
    bindText(brightnessLabel, L"Brightness");
    c.brightnessValue = new QLabel(brightnessBox);
    c.brightnessValue->setObjectName(prefix + QStringLiteral("BrightnessValue"));
    c.brightnessValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    c.brightnessValue->setMinimumWidth(48);
    brightnessHeader->addWidget(brightnessLabel);
    brightnessHeader->addStretch(1);
    brightnessHeader->addWidget(c.brightnessValue);
    brightnessColumn->addLayout(brightnessHeader);
    c.brightnessSlider = new QSlider(Qt::Horizontal, brightnessBox);
    c.brightnessSlider->setObjectName(prefix + QStringLiteral("BrightnessSlider"));
    c.brightnessSlider->setRange(20, 100);
    c.brightnessSlider->setSingleStep(1);
    c.brightnessSlider->setPageStep(5);
    c.brightnessSlider->setTickPosition(QSlider::TicksBelow);
    c.brightnessSlider->setTickInterval(10);
    brightnessColumn->addWidget(c.brightnessSlider);
    colorRow->addWidget(brightnessBox, 1);
    layout->addLayout(colorRow);

    connect(c.colorButton, &QPushButton::clicked, this, [this, saver] {
        DisplayOptions& display = displayOptions(saver);
        const QColor picked = QColorDialog::getColor(
            toQColor(display.color), this, translated(config_, L"Choose color"));
        if (!picked.isValid()) return;
        display.color = rgb(unsigned(picked.red()), unsigned(picked.green()),
                            unsigned(picked.blue()));
        notifyDisplayChanged(saver);
    });
    connect(c.resetColorButton, &QPushButton::clicked, this, [this, saver] {
        DisplayOptions& display = displayOptions(saver);
        display.color = display.skinPrimary();
        notifyDisplayChanged(saver);
    });
    connect(c.brightnessSlider, &QSlider::valueChanged, this, [this, saver](int value) {
        if (syncing_) return;
        displayOptions(saver).brightness = value;
        notifyDisplayChanged(saver);
    });

    // Monitor and widget-only anchor corner.
    auto* monitorRow = new QHBoxLayout();
    c.monitorCombo = new QComboBox(page);
    c.monitorCombo->setObjectName(prefix + QStringLiteral("MonitorCombo"));
    monitorRow->addWidget(makeField(L"Monitor", c.monitorCombo,
                                    prefix + QStringLiteral("Monitor")), 1);
    if (!saver) {
        c.cornerCombo = new QComboBox(page);
        c.cornerCombo->setObjectName(prefix + QStringLiteral("CornerCombo"));
        for (const wchar_t* label : corners)
            c.cornerCombo->addItem(translated(config_, label));
        monitorRow->addWidget(makeField(L"Anchor corner", c.cornerCombo,
                                        prefix + QStringLiteral("Corner")), 1);
    }
    layout->addLayout(monitorRow);
    connect(c.monitorCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this, saver, &c](int index) {
        if (syncing_ || index < 0) return;
        displayOptions(saver).monitor =
            toWString(c.monitorCombo->itemData(index).toString());
        notifyDisplayChanged(saver);
    });
    if (c.cornerCombo) {
        connect(c.cornerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this](int index) {
            if (syncing_ || index < 0 || index >= 4) return;
            config_.corner = index;
            notifyDisplayChanged(false);
        });
    }

    auto addScale = [page](const QString& name) {
        auto* combo = new QComboBox(page);
        combo->setObjectName(name);
        for (int value : scales) {
            combo->addItem(QStringLiteral("%1%    ·    %2 px")
                               .arg(value).arg(320 * value / 100));
        }
        return combo;
    };
    auto connectScale = [this, saver](QComboBox* combo) {
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this, saver](int index) {
            if (syncing_ || index < 0 || index >= int(std::size(scales))) return;
            displayOptions(saver).scale = scales[index];
            notifyDisplayChanged(saver);
        });
    };

    if (!saver) {
        auto* placementRow = new QHBoxLayout();
        c.scaleCombo = addScale(prefix + QStringLiteral("ScaleCombo"));
        placementRow->addWidget(makeField(L"UI scale", c.scaleCombo,
                                          prefix + QStringLiteral("Scale")), 1);
        c.marginCombo = new QComboBox(page);
        c.marginCombo->setObjectName(prefix + QStringLiteral("MarginCombo"));
        for (int value = 0; value <= 120; value += 5)
            c.marginCombo->addItem(QStringLiteral("%1 px").arg(value));
        placementRow->addWidget(makeField(L"Edge margin", c.marginCombo,
                                          prefix + QStringLiteral("Margin")), 1);
        layout->addLayout(placementRow);
        connectScale(c.scaleCombo);
        connect(c.marginCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this](int index) {
            if (syncing_ || index < 0) return;
            config_.margin = index * 5;
            notifyDisplayChanged(false);
        });

        auto* gridRow = new QHBoxLayout();
        auto makeDimension = [this, page, &gridRow, &prefix](
                                 const wchar_t* key, const QString& name,
                                 QSlider*& slider, QLabel*& readout) {
            auto* box = new QWidget(page);
            auto* column = new QVBoxLayout(box);
            column->setContentsMargins(0, 0, 0, 0);
            column->setSpacing(4);
            auto* header = new QHBoxLayout();
            auto* label = new QLabel(box);
            label->setObjectName(prefix + name + QStringLiteral("Label"));
            bindText(label, key);
            readout = new QLabel(box);
            readout->setObjectName(prefix + name + QStringLiteral("Value"));
            readout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            header->addWidget(label);
            header->addStretch(1);
            header->addWidget(readout);
            column->addLayout(header);
            slider = new QSlider(Qt::Horizontal, box);
            slider->setObjectName(prefix + name + QStringLiteral("Slider"));
            slider->setRange(1, maxGrid);
            slider->setSingleStep(1);
            slider->setPageStep(1);
            slider->setTickPosition(QSlider::TicksBelow);
            slider->setTickInterval(1);
            column->addWidget(slider);
            gridRow->addWidget(box, 1);
        };
        makeDimension(L"Width", QStringLiteral("Columns"),
                      c.columnsSlider, c.columnsValue);
        makeDimension(L"Height", QStringLiteral("Rows"),
                      c.rowsSlider, c.rowsValue);
        layout->addLayout(gridRow);
        connect(c.columnsSlider, &QSlider::valueChanged, this, [this](int value) {
            if (syncing_) return;
            config_.columns = std::clamp(value, 1, maxGrid);
            notifyDisplayChanged(false);
        });
        connect(c.rowsSlider, &QSlider::valueChanged, this, [this](int value) {
            if (syncing_) return;
            config_.rows = std::clamp(value, 1, maxGrid);
            notifyDisplayChanged(false);
        });
    }

    // Switching pace.
    auto* paceRow = new QHBoxLayout();
    c.switchCombo = new QComboBox(page);
    c.switchCombo->setObjectName(prefix + QStringLiteral("SwitchCombo"));
    for (int seconds : switchIntervals) {
        QString text;
        if (seconds == originalSwitchSeconds)
            text = translated(config_, L"~4 s per shuffle (original)");
        else if (seconds < 60)
            text = toQString(format(config_.tr(L"~%d s per shuffle"), seconds));
        else
            text = toQString(format(config_.tr(
                L"~%d min per shuffle"), seconds / 60));
        c.switchCombo->addItem(text, seconds);
    }
    paceRow->addWidget(makeField(L"Switching pace", c.switchCombo,
                                 prefix + QStringLiteral("Switch")), 1);
    layout->addLayout(paceRow);
    connect(c.switchCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this, saver](int index) {
        if (syncing_ || index < 0 || index >= int(std::size(switchIntervals)))
            return;
        displayOptions(saver).switchSeconds = switchIntervals[index];
        notifyDisplayChanged(saver);
    });

    // Shuffle controls: Widget has an immediate action plus automatic shuffle;
    // Screen Saver has the single automatic shuffle switch.
    auto* shuffleRow = new QHBoxLayout();
    if (!saver) {
        c.shuffleNowButton = new QPushButton(page);
        c.shuffleNowButton->setObjectName(prefix + QStringLiteral("ShuffleNowButton"));
        bindText(c.shuffleNowButton, L"Shuffle sections");
        shuffleRow->addWidget(c.shuffleNowButton);
        connect(c.shuffleNowButton, &QPushButton::clicked, this, [this] {
            if (callbacks_.shuffleNow) callbacks_.shuffleNow();
        });
    }
    c.shuffleCheck = new QCheckBox(page);
    c.shuffleCheck->setObjectName(prefix + QStringLiteral("ShuffleCheck"));
    bindText(c.shuffleCheck, saver ? L"Shuffle sections" : L"Automatic shuffle");
    shuffleRow->addWidget(c.shuffleCheck);
    shuffleRow->addStretch(1);
    layout->addLayout(shuffleRow);
    connect(c.shuffleCheck, &QCheckBox::toggled, this, [this, saver](bool on) {
        if (syncing_) return;
        displayOptions(saver).shuffle = on;
        notifyDisplayChanged(saver);
    });

    c.animateCheck = new QCheckBox(page);
    c.animateCheck->setObjectName(prefix + QStringLiteral("AnimateCheck"));
    bindText(c.animateCheck, L"Fade between readings");
    layout->addWidget(c.animateCheck);
    connect(c.animateCheck, &QCheckBox::toggled, this, [this, saver](bool on) {
        if (syncing_) return;
        displayOptions(saver).animate = on;
        notifyDisplayChanged(saver);
    });

    auto* mapRow = new QHBoxLayout();
    c.fullMapCheck = new QCheckBox(page);
    c.fullMapCheck->setObjectName(prefix + QStringLiteral("FullMapCheck"));
    bindText(c.fullMapCheck, L"Full size map");
    mapRow->addWidget(c.fullMapCheck);
    mapRow->addStretch(1);
    c.perReadingLabel = new QLabel(page);
    c.perReadingLabel->setObjectName(prefix + QStringLiteral("PerReadingLabel"));
    bindText(c.perReadingLabel, L"Per reading");
    mapRow->addWidget(c.perReadingLabel);
    c.mapHighlightsSpin = new QSpinBox(page);
    c.mapHighlightsSpin->setObjectName(prefix + QStringLiteral("MapHighlightsSpin"));
    c.mapHighlightsSpin->setRange(1, int(mapFeedLimit));
    c.mapHighlightsSpin->setValue(int(mapFeedLimit) > 8 ? 8 : 1);
    mapRow->addWidget(c.mapHighlightsSpin);
    layout->addLayout(mapRow);
    connect(c.fullMapCheck, &QCheckBox::toggled, this, [this, saver](bool on) {
        if (syncing_) return;
        displayOptions(saver).fullMap = on;
        notifyDisplayChanged(saver);
    });
    connect(c.mapHighlightsSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this, saver](int value) {
        if (syncing_) return;
        DisplayOptions& display = displayOptions(saver);
        if (value < 1 || value > int(mapFeedLimit) ||
            value == int(display.mapStopLimit()))
            return;
        display.mapHighlights = value;
        notifyDisplayChanged(saver);
    });

    // UI scale on the saver page shares this row with Skin; the widget's
    // scale is beside edge margin above.
    auto* styleRow = new QHBoxLayout();
    if (saver) {
        c.scaleCombo = addScale(prefix + QStringLiteral("ScaleCombo"));
        styleRow->addWidget(makeField(L"UI scale", c.scaleCombo,
                                      prefix + QStringLiteral("Scale")), 1);
        connectScale(c.scaleCombo);
    }
    c.skinCombo = new QComboBox(page);
    c.skinCombo->setObjectName(prefix + QStringLiteral("SkinCombo"));
    {
        const auto& list = skins();
        auto addSkin = [this, &c, &list](size_t index) {
            if (index >= list.size()) return;
            c.skinCombo->addItem(
                translated(config_, list[index].name.c_str()), int(index));
        };
        addSkin(Skin::Default);
        if (list.size() > Skin::Quasar) addSkin(Skin::Quasar);
        for (size_t i = 1; i < list.size(); ++i)
            if (i != Skin::Quasar) addSkin(i);
    }
    styleRow->addWidget(makeField(L"Skin", c.skinCombo,
                                  prefix + QStringLiteral("Skin")), 1);
    if (!saver) styleRow->addStretch(1);
    layout->addLayout(styleRow);
    connect(c.skinCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this, saver, &c](int index) {
        if (syncing_ || index < 0) return;
        const int selected = c.skinCombo->itemData(index).toInt();
        const auto& list = skins();
        if (selected < 0 || selected >= int(list.size())) return;
        DisplayOptions& display = displayOptions(saver);
        display.skin = size_t(selected);
        display.color = display.skinPrimary();
        notifyDisplayChanged(saver);
    });

    if (saver) {
        c.testButton = new QPushButton(page);
        c.testButton->setObjectName(prefix + QStringLiteral("TestButton"));
        bindText(c.testButton, L"Test");
        connect(c.testButton, &QPushButton::clicked, this, [this] {
            if (callbacks_.testSaver) callbacks_.testSaver();
        });
        layout->addWidget(c.testButton, 0, Qt::AlignLeft);
    }
    layout->addStretch(1);
    tabs_->addTab(page, QString());
}

void SettingsDialog::updateTexts() {
    for (const auto& entry : textEntries_) {
        const QString text = translated(config_, entry.second);
        if (auto* label = qobject_cast<QLabel*>(entry.first))
            label->setText(text);
        else if (auto* button = qobject_cast<QAbstractButton*>(entry.first))
            button->setText(text);
    }
}

void SettingsDialog::updateReadingTexts() {
    for (auto& row : readingRows_) {
        const wchar_t* key = readingName(row.metric);
        if (row.metric == Clock && config_.useUtc) key = L"UTC clock";
        row.check->setText(translated(config_, key));
        if (row.lock) {
            const bool locked = row.lock->isChecked();
            row.lock->setText(locked ? kClosedLock : kOpenLock);
        }
    }
}

void SettingsDialog::populateMonitorCombo(QComboBox* combo,
                                          const std::wstring& monitor) {
    if (!combo) return;
    QSignalBlocker blocker(combo);
    combo->clear();
    combo->addItem(translated(config_, L"Primary display"), QString());
    int selected = 0;
    const auto displays = callbacks_.screens ? callbacks_.screens()
                                             : std::vector<Screen>{};
    for (size_t i = 0; i < displays.size(); ++i) {
        const auto& screen = displays[i];
        const long width = long(screen.work.right - screen.work.left);
        const long height = long(screen.work.bottom - screen.work.top);
        combo->addItem(
            toQString(format(config_.tr(L"Display %u   ·   %ld × %ld"),
                             unsigned(i + 1), width, height)),
            toQString(screen.id));
        if (screen.id == monitor) selected = int(i) + 1;
    }
    combo->setCurrentIndex(selected);
}

void SettingsDialog::updateDisplayTexts(bool saver) {
    DisplayControls& c = saver ? saver_ : widget_;
    if (c.cornerCombo) {
        QSignalBlocker blocker(c.cornerCombo);
        for (int i = 0; i < c.cornerCombo->count() && i < 4; ++i)
            c.cornerCombo->setItemText(i, translated(config_, corners[i]));
    }
    if (c.switchCombo) {
        QSignalBlocker blocker(c.switchCombo);
        for (int i = 0; i < c.switchCombo->count() &&
                        i < int(std::size(switchIntervals)); ++i) {
            const int seconds = switchIntervals[i];
            QString text;
            if (seconds == originalSwitchSeconds)
                text = translated(config_, L"~4 s per shuffle (original)");
            else if (seconds < 60)
                text = toQString(format(config_.tr(L"~%d s per shuffle"), seconds));
            else
                text = toQString(format(config_.tr(
                    L"~%d min per shuffle"), seconds / 60));
            c.switchCombo->setItemText(i, text);
        }
    }
    if (c.skinCombo) {
        QSignalBlocker blocker(c.skinCombo);
        const auto& list = skins();
        for (int i = 0; i < c.skinCombo->count(); ++i) {
            const int index = c.skinCombo->itemData(i).toInt();
            if (index >= 0 && index < int(list.size()))
                c.skinCombo->setItemText(
                    i, translated(config_, list[size_t(index)].name.c_str()));
        }
    }
    if (c.monitorCombo)
        populateMonitorCombo(c.monitorCombo, displayOptions(saver).monitor);
    if (c.perReadingLabel) {
        c.perReadingLabel->setText(
            translated(config_, L"Per reading") +
            QStringLiteral(" (1–%1)").arg(int(mapFeedLimit)));
    }
}

void SettingsDialog::updateColorIcon(bool saver) {
    DisplayControls& c = saver ? saver_ : widget_;
    if (!c.colorButton) return;
    QPixmap swatch(16, 16);
    swatch.fill(toQColor(displayOptions(saver).color));
    c.colorButton->setIcon(QIcon(swatch));
    c.colorButton->setIconSize(QSize(16, 16));
}

void SettingsDialog::updateDimensionLabels(bool saver) {
    if (saver) return;
    DisplayControls& c = widget_;
    if (!c.columnsValue || !c.rowsValue) return;
    const auto displays = callbacks_.screens ? callbacks_.screens()
                                             : std::vector<Screen>{};
    if (displays.empty()) {
        c.columnsValue->clear();
        c.rowsValue->clear();
        return;
    }
    Screen target = displays.front();
    for (const auto& screen : displays) {
        if (screen.id == config_.monitor) {
            target = screen;
            break;
        }
    }
    const Grid grid = fitGrid(target, config_);
    auto readout = [](int requested, int actual, int pixels) {
        if (requested == actual)
            return toQString(format(L"%d×  ·  %d px", actual, pixels));
        return toQString(format(L"%d× → %d× · %d px", requested, actual, pixels));
    };
    c.columnsValue->setText(readout(config_.columns, grid.columns, grid.width()));
    c.rowsValue->setText(readout(config_.rows, grid.rows, grid.height()));
}

void SettingsDialog::updateDisplayPage(bool saver) {
    DisplayControls& c = saver ? saver_ : widget_;
    DisplayOptions& display = displayOptions(saver);
    if (c.widgetModeCheck) c.widgetModeCheck->setChecked(!config_.windowed);
    updateColorIcon(saver);
    if (c.brightnessSlider) c.brightnessSlider->setValue(display.brightness);
    if (c.brightnessValue)
        c.brightnessValue->setText(QStringLiteral("%1%").arg(display.brightness));
    if (c.monitorCombo)
        populateMonitorCombo(c.monitorCombo, display.monitor);
    if (c.cornerCombo)
        c.cornerCombo->setCurrentIndex(std::clamp(config_.corner, 0, 3));
    if (c.scaleCombo) {
        int selected = 0;
        for (int i = 0; i < int(std::size(scales)); ++i) {
            if (scales[i] == display.scale) {
                selected = i;
                break;
            }
        }
        c.scaleCombo->setCurrentIndex(selected);
    }
    if (c.marginCombo) {
        const int selected = std::clamp(config_.margin / 5, 0,
                                        std::max(0, c.marginCombo->count() - 1));
        c.marginCombo->setCurrentIndex(selected);
    }
    if (c.columnsSlider)
        c.columnsSlider->setValue(std::clamp(config_.columns, 1, maxGrid));
    if (c.rowsSlider)
        c.rowsSlider->setValue(std::clamp(config_.rows, 1, maxGrid));
    updateDimensionLabels(saver);
    if (c.switchCombo) {
        int selected = 0;
        for (int i = 0; i < int(std::size(switchIntervals)); ++i) {
            if (switchIntervals[i] == display.switchSeconds) {
                selected = i;
                break;
            }
        }
        c.switchCombo->setCurrentIndex(selected);
    }
    if (c.shuffleCheck) c.shuffleCheck->setChecked(display.shuffle);
    if (c.animateCheck) c.animateCheck->setChecked(display.animate);
    if (c.fullMapCheck) c.fullMapCheck->setChecked(display.fullMap);
    if (c.mapHighlightsSpin)
        c.mapHighlightsSpin->setValue(int(display.mapStopLimit()));
    if (c.skinCombo) {
        int selected = 0;
        for (int i = 0; i < c.skinCombo->count(); ++i) {
            if (c.skinCombo->itemData(i).toInt() == int(display.skin)) {
                selected = i;
                break;
            }
        }
        c.skinCombo->setCurrentIndex(selected);
    }
}

void SettingsDialog::updateStatus() {
    if (!statusLabel_ || !searchButton_ || !cityResults_) return;
    QString text;
    if (searching_)
        text = translated(config_, L"Looking up cities…");
    else if (!searchNotice_.empty())
        text = translated(config_, searchNotice_);
    else if (!config_.wantsWeather())
        text = translated(config_, L"Weather is off.");
    else if (!weatherStatus_.empty())
        text = translated(config_, weatherStatus_);
    else if (weatherFetched_) {
        const CalendarTime shown = config_.displayTime(weatherFetched_);
        text = toQString(format(config_.tr(
            L"Forecast updated at %02d:%02d. Hourly updates. Rain shows each day's highest hourly chance."),
            int(shown.wHour), int(shown.wMinute)));
    }
    statusLabel_->setText(text);
    searchButton_->setEnabled(!searching_);
    cityResults_->setEnabled(!searching_);
}

void SettingsDialog::updateCityResults() {
    if (!cityResults_) return;
    const bool prev = syncing_;
    syncing_ = true;
    cityResults_->clear();
    QString prompt;
    if (!searchResults_.empty())
        prompt = translated(config_, L"Choose a location");
    else if (!searchNotice_.empty())
        prompt = translated(config_, L"No results");
    else
        prompt = translated(config_, L"Search to choose a new location");
    cityResults_->addItem(prompt);
    for (const auto& place : searchResults_)
        cityResults_->addItem(toQString(place.name + place.region));
    cityResults_->setCurrentIndex(0);
    syncing_ = prev;
}

void SettingsDialog::retranslate() {
    syncedLanguage_ = config_.language;
    setWindowTitle(QStringLiteral("NORAD@home   /   ") + translated(config_, L"Settings"));
    if (tabs_) {
        tabs_->setTabText(0, translated(config_, L"General"));
        tabs_->setTabText(1, translated(config_, L"Readings"));
        tabs_->setTabText(2, translated(config_, L"Widget"));
        tabs_->setTabText(3, translated(config_, L"Screen Saver"));
    }
    updateTexts();

    const bool prev = syncing_;
    syncing_ = true;
    if (modeCombo_) {
        for (int i = 0; i < modeCombo_->count() && i < ModeCount; ++i)
            modeCombo_->setItemText(i, translated(config_, modes[i]));
    }
    if (launchRadiusCombo_) {
        for (int i = 0; i < launchRadiusCombo_->count() &&
                        i < int(std::size(launchRadii)); ++i) {
            launchRadiusCombo_->setItemText(i,
                fmt(config_.tr(L"%d miles"), launchRadii[i]));
        }
    }
    if (cityEdit_) cityEdit_->setPlaceholderText(translated(config_, L"Find a city or postal code"));
    updateReadingTexts();
    updateDisplayTexts(false);
    updateDisplayTexts(true);
    updateCityResults();
    syncing_ = prev;
    updateStatus();
}

void SettingsDialog::sync() {
    if (syncedLanguage_ != config_.language) retranslate();
    if (!tabs_) return;

    const bool prev = syncing_;
    syncing_ = true;

    if (runAtStartupCheck_) {
        runAtStartupCheck_->setEnabled(!startup_.path.empty());
        runAtStartupCheck_->setChecked(!startup_.path.empty() && runAtStartup_);
    }
    if (useUtcCheck_) useUtcCheck_->setChecked(config_.useUtc);
    if (languageCombo_) languageCombo_->setCurrentIndex(int(config_.language));
    if (unitCButton_) unitCButton_->setChecked(!config_.fahrenheit);
    if (unitFButton_) unitFButton_->setChecked(config_.fahrenheit);
    if (alertsOnlyCheck_) alertsOnlyCheck_->setChecked(config_.alertsOnly);
    if (placeLabel_) placeLabel_->setText(toQString(config_.place.name + config_.place.region));

    if (modeCombo_) modeCombo_->setCurrentIndex(int(config_.mode));
    if (priorityCheck_) priorityCheck_->setChecked(config_.priority);
    if (tonesCheck_) tonesCheck_->setChecked(config_.tones);
    if (toggleAllButton_) {
        toggleAllButton_->setText(translated(config_,
            config_.anyReading() ? L"Clear all" : L"Turn all on"));
    }
    updateReadingTexts();
    for (auto& row : readingRows_) {
        const bool on = config_.readingOn(row.metric);
        row.check->setChecked(on);
        if (row.lock) {
            const bool locked = int(row.metric) < int(ReadingEnd) &&
                                config_.locks[row.metric];
            row.lock->setEnabled(on);
            row.lock->setChecked(locked);
            row.lock->setText(locked ? kClosedLock : kOpenLock);
        }
    }

    if (publicIpCheck_) {
        const bool available = config_.on(Adapter);
        publicIpCheck_->setEnabled(available);
        publicIpCheck_->setChecked(available && config_.publicIp);
    }
    if (airMapCheck_) {
        const bool available = config_.on(Aircraft);
        airMapCheck_->setEnabled(available);
        airMapCheck_->setChecked(available && config_.aircraftMap);
    }
    if (governmentOnlyCheck_) {
        const bool available = config_.on(Aircraft);
        governmentOnlyCheck_->setEnabled(available);
        governmentOnlyCheck_->setChecked(available && config_.governmentAircraftOnly);
    }
    if (marineMapCheck_) {
        const bool available = config_.on(Marine);
        marineMapCheck_->setEnabled(available);
        marineMapCheck_->setChecked(available && config_.marineMap);
    }
    if (hideStationaryCheck_) {
        const bool available = config_.on(Marine);
        hideStationaryCheck_->setEnabled(available);
        hideStationaryCheck_->setChecked(available && config_.hideStationary);
    }
    if (hideStarlinkCheck_) {
        const bool available = config_.on(Satellites);
        hideStarlinkCheck_->setEnabled(available);
        hideStarlinkCheck_->setChecked(available && config_.hideStarlink);
    }
    if (hideNoradCheck_) {
        const bool available = config_.on(Satellites);
        hideNoradCheck_->setEnabled(available);
        hideNoradCheck_->setChecked(available && config_.hideNorad);
    }
    if (satelliteMapCheck_) {
        const bool available = config_.on(Satellites);
        satelliteMapCheck_->setEnabled(available);
        satelliteMapCheck_->setChecked(available && config_.satelliteMap);
    }
    if (spaceXOnlyCheck_) {
        const bool available = config_.launches;
        spaceXOnlyCheck_->setEnabled(available);
        spaceXOnlyCheck_->setChecked(available && config_.spaceXOnly);
    }
    if (hideEmptyCheck_) {
        const bool available = config_.launches;
        hideEmptyCheck_->setEnabled(available);
        hideEmptyCheck_->setChecked(available && config_.hideEmptyLaunches);
    }
    if (launchRadiusCombo_) {
        launchRadiusCombo_->setEnabled(config_.launches);
        int selected = 0;
        for (int i = 0; i < int(std::size(launchRadii)); ++i) {
            if (launchRadii[i] == config_.launchRadius) {
                selected = i;
                break;
            }
        }
        launchRadiusCombo_->setCurrentIndex(selected);
    }

    const bool repeater = config_.on(Repeater);
    for (int k = 0; k < int(radioFilterChecks_.size()); ++k) {
        auto* check = radioFilterChecks_[size_t(k)];
        const bool bands = k >= 4;
        const unsigned bitIndex = bands ? unsigned(k - 4) : unsigned(k);
        const unsigned bits = bands ? config_.radioBands : config_.radioModes;
        check->setEnabled(repeater);
        check->setChecked(repeater && (bits & (1u << bitIndex)) != 0);
    }

    if (warningLabel_) {
        QString warning;
        if (lockLimit_) {
            warning = translated(config_,
                L"No free slots. Unlock a reading or enlarge the grid.");
        } else if (!config_.anyReading()) {
            warning = translated(config_,
                L"All off. “Turn all on” includes network probes, audio analysis and app names.");
        }
        warningLabel_->setText(warning);
    }

    updateDisplayPage(false);
    updateDisplayPage(true);
    syncing_ = prev;
    updateStatus();
}

void SettingsDialog::reloadStartup() {
    runAtStartup_ = startup_.enabled();
    if (!runAtStartupCheck_) return;
    const bool prev = syncing_;
    syncing_ = true;
    runAtStartupCheck_->setEnabled(!startup_.path.empty());
    runAtStartupCheck_->setChecked(!startup_.path.empty() && runAtStartup_);
    syncing_ = prev;
}

void SettingsDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    reloadStartup();
}

void SettingsDialog::notifyChanged() {
    if (syncing_) return;
    if (callbacks_.changed) callbacks_.changed();
    sync();
}

void SettingsDialog::notifyDisplayChanged(bool saverOnly) {
    if (syncing_) return;
    if (callbacks_.changedDisplay) callbacks_.changedDisplay(saverOnly);
    else if (callbacks_.changed) callbacks_.changed();
    sync();
}

void SettingsDialog::setWeatherStatus(const std::wstring& status, Tick fetched) {
    weatherStatus_ = status;
    weatherFetched_ = status.empty() ? fetched : 0;
    updateStatus();
}

void SettingsDialog::startSearch() {
    if (searching_ || !cityEdit_) return;
    lockLimit_ = false;
    const wstring query = toWString(cityEdit_->text());
    if (query.size() < 2) {
        searchNotice_ = L"Enter at least two characters.";
        updateStatus();
        return;
    }
    searchNotice_.clear();
    weatherStatus_.clear();
    weatherFetched_ = 0;
    searching_ = true;
    updateStatus();
    const Language language = config_.language;
    searchTask_ = std::async(std::launch::async, [query, language] {
        return searchPlaces(query, language);
    });
    if (!searchTimer_) {
        searchTimer_ = new QTimer(this);
        searchTimer_->setInterval(50);
        connect(searchTimer_, &QTimer::timeout, this, [this] { pollSearch(); });
    }
    searchTimer_->start();
}

void SettingsDialog::pollSearch() {
    if (!searching_ || !searchTask_.valid()) return;
    if (searchTask_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    Report reply;
    try {
        reply = searchTask_.get();
    } catch (...) {
        reply.error = L"Search failed. Check your internet connection.";
    }
    if (searchTimer_) searchTimer_->stop();
    searching_ = false;
    searchResults_ = std::move(reply.matches);
    if (searchResults_.empty()) {
        searchNotice_ = reply.error.empty()
            ? L"Search failed. Check your internet connection."
            : reply.error;
    } else {
        searchNotice_ = L"Choose a matching city from the list.";
    }
    updateCityResults();
    updateStatus();
}

} // namespace hud::qt
