#pragma once

#include "screensaver.hpp"

#include <QImage>
#include <QWidget>

class QHideEvent;
class QPaintEvent;
class QShowEvent;
class QTimer;

namespace hud::qt {

// GUI-thread presentation surface for frames produced by SaverWorker.
// The widget owns an opaque copy of the latest frame and never retains the
// caller's SaverImage storage. Motion accents are composited into that owned
// copy only during paintEvent() and restored before the paint returns.
class SaverWidget : public QWidget {
public:
    explicit SaverWidget(QWidget* parent = nullptr);
    ~SaverWidget() override;

    // Accept a completed frame on the GUI thread. The pixel data is copied
    // into widget-owned storage, so later reuse of the input is safe. Returns
    // false (leaving any previous frame intact) for invalid pixel dimensions.
    bool presentFrame(const SaverImage& image);

    // Drop the current frame and motion layer.
    void clearFrame();

    bool hasFrame() const { return !source_.isNull(); }
    int frameWidth() const { return source_.width(); }
    int frameHeight() const { return source_.height(); }

    // Stable, motion-free source image (opaque QImage::Format_RGB32). The
    // motion layer is applied only to a temporary presentation state and
    // restored before paintEvent() returns.
    const QImage& sourceImage() const { return source_; }
    const MotionLayer& motion() const { return motion_; }
    bool hasMotion() const { return !motion_.tracks.empty(); }
    int motionTrackCount() const { return int(motion_.tracks.size()); }
    int brightness() const { return brightness_; }

    // Presentation motion clock. By default paint uses defaultNowMs(); call
    // setPresentationTimestamp() to pin a deterministic value for tests or
    // stepping.
    void setPresentationTimestamp(Tick now);
    void clearPresentationTimestamp();
    bool hasFixedPresentationTimestamp() const { return fixedPresentationTimestamp_; }
    Tick presentationTimestamp() const;

    // Presentation counters and timestamps for pacing tests. Frame timestamps
    // are wall-clock milliseconds when presentFrame() accepted the frame;
    // paint timestamps are wall-clock milliseconds at paintEvent() entry.
    // lastMotionClock() is the timeline value used by the last motion paint.
    quint64 frameCount() const { return frameCount_; }
    quint64 paintCount() const { return paintCount_; }
    quint64 motionPaintCount() const { return motionPaintCount_; }
    Tick lastFrameAtMs() const { return lastFrameAtMs_; }
    Tick lastPaintAtMs() const { return lastPaintAtMs_; }
    Tick lastMotionClock() const { return lastMotionClock_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void updateMotionPacing();

    QImage source_;
    MotionLayer motion_;
    int brightness_ = 100;

    bool fixedPresentationTimestamp_ = false;
    Tick fixedPresentationTimestampValue_ = 0;

    quint64 frameCount_ = 0;
    quint64 paintCount_ = 0;
    quint64 motionPaintCount_ = 0;
    Tick lastFrameAtMs_ = 0;
    Tick lastPaintAtMs_ = 0;
    Tick lastMotionClock_ = 0;
    QTimer* pacingTimer_ = nullptr;
};

} // namespace hud::qt
