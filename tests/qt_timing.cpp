// Opt-in M3D timing probe for the production Qt rendering paths.
//
// This is deliberately not a CTest: timing assertions are host-dependent. Build
// with -DNORAD_BUILD_TIMING=ON and run under QT_QPA_PLATFORM=offscreen. The
// default output is a single JSON document; use --output to retain a run for
// comparison with a matching Windows baseline.
#include "qt/map_canvas.hpp"
#include "qt/overlay_widget.hpp"
#include "qt/screensaver_widget.hpp"
#include "qt/screensaver_worker.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSysInfo>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

using namespace hud;
using namespace hud::qt;

namespace {

constexpr Tick kUtc = 1'700'000'000;
constexpr Tick kStartNow = 1'000;

struct CpuTimes {
    qint64 process = 0;
    qint64 thread = 0;
};

#ifdef Q_OS_WIN
qint64 fileTimeNs(quint64 value) {
    return qint64(value) * 100; // FILETIME is expressed in 100 ns units.
}
#endif

CpuTimes cpuTimes() {
#ifdef Q_OS_WIN
    FILETIME created{}, exited{}, kernel{}, user{};
    CpuTimes result;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        ULARGE_INTEGER k{}, u{};
        k.LowPart = kernel.dwLowDateTime;
        k.HighPart = kernel.dwHighDateTime;
        u.LowPart = user.dwLowDateTime;
        u.HighPart = user.dwHighDateTime;
        result.process = fileTimeNs(k.QuadPart + u.QuadPart);
    }
    if (GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
        ULARGE_INTEGER k{}, u{};
        k.LowPart = kernel.dwLowDateTime;
        k.HighPart = kernel.dwHighDateTime;
        u.LowPart = user.dwLowDateTime;
        u.HighPart = user.dwHighDateTime;
        result.thread = fileTimeNs(k.QuadPart + u.QuadPart);
    }
    return result;
#else
    auto readClock = [](clockid_t id) -> qint64 {
        timespec ts{};
        if (clock_gettime(id, &ts) != 0) return 0;
        return qint64(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
    };
    return {readClock(CLOCK_PROCESS_CPUTIME_ID), readClock(CLOCK_THREAD_CPUTIME_ID)};
#endif
}

struct Stats {
    int count = 0;
    double mean = 0;
    double p50 = 0;
    double p95 = 0;
    double p99 = 0;
    double min = 0;
    double max = 0;
};

Stats summarize(std::vector<double> values) {
    Stats result;
    if (values.empty()) return result;
    std::sort(values.begin(), values.end());
    result.count = int(values.size());
    result.mean = std::accumulate(values.begin(), values.end(), 0.0) / values.size();
    auto percentile = [&](double p) {
        const double at = p * double(values.size() - 1);
        const size_t lo = size_t(std::floor(at));
        const size_t hi = size_t(std::ceil(at));
        const double fraction = at - double(lo);
        return values[lo] * (1.0 - fraction) + values[hi] * fraction;
    };
    result.p50 = percentile(0.50);
    result.p95 = percentile(0.95);
    result.p99 = percentile(0.99);
    result.min = values.front();
    result.max = values.back();
    return result;
}

QJsonObject statsJson(const Stats& value, const char* suffix) {
    const QString suffixText = QString::fromLatin1(suffix);
    return {
        {QStringLiteral("count") + suffixText, value.count},
        {QStringLiteral("mean") + suffixText, value.mean},
        {QStringLiteral("p50") + suffixText, value.p50},
        {QStringLiteral("p95") + suffixText, value.p95},
        {QStringLiteral("p99") + suffixText, value.p99},
        {QStringLiteral("min") + suffixText, value.min},
        {QStringLiteral("max") + suffixText, value.max},
    };
}

void merge(QJsonObject& target, const QJsonObject& extra) {
    for (auto it = extra.begin(); it != extra.end(); ++it) target.insert(it.key(), it.value());
}

struct Run {
    QString name;
    std::vector<double> wallMs;
    std::vector<double> processCpuMs;
    std::vector<double> threadCpuMs;
    qint64 wallNs = 0;
    qint64 processCpuNs = 0;
    qint64 threadCpuNs = 0;
    bool valid = true;
    QJsonObject metadata;
};

Run measure(const QString& name, int warmup, int frames,
            const std::function<void(int)>& setup,
            const std::function<bool(int)>& body) {
    Run run;
    run.name = name;
    QElapsedTimer wall;
    for (int i = 0; i < warmup + frames; ++i) {
        setup(i);
        const CpuTimes cpuBefore = cpuTimes();
        wall.start();
        const bool ok = body(i);
        const qint64 elapsed = wall.nsecsElapsed();
        const CpuTimes cpuAfter = cpuTimes();
        if (i < warmup) continue;
        run.valid = run.valid && ok;
        run.wallMs.push_back(double(elapsed) / 1e6);
        run.processCpuMs.push_back(double(cpuAfter.process - cpuBefore.process) / 1e6);
        run.threadCpuMs.push_back(double(cpuAfter.thread - cpuBefore.thread) / 1e6);
        run.wallNs += elapsed;
        run.processCpuNs += cpuAfter.process - cpuBefore.process;
        run.threadCpuNs += cpuAfter.thread - cpuBefore.thread;
    }
    return run;
}

QJsonObject runJson(const Run& run) {
    QJsonObject object{
        {QStringLiteral("scene"), run.name},
        {QStringLiteral("valid"), run.valid},
        {QStringLiteral("frames"), int(run.wallMs.size())},
        {QStringLiteral("cpu_basis"), QStringLiteral("process=CLOCK_PROCESS_CPUTIME_ID/GetProcessTimes; thread=CLOCK_THREAD_CPUTIME_ID/GetThreadTimes")},
        {QStringLiteral("wall_seconds"), double(run.wallNs) / 1e9},
        {QStringLiteral("process_cpu_seconds"), double(run.processCpuNs) / 1e9},
        {QStringLiteral("render_thread_cpu_seconds"), double(run.threadCpuNs) / 1e9},
        {QStringLiteral("process_cpu_per_wall"), run.wallNs ? double(run.processCpuNs) / double(run.wallNs) : 0.0},
        {QStringLiteral("render_thread_cpu_per_wall"), run.wallNs ? double(run.threadCpuNs) / double(run.wallNs) : 0.0},
    };
    merge(object, statsJson(summarize(run.wallMs), "_wall_ms"));
    merge(object, statsJson(summarize(run.processCpuMs), "_process_cpu_ms"));
    merge(object, statsJson(summarize(run.threadCpuMs), "_thread_cpu_ms"));
    merge(object, run.metadata);
    return object;
}

struct Scene {
    Config config;
    Model model;
    int width = 0;
    int height = 0;
};

Scene fixedOverlayScene() {
    Scene scene;
    Config& config = scene.config;
    config.windowed = false;
    config.scale = 100;
    config.columns = 2;
    config.rows = 2;
    config.animate = false;
    config.fullMap = false;
    config.setAllReadings(false);
    for (Metric id : {Cpu, Ram, Clock, Weather, Moon, Satellites})
        config.setReading(id, true);
    scene.width = 640;
    scene.height = 500;
    Model& model = scene.model;
    model.viewUtc = kUtc;
    model.sample[Cpu].title = L"CPU LOAD";
    model.sample[Cpu].digits = L"23";
    model.sample[Cpu].unit = L"%";
    model.sample[Cpu].percent = 23;
    model.sample[Cpu].value = 23;
    model.sample[Ram].title = L"MEMORY";
    model.sample[Ram].digits = L"4.2";
    model.sample[Ram].unit = L"GB";
    model.sample[Ram].percent = 55;
    model.sample[Ram].value = 55;
    model.sample[Weather].title = L"WEATHER";
    model.sample[Weather].digits = L"18";
    model.sample[Weather].unit = L"°C";
    model.sample[Clock].title = L"UTC";
    model.sample[Clock].digits = L"12:00";
    model.layout.grid = Grid{320, config.columns, config.rows};
    model.arrange(config);
    model.layout.grid.pack(model, config);
    return scene;
}

Scene saverScene(bool fullMap, int width = 960, int height = 540) {
    Scene scene;
    Config& config = scene.config;
    config.scale = 100;
    config.columns = 1;
    config.rows = 1;
    // Full-map animation is part of the paced scenes. With animation off the
    // worker correctly goes inert after its first frame.
    config.animate = true;
    config.fullMap = fullMap;
    config.setAllReadings(false);
    if (fullMap) {
        config.setReading(Aircraft, true);
        config.setReading(Marine, true);
        config.setReading(Satellites, true);
    } else {
        for (Metric id : {Cpu, Ram, Clock}) config.setReading(id, true);
    }
    scene.width = width;
    scene.height = height;
    Model& model = scene.model;
    model.viewUtc = kUtc;
    model.sample[Cpu].title = L"CPU LOAD";
    model.sample[Cpu].digits = L"23";
    model.sample[Cpu].unit = L"%";
    model.sample[Cpu].percent = 23;
    model.sample[Cpu].value = 23;
    model.sample[Ram].title = L"MEMORY";
    model.sample[Ram].digits = L"4.2";
    model.sample[Ram].unit = L"GB";
    model.sample[Ram].percent = 55;
    model.sample[Ram].value = 55;
    model.sample[Clock].title = L"UTC";
    model.sample[Clock].digits = L"12:00";
    if (fullMap) {
        model.air.select(config.place);
        model.air.feed.ok = true;
        model.air.stamp = kUtc;
        for (int i = 0; i < 24; ++i) {
            model.air.feed.planes.push_back(Flight{
                std::wstring(L"FLT") + std::to_wstring(i), double(20 + i % 4),
                double((i * 37) % 360), double(35 + (i * 11) % 260),
                double(1200 + i * 320), double(110 + i * 7), double((i * 29) % 360)});
            auto& plane = model.air.feed.planes.back();
            plane.address = 0x100000 + unsigned(i);
            plane.age = 0;
        }
        model.marine.select(config.place, false);
        model.marine.feed.ok = true;
        for (int i = 0; i < 16; ++i) {
            model.marine.feed.include({unsigned(50 + i), std::wstring(L"SHIP") + std::to_wstring(i),
                                       3, double((i * 43) % 360), 0, 0, 0, 0, 0, true});
        }
        auto& sky = model.satellites.sky;
        sky.center = config.place;
        sky.computed = kUtc;
        sky.hideStarlink = config.hideStarlink;
        for (int i = 0; i < 18; ++i)
            sky.mapObjects.push_back({L"SAT-" + std::to_wstring(i), unsigned(999000 + i),
                                      370.0 + i * 11, double(i * 20), 60.0 - i * 2});
    }
    model.layout.grid = SaverFrame::gridFor(width, height);
    model.arrange(config);
    model.layout.grid.pack(model, config);
    return scene;
}

MapSelectionState mapState(const Config& config) {
    MapSelectionState state;
    state.window = true;
    state.focus = Aircraft;
    state.radius = 100;
    state.location = config.place;
    state.home = config.place;
    state.density = config.windowDensity;
    state.minutes = config.windowMinutes;
    return state;
}

struct MapScene {
    Scene scene = saverScene(true, 800, 600);
    Config config = [] {
        Scene base = saverScene(true, 800, 600);
        return mapSelection(base.config, mapState(base.config));
    }();
    MapSelectionState state = mapState(config);
    FullMapView view;
    MapPicks picks;
    std::vector<std::uint32_t> pixels;
    QImage image;

