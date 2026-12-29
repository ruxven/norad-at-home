#pragma once

#include "hud.hpp"

#include <QImage>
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

// Frameless, click-through, translucent desktop overlay. The normal shell
// path renders the shared Surface/render.cpp scene into an owned QImage;
// the M2 placeholder painter remains available for compatibility tests.
class OverlayWidget : public QWidget {
public:
    explicit OverlayWidget(QWidget* parent = nullptr);

    void setPlaceholder(const PlaceholderFrame& frame);
    const PlaceholderFrame& placeholder() const { return frame_; }

    // Render the real HUD. Returns false when the model has no usable grid.
    bool renderFrame(const Model& model, const Config& config, Tick utc);
    bool hasFrame() const { return hasFrame_; }
    int frameWidth() const { return image_.width(); }
    int frameHeight() const { return image_.height(); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    PlaceholderFrame frame_;
    Surface surface_;
    QImage image_;
    bool hasFrame_ = false;
};

} // namespace hud::qt
