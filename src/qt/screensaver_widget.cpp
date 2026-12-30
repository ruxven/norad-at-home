#include "screensaver_widget.hpp"

#include <QHideEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QShowEvent>
#include <QTimer>

#include <algorithm>
#include <cstdint>

namespace hud::qt {
namespace {

constexpr int motionIntervalMs = 40;

// Restore the presentation image even if a future painter path exits early.
struct MotionRestoreGuard {
    MotionLayer& layer;
    std::uint32_t* pixels;
    int width;

    ~MotionRestoreGuard() {
        if (!pixels) return;
        layer.restore(pixels, width);
        layer.regions.clear();
    }
};

} // namespace

SaverWidget::SaverWidget(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);

    pacingTimer_ = new QTimer(this);
    pacingTimer_->setInterval(motionIntervalMs);
    pacingTimer_->setTimerType(Qt::PreciseTimer);
    connect(pacingTimer_, &QTimer::timeout, this, [this] {
        if (!isVisible() || source_.isNull() || motion_.tracks.empty()) {
            updateMotionPacing();
            return;
        }
        update();
    });
}

SaverWidget::~SaverWidget() = default;

bool SaverWidget::presentFrame(const SaverImage& image) {
    if (image.width <= 0 || image.height <= 0) return false;
    const std::size_t count = std::size_t(image.width) * std::size_t(image.height);
    if (image.pixels.size() < count) return false;

    QImage next(image.width, image.height, QImage::Format_RGB32);
    if (next.isNull()) return false;

    for (int y = 0; y < image.height; ++y) {
        const std::uint32_t* src = image.pixels.data() + std::size_t(y) * std::size_t(image.width);
        auto* dst = reinterpret_cast<std::uint32_t*>(next.scanLine(y));
        for (int x = 0; x < image.width; ++x)
            dst[x] = 0xff000000u | (src[x] & 0x00ffffffu);
    }

    source_ = std::move(next);
    motion_.live = image.motion.live;
    motion_.candidates = image.motion.candidates;
    motion_.tracks = image.motion.tracks;
    motion_.regions.clear();
    motion_.saved.clear();
    brightness_ = image.brightness;

    ++frameCount_;
    lastFrameAtMs_ = defaultNowMs();
    updateMotionPacing();
    update();
    return true;
}

void SaverWidget::clearFrame() {
    source_ = QImage();
    motion_.clear();
    motion_.live = false;
    motion_.regions.clear();
    motion_.saved.clear();
    brightness_ = 100;
    updateMotionPacing();
    update();
}

void SaverWidget::setPresentationTimestamp(Tick now) {
    fixedPresentationTimestamp_ = true;
    fixedPresentationTimestampValue_ = now;
}

void SaverWidget::clearPresentationTimestamp() {
    fixedPresentationTimestamp_ = false;
    fixedPresentationTimestampValue_ = 0;
}

Tick SaverWidget::presentationTimestamp() const {
    return fixedPresentationTimestamp_ ? fixedPresentationTimestampValue_ : defaultNowMs();
}

void SaverWidget::updateMotionPacing() {
    const bool shouldRun = !source_.isNull() && !motion_.tracks.empty() && isVisible();
    if (!shouldRun) {
        if (pacingTimer_->isActive()) pacingTimer_->stop();
    } else if (!pacingTimer_->isActive()) {
        pacingTimer_->start();
    }
}

void SaverWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateMotionPacing();
}

void SaverWidget::hideEvent(QHideEvent* event) {
    if (pacingTimer_) pacingTimer_->stop();
    QWidget::hideEvent(event);
}

void SaverWidget::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    ++paintCount_;
    lastPaintAtMs_ = defaultNowMs();

    QPainter painter(this);
    if (source_.isNull()) {
        painter.fillRect(rect(), QColor(0, 0, 0));
        return;
    }

    const bool scaling = source_.size() != size();
    if (scaling) painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    if (!motion_.tracks.empty()) {
        auto* pixels = reinterpret_cast<std::uint32_t*>(source_.bits());
        const Tick now = presentationTimestamp();
        motion_.paint(pixels, source_.width(), source_.height(), now, brightness_);
        {
            MotionRestoreGuard restore{motion_, pixels, source_.width()};
            painter.drawImage(rect(), source_);
        }
        lastMotionClock_ = now;
        ++motionPaintCount_;
    } else {
        painter.drawImage(rect(), source_);
    }
}

} // namespace hud::qt