    MapScene() {
        view.windowed = true;
        view.widget = false;
        view.manual.miles = state.radius;
        view.manual.dpi = 1.0f;
        view.manual.layer = state.focus;
        view.manual.startingCity = state.home;
        view.resize(scene.width, scene.height, 0);
        view.collect(scene.model, config, kUtc, kStartNow);
    }

    bool paint(Tick now) {
        view.paint(pixels, now, &picks);
        for (auto& pixel : pixels) pixel |= 0xff000000u;
        const int w = view.width;
        const int h = view.height;
        if (w <= 0 || h <= 0 || pixels.size() < std::size_t(w) * h) return false;
        const QImage frame(reinterpret_cast<const uchar*>(pixels.data()),
                           w, h, w * int(sizeof(std::uint32_t)), QImage::Format_RGB32);
        image = frame.copy();
        return !image.isNull();
    }
};

QJsonObject metadataFor(const Scene& scene, const QString& path, int intervalUs = 0) {
    return {
        {QStringLiteral("path"), path},
        {QStringLiteral("width"), scene.width},
        {QStringLiteral("height"), scene.height},
        {QStringLiteral("scale_percent"), scene.config.scale},
        {QStringLiteral("skin"), int(scene.config.skin)},
        {QStringLiteral("full_map"), scene.config.fullMap},
        {QStringLiteral("animate"), scene.config.animate},
        {QStringLiteral("utc"), qint64(scene.model.viewUtc)},
        {QStringLiteral("expected_frame_interval_us"), intervalUs},
    };
}

Run overlayRender(int warmup, int frames, bool paint) {
    Scene scene = fixedOverlayScene();
    OverlayWidget widget;
    widget.resize(scene.width, scene.height);
    QImage target(scene.width, scene.height, QImage::Format_ARGB32_Premultiplied);
    target.fill(Qt::transparent);
    if (!widget.renderFrame(scene.model, scene.config, kUtc)) {
        Run failed;
        failed.name = paint ? QStringLiteral("overlay-paint")
                            : QStringLiteral("overlay-render");
        failed.valid = false;
        return failed;
    }
    Run run = measure(paint ? QStringLiteral("overlay-paint") : QStringLiteral("overlay-render"),
                      warmup, frames, [](int) {}, [&](int) {
        if (paint) {
            target.fill(Qt::transparent);
            widget.render(&target);
            return widget.hasFrame() && !target.isNull();
        }
        return widget.renderFrame(scene.model, scene.config, kUtc);
    });
    run.metadata = metadataFor(scene, paint
        ? QStringLiteral("OverlayWidget::paintEvent via QWidget::render")
        : QStringLiteral("OverlayWidget::renderFrame (Surface::render + QImage copy)"));
    return run;
}

Run mapRender(int warmup, int frames, bool animated, bool snapshot) {
    MapScene map;
    MapCanvas canvas;
    canvas.resize(map.scene.width, map.scene.height);
    const QString mode = snapshot ? QStringLiteral("snapshot")
                                  : animated ? QStringLiteral("animated") : QStringLiteral("static");
    if (snapshot) {
        canvas.show();
        canvas.showSnapshot(map.scene.model, map.config, map.state, kUtc);
        if (!canvas.hasFrame()) {
            Run failed;
            failed.name = QStringLiteral("map-window-snapshot");
            failed.valid = false;
            return failed;
        }
    }
    const int intervalUs = map.view.frameInterval();
    Run run = measure(QStringLiteral("map-%1").arg(mode), warmup, frames, [&](int) {
        if (!snapshot) map.view.collect(map.scene.model, map.config, kUtc, kStartNow);
    }, [&](int i) {
        if (snapshot) {
            canvas.showSnapshot(map.scene.model, map.config, map.state, kUtc);
            return canvas.hasFrame() && canvas.frameImage().size() == QSize(map.scene.width, map.scene.height);
        }
        const Tick now = kStartNow + (animated ? Tick(i) * intervalUs / 1000 : 0);
        return map.paint(now);
    });
    run.metadata = metadataFor(map.scene,
        snapshot ? QStringLiteral("MapCanvas::showSnapshot (collect + FullMapView::paint + copy)")
                 : QStringLiteral("FullMapView::paint + MapCanvas-equivalent alpha/copy"), intervalUs);
    run.metadata.insert(QStringLiteral("map_animating"), map.view.animating());
    run.metadata.insert(QStringLiteral("map_tracked_contacts"), int(map.view.targets.size()));
    canvas.hide();
    return run;
}

Run saverRender(int warmup, int frames, bool fullMap, bool incremental) {
    Scene scene = saverScene(fullMap, fullMap ? 640 : 960, fullMap ? 480 : 540);
    const int intervalUs = fullMap ? 33333 : 0;
    auto frame = std::make_unique<SaverFrame>();
    frame->widget = false;
    frame->atlas.motion.live = true;
    Model working = scene.model;
    const bool initial = frame->render(working, scene.config, scene.width, scene.height,
                                      kUtc, kStartNow);
    if (!initial) {
        Run failed;
        failed.name = QStringLiteral("screensaver-render");
        failed.valid = false;
        return failed;
    }
    Run run = measure(fullMap
                          ? (incremental ? QStringLiteral("screensaver-fullmap-frame")
                                         : QStringLiteral("screensaver-fullmap-collect"))
                          : QStringLiteral("screensaver-render"),
                      warmup, frames, [&](int) {
        if (!incremental) working = scene.model;
    }, [&](int i) {
        if (!incremental)
            return frame->render(working, scene.config, scene.width, scene.height,
                                 kUtc, kStartNow + Tick(i) * intervalUs / 1000);
        auto& output = static_cast<SaverImage&>(*frame);
        output.width = frame->survey.width;
        output.height = frame->survey.height;
        output.motion.clear();
        output.previous.clear();
        frame->survey.paint(output.pixels, kStartNow + Tick(i + warmup) * intervalUs / 1000,
                            nullptr);
        output.mapType = frame->survey.featured;
        return output.width > 0 && output.height > 0 && !output.pixels.empty();
    });
    run.metadata = metadataFor(scene,
        incremental ? QStringLiteral("SaverWorker animation path (FullMapView::paint)")
                    : QStringLiteral("SaverFrame::render"), intervalUs);
    run.metadata.insert(QStringLiteral("motion_tracks"), int(frame->motion.tracks.size()));
    run.metadata.insert(QStringLiteral("frame_interval_us"), frame->survey.frameInterval());
    return run;
}

Run saverPresentation(int warmup, int frames, bool motion) {
    Scene scene = saverScene(false, 960, 540);
    SaverFrame frame;
    frame.atlas.motion.live = true;
    Model model = scene.model;
    if (!frame.render(model, scene.config, scene.width, scene.height, kUtc, kStartNow)) {
        Run failed;
        failed.name = QStringLiteral("screensaver-present");
        failed.valid = false;
        return failed;
    }
    if (motion) {
        MotionLayer::Track track{};
        track.kind = MotionLayer::Pulse;
        track.path = {{120.f, 270.f}, {840.f, 270.f}};
        track.color = 0xffffffffu;
        track.stroke = 8.f;
        track.periodMs = 1000;
        frame.motion.live = true;
        frame.motion.candidates = 1;
        frame.motion.tracks.push_back(track);
    }
    SaverWidget widget;
    widget.resize(scene.width, scene.height);
    QImage target(scene.width, scene.height, QImage::Format_RGB32);
    target.fill(Qt::black);
    if (motion && !widget.presentFrame(frame)) {
        Run failed;
        failed.name = QStringLiteral("screensaver-paint-motion");
        failed.valid = false;
        return failed;
    }
    quint64 paintsBefore = 0;
    quint64 motionPaintsBefore = 0;
    Run run = measure(motion ? QStringLiteral("screensaver-paint-motion")
                             : QStringLiteral("screensaver-present-copy"),
                      warmup, frames, [&](int i) {
        paintsBefore = widget.paintCount();
        motionPaintsBefore = widget.motionPaintCount();
        widget.setPresentationTimestamp(kStartNow + Tick(i) * 40);
    }, [&](int) {
        if (motion) {
            target.fill(Qt::black);
            widget.render(&target);
            return widget.paintCount() == paintsBefore + 1 &&
                   widget.motionPaintCount() == motionPaintsBefore + 1;
        }
        return widget.presentFrame(frame);
    });
    run.metadata = metadataFor(scene,
        motion ? QStringLiteral("SaverWidget::paintEvent with MotionLayer")
               : QStringLiteral("SaverWidget::presentFrame"), 40000);
    run.metadata.insert(QStringLiteral("motion_tracks"), int(frame.motion.tracks.size()));
    run.metadata.insert(QStringLiteral("motion_paint_count"), qint64(widget.motionPaintCount()));
    return run;
}

struct PaceResult {
    QString name;
    bool valid = false;
    int expectedIntervalUs = 0;
    std::vector<double> intervalsMs;
    std::vector<int> expectedIntervalsUs;
    std::vector<double> presentedIntervalsMs;
    std::vector<int> presentedExpectedIntervalsUs;
    qint64 elapsedNs = 0;
    qint64 processCpuNs = 0;
    qint64 threadCpuNs = 0;
    QJsonObject metadata;
};

class PaintObserver : public QObject {
public:
    std::function<void()> onPaint;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Paint && onPaint) onPaint();
        return QObject::eventFilter(watched, event);
    }
};

