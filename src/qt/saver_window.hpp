#pragma once

#include <QWidget>

#include <functional>

namespace hud::qt {

class SaverWidget;

// Modeless top-level host for the GUI-thread saver surface. The controller
// owns this window for its lifetime and hides/reuses it between openings.
class SaverWindow : public QWidget {
public:
    explicit SaverWindow(QWidget* parent = nullptr);

    SaverWidget* saverWidget() const { return view_; }

    std::function<void()> onClose;
    std::function<void(int, int)> onResize;

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    SaverWidget* view_ = nullptr;
};

} // namespace hud::qt
