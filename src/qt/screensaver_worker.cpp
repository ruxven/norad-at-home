#include "screensaver_worker.hpp"

#include "instruments.hpp"

#include <QMetaObject>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <exception>
#include <limits>

namespace hud::qt {
namespace {

constexpr qint64 lateFrameToleranceNs = 8'000'000;

int timerDelayMs(qint64 remainingNs) {
    if (remainingNs <= 0) return 0;
    const qint64 ms = (remainingNs + 999'999) / 1'000'000;
    return int(std::min<qint64>(ms, std::numeric_limits<int>::max()));
}

} // namespace

SaverSnapshot::SaverSnapshot(const Model& sourceModel, const Config& sourceConfig,
                             int sourceWidth, int sourceHeight, Tick sourceUtc,
                             bool sourceLive)
    : model(sourceModel),
      config(sourceConfig),
      width(sourceWidth),
      height(sourceHeight),
      utc(sourceUtc),
      live(sourceLive) {
    for (auto& entry : model.instruments) {
        auto& instrument = entry.second;
        if (instrument.jovian)
            instrument.jovian = std::make_shared<JovianView>(*instrument.jovian);
        if (instrument.station)
            instrument.station = std::make_shared<StationView>(*instrument.station);
        if (instrument.sky)
            instrument.sky = std::make_shared<StarView>(*instrument.sky);
    }
}

SaverWorker::SaverWorker(QObject* parent) : QObject(parent) {}

SaverWorker::~SaverWorker() {
    stopping_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_.reset();
        completed_ = SaverImage{};
        hasCompleted_ = false;
    }
    // Safe here because the ownership contract requires the worker thread to
    // be stopped and joined before destruction.
    releaseWorkerState();
}

void SaverWorker::submit(const Model& model, const Config& config, int width, int height,
                         Tick utc, bool live) {
    if (stopping_.load(std::memory_order_acquire)) return;
    auto snapshot = std::make_unique<SaverSnapshot>(model, config, width, height, utc, live);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_.load(std::memory_order_acquire)) return;
        pending_ = std::move(snapshot);
    }
    requestWake();
}

bool SaverWorker::takeFrame(SaverImage& image) {
    bool taken = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stopping_.load(std::memory_order_acquire) && hasCompleted_) {
            using std::swap;
            swap(completed_, image);
            hasCompleted_ = false;
            taken = true;
        }
    }
    if (taken) requestWake();
    return taken;
}

void SaverWorker::cancel() {
    stopping_.store(true, std::memory_order_release);
    // Destroy large buffers after unlocking; worker-thread code checks the
    // stop flag and will not publish or reuse these handoff slots.
    std::unique_ptr<SaverSnapshot> droppedPending;
    SaverImage droppedCompleted;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        droppedPending = std::move(pending_);
        droppedCompleted = std::move(completed_);
        hasCompleted_ = false;
    }
    // If cancellation is invoked directly on the worker thread, release its
    // private state synchronously. Otherwise leave it to the thread or the
    // destructor after join so no queued callback can touch a destroyed object.
    if (QThread::currentThread() == thread()) releaseWorkerState();
}

void SaverWorker::requestWake() {
    bool queue = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!wakeQueued_) {
            wakeQueued_ = true;
            queue = true;
        }
    }
    if (!queue) return;
    QMetaObject::invokeMethod(this, [this] {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            wakeQueued_ = false;
        }
        if (stopping_.load(std::memory_order_acquire)) {
            releaseWorkerState();
            return;
        }
        process();
    }, Qt::QueuedConnection);
}

void SaverWorker::scheduleAnimation(int delayMs) {
    const quint64 token = ++timerToken_;
    QTimer::singleShot(delayMs, Qt::PreciseTimer, this, [this, token] {
        if (stopping_.load(std::memory_order_acquire)) {
            releaseWorkerState();
            return;
        }
        if (token != timerToken_) return;
        animationReady_ = true;
        process();
    });
}

void SaverWorker::process() {
    if (stopping_.load(std::memory_order_acquire)) {
        releaseWorkerState();
        return;
    }

    std::unique_ptr<SaverSnapshot> next;
    SaverImage reuse;
    bool stopped = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped = stopping_.load(std::memory_order_acquire);
        if (!stopped) {
            if (hasCompleted_) {
                return;
            }
            if (pending_) {
                next = std::move(pending_);
                reuse = std::move(completed_);
            } else if (mapAnimating_ && animationReady_ && haveActive_) {
                reuse = std::move(completed_);
            } else {
                return;
            }
        }
    }
    if (stopped) {
        // Release only on the worker thread, outside the handoff lock.
        releaseWorkerState();
        return;
    }

    if (!clockStarted_) {
        clock_.start();
        clockStarted_ = true;
    }
    const qint64 startNs = clock_.nsecsElapsed();
    const bool newRequest = next != nullptr;
    if (!mapAnimating_ || newRequest || startNs > dueNs_ + lateFrameToleranceNs)
        dueNs_ = startNs;
    ++timerToken_;
    animationReady_ = false;

    if (newRequest) {
        active_ = std::move(*next);
        haveActive_ = true;
    }
    if (!haveActive_) return;
    if (!frame_) {
        frame_ = std::make_unique<SaverFrame>();
        frame_->widget = false;
        frame_->survey.windowed = false;
    }

    static_cast<SaverImage&>(*frame_) = std::move(reuse);
    auto& output = static_cast<SaverImage&>(*frame_);
    const Tick now = defaultNowMs();
    bool ok = false;
    try {
        if (newRequest) {
            frame_->atlas.motion.live = active_.live;
            ok = frame_->render(active_.model, active_.config,
                                active_.width, active_.height, active_.utc, now);
        } else {
            output.width = frame_->survey.width;
            output.height = frame_->survey.height;
            output.motion.clear();
            output.previous.clear();
            frame_->survey.paint(output.pixels, now, nullptr);
            output.mapType = frame_->survey.featured;
            output.displayed = displayed_;
            ok = output.width > 0 && output.height > 0;
        }
    } catch (const std::exception&) {
        ok = false;
    } catch (...) {
        ok = false;
    }

    if (stopping_.load(std::memory_order_acquire)) {
        releaseWorkerState();
        return;
    }
    if (newRequest && ok) displayed_ = output.displayed;
    mapAnimating_ = ok && active_.config.fullMap && frame_->survey.animating();
    const int intervalUs = mapAnimating_ ? frame_->survey.frameInterval() : 0;
    animating_.store(mapAnimating_, std::memory_order_relaxed);
    frameIntervalUs_.store(intervalUs, std::memory_order_relaxed);
    if (!ok) return;

    SaverImage image = std::move(output);
    bool published = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stopping_.load(std::memory_order_acquire)) {
            completed_ = std::move(image);
            hasCompleted_ = true;
            published = true;
        }
    }
    if (!published) return;

    if (mapAnimating_) {
        dueNs_ += qint64(intervalUs) * 1000;
        scheduleAnimation(timerDelayMs(dueNs_ - clock_.nsecsElapsed()));
    }
    emit frameReady();
}

void SaverWorker::releaseWorkerState() {
    ++timerToken_;
    animationReady_ = false;
    mapAnimating_ = false;
    animating_.store(false, std::memory_order_relaxed);
    frameIntervalUs_.store(0, std::memory_order_relaxed);
    frame_.reset();
    active_ = SaverSnapshot{};
    haveActive_ = false;
    displayed_.reset();
}

} // namespace hud::qt
