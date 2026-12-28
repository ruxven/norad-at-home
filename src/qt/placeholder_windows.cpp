#include "placeholder_windows.hpp"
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
    resize(520, 240);

    auto* layout = new QVBoxLayout(this);
    auto* title = new QLabel(QStringLiteral("Map && readings window"), this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 2.0);
    title->setFont(titleFont);
    layout->addWidget(title);

    auto* note = new QLabel(
        QStringLiteral("Map placeholder. Live readings are refreshing from the Qt shell feeds;\n"
                       "the full interactive map arrives in a later milestone.\n"
                       "Use Widget mode to switch back to the click-through desktop HUD overlay."),
        this);
    note->setWordWrap(true);
    layout->addWidget(note);

    summary_ = new QLabel(this);
    summary_->setWordWrap(true);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(summary_);
    layout->addStretch(1);

    auto* buttons = new QHBoxLayout();
    widgetMode_ = new QPushButton(QStringLiteral("Widget mode"), this);
    auto* settings = new QPushButton(QStringLiteral("Settings…"), this);
    auto* about = new QPushButton(QStringLiteral("About && credits"), this);
    auto* closeButton = new QPushButton(QStringLiteral("Close window"), this);
    buttons->addWidget(widgetMode_);
    buttons->addWidget(settings);
    buttons->addWidget(about);
    buttons->addStretch(1);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);

    connect(widgetMode_, &QPushButton::clicked, this, [this] {
        if (onWidgetMode) onWidgetMode();
    });
    connect(settings, &QPushButton::clicked, this, [this] {
        if (onOpenSettings) onOpenSettings();
    });
    connect(about, &QPushButton::clicked, this, [this] {
        if (onOpenAbout) onOpenAbout();
    });
    connect(closeButton, &QPushButton::clicked, this, [this] { QDialog::close(); });
}

void MapPlaceholder::refreshText(const QString& summary) {
    summary_->setText(summary);
}

SettingsPlaceholder::SettingsPlaceholder(QWidget* parent) : PlaceholderDialog(parent) {
    setWindowTitle(QStringLiteral("NORAD@home — Settings"));
    resize(560, 260);

    auto* layout = new QVBoxLayout(this);
    auto* title = new QLabel(QStringLiteral("Settings"), this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 2.0);
    title->setFont(titleFont);
    layout->addWidget(title);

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
    auto* hud = new QPushButton(QStringLiteral("Show HUD"), this);
    auto* map = new QPushButton(QStringLiteral("Open map window"), this);
    auto* about = new QPushButton(QStringLiteral("About && credits"), this);
    auto* closeButton = new QPushButton(QStringLiteral("Close"), this);
    buttons->addWidget(hud);
    buttons->addWidget(map);
    buttons->addWidget(about);
    buttons->addStretch(1);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);

    connect(hud, &QPushButton::clicked, this, [this] {
        if (onShowHud) onShowHud();
    });
    connect(map, &QPushButton::clicked, this, [this] {
        if (onOpenMap) onOpenMap();
    });
    connect(about, &QPushButton::clicked, this, [this] {
        if (onOpenAbout) onOpenAbout();
    });
    connect(closeButton, &QPushButton::clicked, this, [this] { QDialog::close(); });
}

void SettingsPlaceholder::refreshText(const QString& summary) {
    summary_->setText(summary);
}

} // namespace hud::qt
