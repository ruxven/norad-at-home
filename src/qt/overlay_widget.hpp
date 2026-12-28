#pragma once

#include "hud.hpp"

#include <QWidget>

namespace hud::qt {

// Everything the M2 placeholder paints. Pointers stay owned by ShellController
// for the lifetime of the overlay, map preview and screen saver windows.
struct PlaceholderFrame {
    const Model* model = nullptr;
    const Config* config = nullptr;
    const Skin* skin = nullptr;
    Tick utc = 0;
    int columns = 1;
    int rows = 1;
    bool screensaver = false;
};

// Draw the skin-themed placeholder HUD in a 320-logical-unit panel grid.
// M3 replaces this with the full QPainter port of render.cpp.
void paintPlaceholder(QPainter& painter, const QSizeF& size, const PlaceholderFrame& frame);

// Paint one panel into a rect already expressed in 320-unit logical space.
void paintPanelPlaceholder(QPainter& painter, const QRectF& rect, const Panel& panel,
                           const PlaceholderFrame& frame);

// Frameless, click-through, translucent desktop overlay (M2 placeholder).
class OverlayWidget : public QWidget {
public:
    explicit OverlayWidget(QWidget* parent = nullptr);

    void setPlaceholder(const PlaceholderFrame& frame);
    const PlaceholderFrame& placeholder() const { return frame_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    PlaceholderFrame frame_;
};

} // namespace hud::qt