void runEventLoopFor(int durationMs) {
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    timer.setInterval(durationMs);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start();
    loop.exec();
}

PaceResult workerPacing(int durationMs) {
    PaceResult result;
    result.name = QStringLiteral("screensaver-fullmap-pacing");
    Scene scene = saverScene(true, 640, 480);
    // The full-map tour only marks `tracking` for the featured layer. Keep
    // this pacing scene on the moving aircraft layer; the mixed-feed scene is
    // covered by the render microbenchmarks, while stationary marine targets
    // correctly allow the worker to idle.
    scene.config.setAllReadings(false);
    scene.config.setReading(Aircraft, true);
    QThread thread;
    auto* worker = new SaverWorker;
    worker->moveToThread(&thread);
    QElapsedTimer clock;
    clock.start();
    auto intervals = std::make_shared<std::vector<qint64>>();
    auto last = std::make_shared<qint64>(-1);
    auto frames = std::make_shared<std::atomic<int>>(0);
    auto expected = std::make_shared<std::atomic<int>>(0);
    auto expectedIntervals = std::make_shared<std::vector<int>>();
    auto connection = QObject::connect(worker, &SaverWorker::frameReady,
        QCoreApplication::instance(), [worker, intervals, last, frames, expected, expectedIntervals, &clock] {
            SaverImage image;
            if (!worker->takeFrame(image)) return;
            const qint64 now = clock.nsecsElapsed();
            if (*last >= 0) intervals->push_back(now - *last);
            *last = now;
            expected->store(worker->frameIntervalUs(), std::memory_order_relaxed);
            expectedIntervals->push_back(worker->frameIntervalUs());
            frames->fetch_add(1, std::memory_order_relaxed);
        }, Qt::QueuedConnection);
    const CpuTimes cpuBefore = cpuTimes();
    thread.start();
    worker->submit(scene.model, scene.config, scene.width, scene.height, kUtc, true);
    QElapsedTimer runClock;
    runClock.start();
    runEventLoopFor(durationMs);
    const CpuTimes cpuAfter = cpuTimes();
    result.elapsedNs = runClock.nsecsElapsed();
    result.processCpuNs = cpuAfter.process - cpuBefore.process;
    result.threadCpuNs = cpuAfter.thread - cpuBefore.thread;
    QObject::disconnect(connection);
    worker->cancel();
    thread.quit();
    const bool joined = thread.wait(5000);
    delete worker;
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    result.valid = joined && frames->load() > 1;
    result.expectedIntervalUs = expected->load();
    result.expectedIntervalsUs = *expectedIntervals;
    for (qint64 ns : *intervals) result.intervalsMs.push_back(double(ns) / 1e6);
    result.presentedIntervalsMs = result.intervalsMs;
    result.metadata = metadataFor(scene,
        QStringLiteral("SaverWorker frameReady cadence (GUI thread)"),
        result.expectedIntervalUs);
    result.metadata.insert(QStringLiteral("frames_presented"), frames->load());
    result.metadata.insert(QStringLiteral("join_ok"), joined);
    return result;
}

