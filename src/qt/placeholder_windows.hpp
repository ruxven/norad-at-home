#pragma once

#include <QDialog>
#include <functional>

class QLabel;
class QPushButton;

namespace hud {
struct Config;
}

namespace hud::qt {

class MapCanvas;

// Small modeless placeholder windows for M2. They stand in for the real
// Qt Settings dialog (M5) and Map/readings window (M3/M4) so every tray action
// and config transition works end-to-end without Win32 UI.
class PlaceholderDialog : public QDialog {
public:
    explicit PlaceholderDialog(QWidget* parent = nullptr);

    void setOnClose(std::function<void()> callback) { onClose_ = std::move(callback); }

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    std::function<void()> onClose_;
};

class MapPlaceholder : public PlaceholderDialog {
public:
    explicit MapPlaceholder(QWidget* parent = nullptr);

    std::function<void()> onWidgetMode;
    std::function<void()> onOpenSettings;
    std::function<void()> onOpenAbout;

    void refreshText(const QString& summary);
    void retranslate(const Config& config);
    MapCanvas* mapCanvas() const { return canvas_; }

private:
    MapCanvas* canvas_ = nullptr;
    QLabel* summary_ = nullptr;
    QPushButton* widgetMode_ = nullptr;
    QPushButton* settings_ = nullptr;
    QPushButton* about_ = nullptr;
    QPushButton* closeButton_ = nullptr;
};

class SettingsPlaceholder : public PlaceholderDialog {
public:
    explicit SettingsPlaceholder(QWidget* parent = nullptr);

    std::function<void()> onShowHud;
    std::function<void()> onOpenMap;
    std::function<void()> onOpenAbout;

    void refreshText(const QString& summary);
    void retranslate(const Config& config);

private:
    QLabel* title_ = nullptr;
    QLabel* summary_ = nullptr;
    QPushButton* hud_ = nullptr;
    QPushButton* map_ = nullptr;
    QPushButton* about_ = nullptr;
    QPushButton* closeButton_ = nullptr;
};

} // namespace hud::qt
