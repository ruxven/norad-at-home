#include "settings_dialog.hpp"
#include "qt_util.hpp"

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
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
    buildPlaceholderPages();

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

void SettingsDialog::buildPlaceholderPages() {
    auto addPage = [this](const QString& objectName, const wchar_t* titleKey) {
        auto* page = new QWidget(tabs_);
        page->setObjectName(objectName);
        auto* layout = new QVBoxLayout(page);
        auto* title = new QLabel(page);
        QFont font = title->font();
        font.setBold(true);
        title->setFont(font);
        bindText(title, titleKey);
        layout->addWidget(title);
        auto* note = new QLabel(page);
        note->setWordWrap(true);
        bindText(note, L"Widget and screen saver controls arrive in M5C.");
        layout->addWidget(note);
        layout->addStretch(1);
        tabs_->addTab(page, QString());
    };
    addPage(QStringLiteral("widgetPage"), L"Widget");
    addPage(QStringLiteral("saverPage"), L"Screen Saver");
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
