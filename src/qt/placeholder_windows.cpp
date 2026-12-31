#include "placeholder_windows.hpp"
#include "map_canvas.hpp"
#include "qt_util.hpp"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace hud::qt {

PlaceholderDialog::PlaceholderDialog(QWidget* parent) : QDialog(parent) {
    setModal(false);
}

void PlaceholderDialog::closeEvent(QCloseEvent* event) {
    QDialog::closeEvent(event);
    if (onClose_) onClose_();
}

MapPlaceholder::MapPlaceholder(QWidget* parent) : PlaceholderDialog(parent) {
    setWindowTitle(QStringLiteral("NORAD@home — Map"));
    resize(960, 640);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    canvas_ = new MapCanvas(this);
    layout->addWidget(canvas_, 1);

    summary_ = new QLabel(this);
    summary_->setWordWrap(true);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary_->setMaximumHeight(72);
    layout->addWidget(summary_);

    auto* buttons = new QHBoxLayout();
    widgetMode_ = new QPushButton(QStringLiteral("Widget mode"), this);
    settings_ = new QPushButton(QStringLiteral("Settings…"), this);
    about_ = new QPushButton(QStringLiteral("About && credits"), this);
    closeButton_ = new QPushButton(QStringLiteral("Close window"), this);
    buttons->addWidget(widgetMode_);
    buttons->addWidget(settings_);
    buttons->addWidget(about_);
    buttons->addStretch(1);
    buttons->addWidget(closeButton_);
    layout->addLayout(buttons);

    connect(widgetMode_, &QPushButton::clicked, this, [this] {
        if (onWidgetMode) onWidgetMode();
    });
    connect(settings_, &QPushButton::clicked, this, [this] {
        if (onOpenSettings) onOpenSettings();
    });
    connect(about_, &QPushButton::clicked, this, [this] {
        if (onOpenAbout) onOpenAbout();
    });
    connect(closeButton_, &QPushButton::clicked, this, [this] { QDialog::close(); });
}

void MapPlaceholder::refreshText(const QString& summary) {
    summary_->setText(summary);
}

void MapPlaceholder::retranslate(const Config& config) {
    setWindowTitle(QStringLiteral("NORAD@home — ") + translated(config, L"Map window"));
    if (widgetMode_) widgetMode_->setText(translated(config, L"Widget mode"));
    if (settings_) settings_->setText(translated(config, L"&Settings…"));
    if (about_) about_->setText(translated(config, L"&About && credits"));
    if (closeButton_) closeButton_->setText(translated(config, L"Close window"));
}

SettingsPlaceholder::SettingsPlaceholder(QWidget* parent) : PlaceholderDialog(parent) {
    setWindowTitle(QStringLiteral("NORAD@home — Settings"));
    resize(560, 260);

    auto* layout = new QVBoxLayout(this);
    title_ = new QLabel(QStringLiteral("Settings"), this);
    QFont titleFont = title_->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 2.0);
    title_->setFont(titleFont);
    layout->addWidget(title_);

    auto* note = new QLabel(
        QStringLiteral("Qt shell placeholder. Live system readings and feeds are active;\n"
                       "the full General / Readings / Widget / Screen Saver settings\n"
                       "dialog arrives in M5. The shell already saves and restores the existing profile."),
        this);
    note->setWordWrap(true);
    layout->addWidget(note);

    summary_ = new QLabel(this);
    summary_->setWordWrap(true);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(summary_);
    layout->addStretch(1);

    auto* buttons = new QHBoxLayout();
    hud_ = new QPushButton(QStringLiteral("Show HUD"), this);
    map_ = new QPushButton(QStringLiteral("Open map window"), this);
    about_ = new QPushButton(QStringLiteral("About && credits"), this);
    closeButton_ = new QPushButton(QStringLiteral("Close"), this);
    buttons->addWidget(hud_);
    buttons->addWidget(map_);
    buttons->addWidget(about_);
    buttons->addStretch(1);
    buttons->addWidget(closeButton_);
    layout->addLayout(buttons);

    connect(hud_, &QPushButton::clicked, this, [this] {
        if (onShowHud) onShowHud();
    });
    connect(map_, &QPushButton::clicked, this, [this] {
        if (onOpenMap) onOpenMap();
    });
    connect(about_, &QPushButton::clicked, this, [this] {
        if (onOpenAbout) onOpenAbout();
    });
    connect(closeButton_, &QPushButton::clicked, this, [this] { QDialog::close(); });
}

void SettingsPlaceholder::refreshText(const QString& summary) {
    summary_->setText(summary);
}

void SettingsPlaceholder::retranslate(const Config& config) {
    const QString settings = translated(config, L"Settings");
    setWindowTitle(QStringLiteral("NORAD@home — ") + settings);
    if (title_) title_->setText(settings);
    if (hud_) hud_->setText(translated(config, L"S&how HUD"));
    if (map_) map_->setText(translated(config, L"Map window"));
    if (about_) about_->setText(translated(config, L"&About && credits"));
    if (closeButton_) closeButton_->setText(translated(config, L"Close window"));
}

} // namespace hud::qt