PaceResult mapPacing(int durationMs) {
    PaceResult result;
    result.name = QStringLiteral("map-window-pacing");
    MapScene map;
    MapCanvas canvas;
    canvas.resize(map.scene.width, map.scene.height);
    canvas.show();
    canvas.showSnapshot(map.scene.model, map.config, map.state, kUtc);
    result.expectedIntervalUs = canvas.view().frameInterval();
    QElapsedTimer clock;
    clock.start();
    qint64 lastKey = canvas.frameImage().cacheKey();
    qint64 lastNs = -1;
    PaintObserver observer;
    observer.onPaint = [&] {
        const qint64 key = canvas.frameImage().cacheKey();
        if (!key || key == lastKey) return;
        const qint64 now = clock.nsecsElapsed();
        if (lastNs >= 0) result.intervalsMs.push_back(double(now - lastNs) / 1e6);
        lastNs = now;
        lastKey = key;
    };
    canvas.installEventFilter(&observer);
    const CpuTimes cpuBefore = cpuTimes();
    QElapsedTimer runClock;
    runClock.start();
    runEventLoopFor(durationMs);
    const CpuTimes cpuAfter = cpuTimes();
    result.elapsedNs = runClock.nsecsElapsed();
    result.processCpuNs = cpuAfter.process - cpuBefore.process;
    result.threadCpuNs = cpuAfter.thread - cpuBefore.thread;
    canvas.removeEventFilter(&observer);
    canvas.hide();
    result.valid = result.intervalsMs.size() > 1;
    result.metadata = metadataFor(map.scene,
        QStringLiteral("MapCanvas paint cadence; QImage::cacheKey observations"),
        result.expectedIntervalUs);
    result.metadata.insert(QStringLiteral("frames_presented"), int(result.intervalsMs.size() + 1));
    result.metadata.insert(QStringLiteral("map_animating"), canvas.view().animating());
    return result;
}

