#pragma once

#include "screensaver.hpp"

#include <QElapsedTimer>
#include <QObject>

#include <atomic>
#include <memory>
#include <mutex>

namespace hud::qt {

// Immutable-by-ownership snapshot submitted to the renderer thread. Mutable
// per-instrument shared state is detached in the constructor so later caller
// mutations cannot affect a queued frame.
struct SaverSnapshot {
    Model model;
    Config config;
    int width = 0;
    int height = 0;
    Tick utc = 0;
    bool live = false;

    SaverSnapshot() = default;
    SaverSnapshot(const Model& model, const Config& config, int width, int height,
                  Tick utc, bool live);
};

// Renderer object intended to live on a dedicated QThread. It owns the only
// SaverFrame and keeps at most one pending snapshot and one completed frame.
// The controller calls submit(), takeFrame(), and cancel() from the GUI thread;
// those hand off through mutex-protected value slots and queued Qt callbacks.
// Connect frameReady() with a queued connection and call takeFrame() there.
//
// Ownership/lifetime contract for the thread owner (for example ShellController):
// - The caller owns the QThread. Create SaverWorker without a parent, move it
//   to that thread, start the thread, and only then submit work.
// - Never destroy SaverWorker while its QThread is running or can still invoke
//   worker-thread callbacks; ~SaverWorker() is only safe after that thread has
//   stopped and joined.
// - To stop: call cancel(), then QThread::quit(), then QThread::wait(). After
//   wait() returns, either delete the worker on the controller thread, or
//   connect QThread::finished to QObject::deleteLater (the usual worker
//   pattern) before starting the thread.
// - cancel() publishes the stop flag and clears the mutex-protected handoff
//   slots. It never touches the worker-thread-only SaverFrame or active
//   snapshot from the caller's thread. Any in-flight process() finishes
//   synchronously on the worker thread, observes the stop flag, and releases
//   its private state there; if it has already exited, destruction after join
//   releases that state. No queued callback owns worker-thread state after
//   cancellation.
class SaverWorker : public QObject {
    Q_OBJECT
public:
    explicit SaverWorker(QObject* parent = nullptr);
    ~SaverWorker() override;

    // Capture and queue a snapshot. Replaces any older pending snapshot.
    // Thread-safe with the worker; intended for the controller thread.
    void submit(const Model& model, const Config& config, int width, int height,
                Tick utc, bool live);

    // Retrieve the single completed frame. Returns false when none is ready.
    bool takeFrame(SaverImage& image);

    // Stop rendering and discard pending/completed frames. Non-blocking and
    // safe from the controller thread; follow with thread quit/wait as
    // documented above before destroying the worker.
    void cancel();
    bool cancelled() const { return stopping_.load(std::memory_order_acquire); }

    // Most recent full-map pacing state, useful to the GUI and tests.
    bool animating() const { return animating_.load(std::memory_order_relaxed); }
    int frameIntervalUs() const { return frameIntervalUs_.load(std::memory_order_relaxed); }

signals:
    // Emitted on the renderer thread after a frame is placed in the completed slot.
    void frameReady();

private:
    void requestWake();
    void process();
    void scheduleAnimation(int delayMs);
    void releaseWorkerState();

    mutable std::mutex mutex_;
    std::unique_ptr<SaverSnapshot> pending_;
    SaverImage completed_;
    bool hasCompleted_ = false;
    bool wakeQueued_ = false;

    std::atomic<bool> stopping_{false};
    std::atomic<bool> animating_{false};
    std::atomic<int> frameIntervalUs_{0};

    // Renderer-thread state.
    std::unique_ptr<SaverFrame> frame_;
    SaverSnapshot active_;
    bool haveActive_ = false;
    ReadingSet displayed_;
    bool mapAnimating_ = false;
    bool animationReady_ = false;
    quint64 timerToken_ = 0;
    QElapsedTimer clock_;
    bool clockStarted_ = false;
    qint64 dueNs_ = 0;
};

} // namespace hud::qt
