#include "map_canvas.hpp"

#include <QPainter>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>

#include <algorithm>
#include <chrono>

namespace hud::qt {

MapCanvas::MapCanvas(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setMinimumSize(320, 240);
    ensureTimer();
}

MapCanvas::~MapCanvas() = default;

void MapCanvas::ensureTimer() {
    if (timer_) return;
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this] {
        if (!isVisible()) return;
        if (dirty_ || view_.animating()) renderFrame();
        else armTimer();
    });
}

double MapCanvas::prepare(const MapSelectionState& state) {
    view_.windowed = true;
    view_.widget = false;
    view_.manual.miles = state.radius;
    // Qt widgets use device-independent pixels; the legacy 96-DPI logical
    // scale therefore maps to 1.0 here.
    view_.manual.dpi = 1.0f;
    view_.manual.layer = state.focus;
    view_.manual.startingCity = state.home;
    const int w = width();
    const int h = height();
    if (w >= 64 && h >= 64 && (view_.width != w || view_.height != h))
        view_.resize(w, h, 0);
    return plotAspect();
}

double MapCanvas::plotAspect() const {
    if (view_.mapWidth <= 0 || view_.mapHeight <= 0) return 0;
    return double(view_.mapWidth) / double(view_.mapHeight);
}

void MapCanvas::showSnapshot(const Model& model, const Config& mapConfig,
                             const MapSelectionState& state, Tick utc) {
    prepare(state);
    if (view_.width < 64 || view_.height < 64) return;
    const Tick now = defaultNowMs();
    view_.collect(model, mapConfig, utc, now);
    dirty_ = true;
    if (isVisible()) renderFrame();
    else armTimer();
}

void MapCanvas::renderFrame() {
    if (rendering_ || !isVisible()) return;
    if (view_.width < 64 || view_.height < 64) return;
    rendering_ = true;
    const Tick now = defaultNowMs();
    view_.paint(pixels_, now, &picks_);
    // The windowed renderer writes RGB with zero alpha. The HUD/screensaver
    // paths use alpha for layered composition; the map window is opaque.
    for (auto& pixel : pixels_) pixel |= 0xff000000u;
    const int w = view_.width;
    const int h = view_.height;
    if (w > 0 && h > 0 && pixels_.size() >= size_t(w) * size_t(h)) {
        const QImage frame(reinterpret_cast<const uchar*>(pixels_.data()),
                           w, h, w * int(sizeof(std::uint32_t)),
                           QImage::Format_RGB32);
        image_ = frame.copy();
        hasFrame_ = !image_.isNull();
    }
    dirty_ = false;
    rendering_ = false;
    update();
    armTimer();
}

void MapCanvas::armTimer() {
    if (!timer_ || !isVisible()) return;
    int intervalMs = std::max(1, (view_.frameInterval() + 500) / 1000);
    // A static map has no reason to repaint at animation cadence. Feed/config
    // snapshots call showSnapshot(), which marks the canvas dirty.
    if (!dirty_ && !view_.animating()) intervalMs = std::max(intervalMs, 250);
    timer_->start(intervalMs);
}

void MapCanvas::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor(0x18, 0x18, 0x18));
    if (!image_.isNull()) painter.drawImage(rect(), image_);
}

void MapCanvas::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    dirty_ = true;
    if (onResize_) onResize_();
    else if (isVisible()) armTimer();
}

void MapCanvas::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (dirty_ || !hasFrame_) {
        if (onResize_) onResize_();
        else if (view_.width >= 64 && view_.height >= 64) renderFrame();
    } else {
        armTimer();
    }
}

void MapCanvas::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    if (timer_) timer_->stop();
}

} // namespace hud::qt