PaceResult saverPresentationPacing(int durationMs) {
    PaceResult result;
    result.name = QStringLiteral("screensaver-motion-presentation-pacing");
    Scene scene = saverScene(false, 960, 540);
    SaverFrame frame;
    frame.atlas.motion.live = true;
    Model model = scene.model;
    if (!frame.render(model, scene.config, scene.width, scene.height, kUtc, kStartNow)) {
        result.valid = false;
        return result;
    }
    MotionLayer::Track track{};
    track.kind = MotionLayer::Pulse;
    track.path = {{120.f, 270.f}, {840.f, 270.f}};
    track.color = 0xffffffffu;
    track.stroke = 8.f;
    track.periodMs = 1000;
    frame.motion.live = true;
    frame.motion.candidates = 1;
    frame.motion.tracks.push_back(track);

    SaverWidget widget;
    widget.resize(scene.width, scene.height);
    widget.setPresentationTimestamp(kStartNow);
    QElapsedTimer clock;
    clock.start();
    auto paints = std::make_shared<std::vector<qint64>>();
    auto motionPaints = std::make_shared<int>(0);
    PaintObserver observer;
    observer.onPaint = [&] {
        paints->push_back(clock.nsecsElapsed());
        if (widget.motionPaintCount()) *motionPaints = int(widget.motionPaintCount());
    };
    widget.installEventFilter(&observer);
    const CpuTimes cpuBefore = cpuTimes();
    widget.show();
    const bool presented = widget.presentFrame(frame);
    QElapsedTimer runClock;
    runClock.start();
    runEventLoopFor(durationMs);
    const CpuTimes cpuAfter = cpuTimes();
    widget.removeEventFilter(&observer);
    widget.hide();
    result.elapsedNs = runClock.nsecsElapsed();
    result.processCpuNs = cpuAfter.process - cpuBefore.process;
    result.threadCpuNs = cpuAfter.thread - cpuBefore.thread;
    result.expectedIntervalUs = 40000;
    result.expectedIntervalsUs.assign(paints->size(), 40000);
    for (std::size_t i = 1; i < paints->size(); ++i)
        result.presentedIntervalsMs.push_back(double((*paints)[i] - (*paints)[i - 1]) / 1e6);
    result.intervalsMs = result.presentedIntervalsMs;
    result.valid = presented && paints->size() > 2 && *motionPaints > 2;
    result.metadata = metadataFor(scene,
        QStringLiteral("SaverWidget::paintEvent driven by the 40 ms motion timer"),
        result.expectedIntervalUs);
    result.metadata.insert(QStringLiteral("paint_events"), int(paints->size()));
    result.metadata.insert(QStringLiteral("motion_paint_count"), *motionPaints);
    result.metadata.insert(QStringLiteral("presentation_interval_us"), 40000);
    return result;
}

QJsonObject paceJson(const PaceResult& result) {
    const Stats stats = summarize(result.intervalsMs);
    QJsonObject object{
        {QStringLiteral("scene"), result.name},
        {QStringLiteral("valid"), result.valid},
        {QStringLiteral("expected_frame_interval_us"), result.expectedIntervalUs},
        {QStringLiteral("observed_intervals"), int(result.intervalsMs.size())},
        {QStringLiteral("wall_seconds"), double(result.elapsedNs) / 1e9},
        {QStringLiteral("process_cpu_seconds"), double(result.processCpuNs) / 1e9},
        {QStringLiteral("gui_thread_cpu_seconds"), double(result.threadCpuNs) / 1e9},
        {QStringLiteral("process_cpu_per_wall"), result.elapsedNs
            ? double(result.processCpuNs) / double(result.elapsedNs) : 0.0},
        {QStringLiteral("note"), QStringLiteral("Pacing uses event-driven offscreen delivery; no compositor or physical display is present.")},
    };
    merge(object, statsJson(stats, "_interval_ms"));
    merge(object, result.metadata);
    return object;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("norad-render-timing"));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("M3D Qt renderer CPU/frame timing probe"));
    parser.addHelpOption();
    QCommandLineOption outputOption(QStringList{QStringLiteral("o"), QStringLiteral("output")},
        QStringLiteral("Write JSON to this path instead of standard output."),
        QStringLiteral("path"));
    QCommandLineOption framesOption(QStringLiteral("frames"),
        QStringLiteral("Measured frames per microbenchmark."), QStringLiteral("count"),
        QStringLiteral("120"));
    QCommandLineOption warmupOption(QStringLiteral("warmup"),
        QStringLiteral("Warmup frames per microbenchmark."), QStringLiteral("count"),
        QStringLiteral("12"));
    QCommandLineOption durationOption(QStringLiteral("duration-ms"),
        QStringLiteral("Duration for each live pacing run."), QStringLiteral("ms"),
        QStringLiteral("3000"));
    parser.addOptions({outputOption, framesOption, warmupOption, durationOption});
    parser.process(app);

    const int frames = std::clamp(parser.value(framesOption).toInt(), 1, 10000);
    const int warmup = std::clamp(parser.value(warmupOption).toInt(), 0, 1000);
    const int durationMs = std::clamp(parser.value(durationOption).toInt(), 250, 60000);

    QJsonArray runs;
    const std::vector<Run> measured = {
        overlayRender(warmup, frames, false),
        overlayRender(warmup, frames, true),
        mapRender(warmup, frames, false, false),
        mapRender(warmup, frames, true, false),
        mapRender(warmup, std::max(1, frames / 2), false, true),
        saverRender(warmup, frames, false, false),
        saverRender(warmup, std::max(1, frames / 2), true, false),
        saverRender(warmup, frames, true, true),
        saverPresentation(warmup, frames, false),
        saverPresentation(warmup, frames, true),
    };
    bool valid = true;
    for (const Run& run : measured) {
        valid = valid && run.valid;
        runs.append(runJson(run));
    }
    const PaceResult workerPace = workerPacing(durationMs);
    const PaceResult mapPace = mapPacing(durationMs);
    const PaceResult saverPace = saverPresentationPacing(durationMs);
    valid = valid && workerPace.valid && mapPace.valid && saverPace.valid;
    runs.append(paceJson(workerPace));
    runs.append(paceJson(mapPace));
    runs.append(paceJson(saverPace));

    QJsonObject root{
        {QStringLiteral("schema"), QStringLiteral("norad-qt-render-timing-v1")},
        {QStringLiteral("milestone"), QStringLiteral("M3D")},
        {QStringLiteral("valid"), valid},
        {QStringLiteral("qt_version"), QString::fromLatin1(qVersion())},
        {QStringLiteral("build_abi"), QSysInfo::buildAbi()},
        {QStringLiteral("kernel"), QSysInfo::kernelType() + QLatin1Char(' ') + QSysInfo::kernelVersion()},
        {QStringLiteral("cpu_architecture"), QSysInfo::currentCpuArchitecture()},
        {QStringLiteral("machine_host_name"), QSysInfo::machineHostName()},
        {QStringLiteral("qt_platform"), QStringLiteral("offscreen (required for repeatability)")},
        {QStringLiteral("frames_per_microbenchmark"), frames},
        {QStringLiteral("warmup_frames"), warmup},
        {QStringLiteral("pacing_duration_ms"), durationMs},
        {QStringLiteral("runs"), runs},
        {QStringLiteral("limitations"), QJsonArray{
            QStringLiteral("No Windows legacy baseline is present; this run does not establish the M3D <=25% cross-OS verdict."),
            QStringLiteral("Offscreen Qt avoids physical display/compositor presentation and is not equivalent to a Windows desktop capture."),
            QStringLiteral("Microbenchmarks call the production render/copy/paint paths; pacing runs use the production map and saver timers."),
            QStringLiteral("Map full-map collection and per-frame paint are reported separately; snapshot is the collect+paint case."),
        }},
    };
    const QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (parser.isSet(outputOption)) {
        QFile file(parser.value(outputOption));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            std::fprintf(stderr, "cannot open timing output: %s\n",
                         qPrintable(file.fileName()));
            return 2;
        }
        if (file.write(json) != json.size()) return 2;
    } else {
        std::fwrite(json.constData(), 1, size_t(json.size()), stdout);
    }
    return valid ? 0 : 1;
}