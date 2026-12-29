// M2 Qt shell tests. Run under QT_QPA_PLATFORM=offscreen with an isolated
// temporary profile so the user's real config is never touched.
#include "qt/map_canvas.hpp"
#include "qt/overlay_widget.hpp"
#include "qt/placeholder_windows.hpp"
#include "qt/shell_controller.hpp"
#include "qt/qt_util.hpp"
#include "qt/qt_http_client.hpp"
#include "qt/qt_paths.hpp"
#include "platform/platform.hpp"

#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QProcess>
#include <QProcessEnvironment>
#include <QLocale>
#include <QScreen>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QUrl>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>

using namespace hud;
using namespace hud::qt;

#define CHECK(test) do{if(!(test)){std::cerr<<"  CHECK failed at line "<<__LINE__<<": "<<#test<<std::endl;return false;}}while(false)

namespace {

std::filesystem::path tempRoot(const char* tag) {
    static unsigned counter = 0;
    const auto dir = std::filesystem::temp_directory_path() /
        (std::string("norad-qt-test-") + tag + "-" + std::to_string(processSeed()) +
         "-" + std::to_string(counter++));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

Rect screenWork() {
    auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    QScreen* screen = gui ? gui->primaryScreen() : nullptr;
    if (!screen) return {};
    const QRect area = screen->availableGeometry();
    Rect r;
    r.left = area.left();
    r.top = area.top();
    r.right = area.left() + area.width();
    r.bottom = area.top() + area.height();
    return r;
}

bool waitFor(const std::function<bool()>& predicate, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (predicate()) return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(20);
    }
    return predicate();
}

bool testOverlayPlacementAndConfigRoundTrip() {
    const auto root = tempRoot("config");
    const auto profilePath = root / "nested" / "deeper" / "norad-at-home.json";
    const auto profileWide = profilePath.wstring();

    Config seed;
    seed.windowed = false;
    seed.corner = 3;
    seed.margin = 15;
    seed.scale = 100;
    seed.columns = 1;
    seed.rows = 1;
    seed.selectMode(SystemMode);
    CHECK(saveConfig(profileWide, seed));

    Config loaded;
    CHECK(loadConfig(profileWide, loaded));
    CHECK(!loaded.windowed && loaded.corner == 3 && loaded.margin == 15);
    CHECK(loaded.mode == SystemMode);

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profileWide), true));
    CHECK(controller.configPath() == QString::fromStdWString(profileWide));
    CHECK(controller.config().windowed == false);
    CHECK(controller.config().corner == 3);
    CHECK(controller.config().margin == 15);
    CHECK(controller.config().mode == SystemMode);

    controller.start(false, false, false, false, false);
    CHECK(!controller.mapOpen());
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());
    CHECK(controller.overlay() != nullptr);
    CHECK(controller.overlay()->testAttribute(Qt::WA_TranslucentBackground));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::Tool));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::FramelessWindowHint));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::WindowStaysOnBottomHint));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
    CHECK(controller.overlay()->windowFlags().testFlag(Qt::WindowTransparentForInput));

    const Rect work = screenWork();
    CHECK(work.right > work.left && work.bottom > work.top);
    const auto verifyAnchor = [&]() -> bool {
        const int width = controller.overlay()->width();
        const int height = controller.overlay()->height();
        CHECK(width > 0 && height > 0);
        const int margin = controller.config().margin;
        const Rect dest = anchor(work, width, height, controller.config().corner, margin);
        CHECK(controller.overlay()->x() == dest.left);
        CHECK(controller.overlay()->y() == dest.top);
        return true;
    };
    CHECK(verifyAnchor());
    // Bottom-right: the panel touches the configured margin from the bottom-right.
    CHECK(controller.overlay()->x() + controller.overlay()->width() == work.right - 15);
    CHECK(controller.overlay()->y() + controller.overlay()->height() == work.bottom - 15);

    // Corner change repositions immediately and schedules a debounced save.
    controller.setCorner(0);
    CHECK(controller.config().corner == 0);
    CHECK(controller.overlay()->x() == work.left + 15);
    CHECK(controller.overlay()->y() == work.top + 15);
    CHECK(verifyAnchor());

    // Menu actions reflect config state.
    CHECK(controller.trayMenu() != nullptr);
    auto* menu = controller.trayMenu();
    auto findAction = [menu](const QString& text) -> QAction* {
        for (QAction* action : menu->actions()) {
            if (action->text() == text) return action;
        }
        return nullptr;
    };
    CHECK(findAction(QStringLiteral("Map window")) != nullptr);
    CHECK(findAction(QStringLiteral("&Settings…")) != nullptr);
    CHECK(findAction(QStringLiteral("Operating mode")) != nullptr);
    CHECK(findAction(QStringLiteral("&Corner")) != nullptr);
    CHECK(findAction(QStringLiteral("&Hold layout")) != nullptr);
    CHECK(findAction(QStringLiteral("&Next reading")) != nullptr);
    CHECK(findAction(QStringLiteral("H&ide HUD")) != nullptr);
    CHECK(findAction(QStringLiteral("&About && credits")) != nullptr);
    CHECK(findAction(QStringLiteral("&Quit")) != nullptr);
    CHECK(findAction(QStringLiteral("&Corner"))->isVisible());

    // Mode/hold/next/hide-show handlers.
    controller.setMode(int(NetworkMode));
    CHECK(controller.config().mode == NetworkMode);
    CHECK(controller.model().layout.held == false);
    controller.holdOrResume();
    CHECK(controller.model().layout.held == true);
    CHECK(findAction(QStringLiteral("&Resume shuffle")) != nullptr);
    controller.holdOrResume();
    CHECK(controller.model().layout.held == false);
    controller.nextReading();
    controller.hideHud();
    CHECK(controller.hidden());
    CHECK(!controller.overlayVisible());
    CHECK(findAction(QStringLiteral("S&how HUD")) != nullptr);
    controller.showHud();
    CHECK(!controller.hidden());
    CHECK(controller.overlayVisible());
    CHECK(findAction(QStringLiteral("H&ide HUD")) != nullptr);

    // Save now (normally debounced 400 ms) and verify the new profile.
    controller.saveNow();
    Config saved;
    CHECK(loadConfig(profileWide, saved));
    CHECK(!saved.windowed && saved.corner == 0 && saved.mode == NetworkMode);

    // Map placeholder <-> widget mode transitions mirror the legacy window.
    controller.openMap();
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow() && controller.mapWindow()->isVisible());
    CHECK(!controller.overlayVisible());
    // Windowed mode hides widget-only tray entries.
    CHECK(!findAction(QStringLiteral("&Corner"))->isVisible());
    controller.toggleWidgetMode(); // not windowed: closes temporary map, restores HUD
    CHECK(!controller.mapOpen());
    CHECK(controller.overlayVisible());

    controller.config().windowed = true;
    controller.change();
    CHECK(controller.mapOpen());
    CHECK(controller.mapWindow()->isVisible());
    controller.toggleWidgetMode(); // windowed: switches to widget HUD
    CHECK(!controller.config().windowed);
    CHECK(!controller.mapOpen());
    CHECK(controller.overlayVisible());
    controller.saveNow();
    Config widgetMode;
    CHECK(loadConfig(profileWide, widgetMode));
    CHECK(!widgetMode.windowed);

    // IPC commands behave like the tray/default-open actions.
    controller.handleCommand(QStringLiteral("map"));
    CHECK(controller.mapOpen());
    controller.handleCommand(QStringLiteral("settings"));
    CHECK(controller.settingsWindow() && controller.settingsWindow()->isVisible());
    controller.closeMap();
    CHECK(!controller.mapOpen());
    controller.shutdown();

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testMapCanvasPersistentRenderAndConfig() {
    const auto root = tempRoot("map-canvas");
    const auto profile = root / "map.json";
    Config seed;
    seed.windowed = true;
    seed.place = Place{L"Tokyo", 35.6895, 139.6917, L", JP"};
    seed.setAllReadings(false);
    seed.setReading(Aircraft, true);
    seed.setReading(Marine, true);
    seed.setReading(Weather, true);
    CHECK(saveConfig(profile.wstring(), seed));

    ShellController controller;
    CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
    controller.start(false, false, false, false, false);
    CHECK(controller.mapOpen());
    MapPlaceholder* map = controller.mapWindow();
    CHECK(map != nullptr);
    MapCanvas* canvas = map->mapCanvas();
    CHECK(canvas != nullptr);

    CHECK(waitFor([&] { return canvas->hasFrame(); }, 10000));
    const QImage first = canvas->frameImage();
    CHECK(!first.isNull());
    CHECK(first.format() == QImage::Format_RGB32);
    CHECK(first.size() == canvas->size());
    bool opaque = true;
    bool hasGeography = false;
    for (int y = 0; y < first.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(first.constScanLine(y));
        for (int x = 0; x < first.width(); ++x) {
            opaque = opaque && qAlpha(row[x]) == 255;
            hasGeography = hasGeography || row[x] != qRgb(0x18, 0x18, 0x18);
        }
    }
    CHECK(opaque);
    CHECK(hasGeography);

    const FullMapView& view = canvas->view();
    CHECK(view.windowed);
    CHECK(view.config.fullMap);
    CHECK(view.config.browsingMap);
    CHECK(view.config.on(Aircraft));
    CHECK(view.config.on(Marine));
    CHECK(!view.config.on(Weather));
    CHECK(view.config.windowRadius == ManualMap::homeRadius);
    CHECK(view.config.windowAspect > 0);
    CHECK(view.manual.startingCity.name == L"Tokyo");
    CHECK(canvas->picks().plot.right > canvas->picks().plot.left);

    // The canvas/view must survive model refreshes instead of being rebuilt.
    FullMapView* persistent = &canvas->view();
    controller.updateModel(false, false);
    CHECK(controller.mapWindow() == map);
    CHECK(map->mapCanvas() == canvas);
    CHECK(&canvas->view() == persistent);
    CHECK(canvas->hasFrame());

    canvas->resize(800, 600);
    CHECK(waitFor([&] {
        return canvas->hasFrame() && canvas->frameImage().size() == QSize(800, 600);
    }, 5000));

    // Config changes refresh the map-selected home/config, not the HUD config.
    controller.config().place = Place{L"Testville", 40.0, -75.0, L", US"};
    controller.change();
    CHECK(waitFor([&] { return canvas->view().config.place.name == L"Testville"; }, 5000));
    CHECK(canvas->view().config.fullMap);
    CHECK(canvas->view().config.browsingMap);
    CHECK(!canvas->view().config.on(Weather));
    CHECK(controller.config().place.name == L"Testville");

    controller.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testParentDirectoriesCreatedOnSave() {
    const auto root = tempRoot("mkdir");
    const auto path = root / "missing" / "parent" / "profile.json";
    Config c;
    c.corner = 2;
    c.windowed = false;
    // saveConfig itself must create missing XDG-style parent directories.
    CHECK(saveConfig(path.wstring(), c));
    Config loaded;
    CHECK(loadConfig(path.wstring(), loaded));
    CHECK(loaded.corner == 2);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testSingleInstanceIpcAndQuit() {
    const auto root = tempRoot("ipc");
    const auto profile = root / "profile.json";
    const auto home = root / "home";
    const auto runtime = root / "runtime";
    const auto xdg = root / "xdg";
    std::error_code ec;
    std::filesystem::create_directories(home, ec);
    std::filesystem::create_directories(runtime, ec);
    std::filesystem::create_directories(xdg, ec);

    Config seed;
    seed.windowed = false;
    seed.corner = 0;
    seed.margin = 20;
    CHECK(saveConfig(profile.wstring(), seed));

    const QString exe = QStringLiteral(NORAD_QT_EXE_PATH);
    CHECK(QFile::exists(exe));

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.insert(QStringLiteral("HOME"), QString::fromStdWString(home.wstring()));
    env.insert(QStringLiteral("XDG_RUNTIME_DIR"), QString::fromStdWString(runtime.wstring()));
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), QString::fromStdWString(xdg.wstring()));

    auto launch = [&](const QStringList& extra) -> QProcess* {
        auto* process = new QProcess();
        process->setProcessEnvironment(env);
        process->setProcessChannelMode(QProcess::MergedChannels);
        process->setStandardOutputFile(QProcess::nullDevice());
        process->setStandardErrorFile(QProcess::nullDevice());
        process->setProgram(exe);
        process->setArguments(QStringList{QStringLiteral("--config"),
                                          QString::fromStdWString(profile.wstring())} + extra);
        process->start();
        if (!process->waitForStarted(5000)) {
            delete process;
            return nullptr;
        }
        return process;
    };

    QProcess* first = launch({QStringLiteral("--startup")});
    CHECK(first != nullptr);
    // Wait for the IPC server socket to appear (Unix); on other platforms
    // allow the event loop time to acquire the lock and listen.
#ifndef Q_OS_WIN
    const QString seedText = QFileInfo(exe).canonicalFilePath() + QLatin1Char('\n') +
                             QDir::fromNativeSeparators(QString::fromStdWString(home.wstring()));
    const QByteArray key = QCryptographicHash::hash(seedText.toUtf8(), QCryptographicHash::Sha1)
                               .toHex().left(12);
    const QString socketPath = QDir::tempPath() + QStringLiteral("/norad-at-home-") +
                               QString::fromLatin1(key);
    CHECK(waitFor([&] { return QFile::exists(socketPath) && first->state() == QProcess::Running; }, 5000));
#else
    CHECK(waitFor([&] { return first->state() == QProcess::Running; }, 1500));
#endif
    CHECK(first->state() == QProcess::Running);

    // A second launch sends --map to the first instance and exits 0.
    QProcess* second = launch({QStringLiteral("--map")});
    CHECK(second != nullptr && second->waitForFinished(5000));
    CHECK(second->exitStatus() == QProcess::NormalExit && second->exitCode() == 0);
    delete second;

    // --startup does not open Settings in the running instance.
    QProcess* third = launch({QStringLiteral("--startup")});
    CHECK(third != nullptr && third->waitForFinished(5000));
    CHECK(third->exitStatus() == QProcess::NormalExit && third->exitCode() == 0);
    delete third;

    // --quit asks the running instance to save and exit cleanly.
    QProcess* quitter = launch({QStringLiteral("--quit")});
    CHECK(quitter != nullptr && quitter->waitForFinished(10000));
    CHECK(quitter->exitStatus() == QProcess::NormalExit && quitter->exitCode() == 0);
    delete quitter;
    CHECK(first->waitForFinished(10000));
    CHECK(first->exitStatus() == QProcess::NormalExit && first->exitCode() == 0);
    delete first;

    // With no running instance, --quit is a no-op and exits 0.
    QProcess* idleQuit = launch({QStringLiteral("--quit")});
    CHECK(idleQuit != nullptr && idleQuit->waitForFinished(5000));
    CHECK(idleQuit->exitStatus() == QProcess::NormalExit && idleQuit->exitCode() == 0);
    delete idleQuit;

    std::filesystem::remove_all(root, ec);
    return true;
}

bool testQtPathsAndXdgLocations() {
    const auto root = tempRoot("paths");
    const auto config = root / "config";
    const auto data = root / "data";
    const auto cache = root / "cache";
    std::error_code ec;
    std::filesystem::create_directories(config, ec);
    std::filesystem::create_directories(data, ec);
    std::filesystem::create_directories(cache, ec);

    const QByteArray oldConfig = qgetenv("XDG_CONFIG_HOME");
    const QByteArray oldData = qgetenv("XDG_DATA_HOME");
    const QByteArray oldCache = qgetenv("XDG_CACHE_HOME");
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(QString::fromStdWString(config.wstring())));
    qputenv("XDG_DATA_HOME", QFile::encodeName(QString::fromStdWString(data.wstring())));
    qputenv("XDG_CACHE_HOME", QFile::encodeName(QString::fromStdWString(cache.wstring())));

    QApplication::setApplicationName(QStringLiteral("norad-at-home"));
    QApplication::setOrganizationName(QString());
    QtPaths qtPaths;
    CHECK(toQString(qtPaths.configDir()) ==
          QString::fromStdWString(config.wstring()) + QStringLiteral("/norad-at-home"));
    CHECK(toQString(qtPaths.dataDir()) ==
          QString::fromStdWString(data.wstring()) + QStringLiteral("/norad-at-home"));
    CHECK(toQString(qtPaths.cacheDir()) ==
          QString::fromStdWString(cache.wstring()) + QStringLiteral("/norad-at-home"));
    setPaths(&qtPaths);
    CHECK(settingsPath(true) == qtPaths.configDir() + L"/norad-at-home.json");
    setPaths(nullptr);

    if (oldConfig.isEmpty()) qunsetenv("XDG_CONFIG_HOME");
    else qputenv("XDG_CONFIG_HOME", oldConfig);
    if (oldData.isEmpty()) qunsetenv("XDG_DATA_HOME");
    else qputenv("XDG_DATA_HOME", oldData);
    if (oldCache.isEmpty()) qunsetenv("XDG_CACHE_HOME");
    else qputenv("XDG_CACHE_HOME", oldCache);
    std::filesystem::remove_all(root, ec);
    return true;
}

bool testQtHttpClientTransport() {
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.serverPort();
    QByteArray lastRequest;
    QByteArray postBody;
    std::function<QByteArray(const QByteArray&)> handler;

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        while (QTcpSocket* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket]() {
                QByteArray buffer = socket->property("noradBuf").toByteArray();
                buffer += socket->readAll();
                socket->setProperty("noradBuf", buffer);
                const int headerEnd = buffer.indexOf("\r\n\r\n");
                if (headerEnd < 0) return;
                const QByteArray head = buffer.left(headerEnd);
                int contentLength = 0;
                for (const QByteArray& line : head.split('\n')) {
                    const QByteArray trimmed = line.trimmed();
                    if (trimmed.toLower().startsWith("content-length:")) {
                        contentLength = trimmed.mid(15).trimmed().toInt();
                    }
                }
                if (buffer.size() < headerEnd + 4 + contentLength) return;
                if (buffer.contains("\r\n\r\n")) {
                    const int bodyStart = headerEnd + 4;
                    const QByteArray body = buffer.mid(bodyStart, contentLength);
                    if (!body.isEmpty()) postBody = body;
                }
                if (socket->property("noradHandled").toBool()) return;
                socket->setProperty("noradHandled", true);
                lastRequest = buffer;
                const QByteArray response = handler(buffer);
                if (response.isEmpty()) return; // deliberate timeout test
                socket->write(response);
                socket->flush();
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });

    const auto makeResponse = [](const QByteArray& status, const QByteArray& headers,
                                 const QByteArray& body) {
        return "HTTP/1.1 " + status + "\r\n" + headers + "Content-Length: " +
               QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    };
    const QString base = QStringLiteral("http://127.0.0.1:") + QString::number(port);
    QtHttpClient client;

    // Plain GET, custom header, user agent.
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Type: text/plain; charset=utf-8\r\n", "hello");
    };
    HttpRequest request;
    request.url = toWString(base + QStringLiteral("/plain"));
    request.headers.push_back({L"X-Test", L"abc"});
    request.userAgent = L"norad-test/1.0";
    request.timeoutMs = 2000;
    HttpResponse response = client.fetch(request);
    CHECK(response.ok() && response.status == 200);
    CHECK(response.body == "hello");
    CHECK(response.contentType == L"text/plain; charset=utf-8");
    CHECK(lastRequest.startsWith("GET /plain HTTP/1.1\r\n"));
    CHECK(lastRequest.contains("X-Test: abc\r\n"));
    CHECK(lastRequest.contains("User-Agent: norad-test/1.0\r\n"));

    // Gzip response is transparently decoded by QNetworkAccessManager.
    const QByteArray rawJson = R"({"ok":true,"message":"hello gzip"})";
    const QByteArray gzipBody = QByteArray::fromBase64(
        "H4sIAAAAAAAC/6tWys9WsiopKk3VUcpNLS5OTE9VslLKSM3JyVdIr8osUKoFACKbew0iAAAA");
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Encoding: gzip\r\nContent-Type: application/json\r\n",
                            gzipBody);
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/gzip"));
    request.timeoutMs = 2000;
    response = client.fetch(request);
    CHECK(response.ok() && response.status == 200 && response.body == rawJson.toStdString());

    // Deflate response as well.
    const QByteArray deflateBody = QByteArray::fromBase64(
        "eJyrVsrPVrIqKSpN1VHKTS0uTkxPVbJSykjNyclXSK/KLFCqBQDL/QvS");
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Encoding: deflate\r\nContent-Type: application/json\r\n",
                            deflateBody);
    };
    request.url = toWString(base + QStringLiteral("/deflate"));
    response = client.fetch(request);
    CHECK(response.ok() && response.body == rawJson.toStdString());

    // Redirects are off by default and followed when requested.
    handler = [&](const QByteArray& raw) {
        if (raw.startsWith("GET /redirect ")) {
            return makeResponse("302 Found",
                                "Location: " + base.toLatin1() + "/final\r\n", {});
        }
        return makeResponse("200 OK", "Content-Type: text/plain\r\n", "final");
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/redirect"));
    request.timeoutMs = 2000;
    request.followRedirects = false;
    response = client.fetch(request);
    CHECK(response.status == 302 && response.error.empty());
    request.followRedirects = true;
    response = client.fetch(request);
    CHECK(response.ok() && response.status == 200 && response.body == "final");
    CHECK(lastRequest.startsWith("GET /final "));

    // Retry-After numeric and HTTP-date parsing.
    handler = [&](const QByteArray& raw) {
        if (raw.startsWith("GET /retry-date ")) {
            const QDateTime when = QDateTime::currentDateTimeUtc().addSecs(30);
            const QByteArray date = QLocale::c()
                .toString(when, QStringLiteral("ddd, dd MMM yyyy HH:mm:ss 'GMT'"))
                .toLatin1();
            return makeResponse("503 Service Unavailable", "Retry-After: " + date + "\r\n", {});
        }
        return makeResponse("429 Too Many Requests", "Retry-After: 7\r\n", {});
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/retry"));
    request.timeoutMs = 2000;
    response = client.fetch(request);
    CHECK(response.status == 429 && response.retryAfterSeconds == 7);
    request.url = toWString(base + QStringLiteral("/retry-date"));
    response = client.fetch(request);
    CHECK(response.status == 503 && response.retryAfterSeconds >= 25 &&
          response.retryAfterSeconds <= 35);

    // Body cap aborts oversized responses; exact limit succeeds.
    handler = [&](const QByteArray& raw) {
        const QByteArray body = raw.startsWith("GET /exact ") ? QByteArray(10, 'x')
                                                             : QByteArray(100, 'x');
        return makeResponse("200 OK", "Content-Type: application/octet-stream\r\n", body);
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/exact"));
    request.timeoutMs = 2000;
    request.maxBytes = 10;
    response = client.fetch(request);
    CHECK(response.ok() && response.body == std::string(10, 'x'));
    request.url = toWString(base + QStringLiteral("/large"));
    response = client.fetch(request);
    CHECK(!response.error.empty() && response.body.size() <= 10);

    // POST body and headers reach the server.
    handler = [&](const QByteArray&) {
        return makeResponse("200 OK", "Content-Type: application/json\r\n", "posted");
    };
    request = {};
    request.url = toWString(base + QStringLiteral("/graphql"));
    request.method = L"POST";
    request.body = R"({"query":"x"})";
    request.headers.push_back({L"Content-Type", L"application/json"});
    request.headers.push_back({L"Digitraffic-User", L"ZIPFX/NORAD-at-home"});
    request.timeoutMs = 2000;
    response = client.fetch(request);
    CHECK(response.ok() && response.body == "posted");
    CHECK(lastRequest.startsWith("POST /graphql HTTP/1.1\r\n"));
    CHECK(lastRequest.contains("Digitraffic-User: ZIPFX/NORAD-at-home\r\n"));
    CHECK(postBody == QByteArray(R"({"query":"x"})"));

    // Timeout aborts a stalled response quickly.
    handler = [&](const QByteArray&) { return QByteArray(); };
    request = {};
    request.url = toWString(base + QStringLiteral("/slow"));
    request.timeoutMs = 250;
    QElapsedTimer elapsed;
    elapsed.start();
    response = client.fetch(request);
    CHECK(elapsed.elapsed() < 3000);
    CHECK(!response.error.empty() && response.status == 0);

    // Invalid URLs fail before touching the network.
    request = {};
    request.url = L"ftp://example.com/file";
    response = client.fetch(request);
    CHECK(!response.error.empty());

    server.close();
    std::error_code ec;
    (void)ec;
    return true;
}

class FakeWeatherClient final : public HttpClient {
public:
    int calls = 0;
    std::vector<HttpRequest> requests;
    HttpResponse fetch(const HttpRequest& request) override {
        ++calls;
        requests.push_back(request);
        HttpResponse response;
        response.status = 200;
        response.body = R"({"current":{"temperature_2m":18.5,"weather_code":2},
            "daily":{"time":["2026-12-28"],"temperature_2m_min":[9.2],
            "temperature_2m_max":[19.1],"precipitation_probability_max":[10],
            "weather_code":[2]}})";
        return response;
    }
};

bool testShellWeatherFetchAndCache() {
    const auto root = tempRoot("weather");
    const auto profile = root / "weather-profile.json";
    Config seed;
    // This exercises the HUD weather path, so keep the map window closed.
    seed.windowed = false;
    // Keep the fake client isolated to the weather request; the other feeds
    // share the process-wide HttpClient and are exercised by live tests.
    seed.setAllReadings(false);
    seed.setReading(Weather, true);
    seed.setReading(Weekly, true);
    seed.fahrenheit = false;
    seed.place = Place{L"Tokyo", 35.6895, 139.6917, L", JP"};
    CHECK(seed.wantsWeather());
    CHECK(saveConfig(profile.wstring(), seed));

    {
        FakeWeatherClient fake;
        setHttpClient(&fake);
        ShellController controller;
        CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
        controller.start(false, false, false, false, false);
        const bool updated = waitFor([&] {
            controller.updateModel(false, false);
            return controller.model().sample[Weather].digits == L"19";
        }, 3000);
        CHECK(updated);
        CHECK(controller.model().sample[Weather].unit == L"°C");
        CHECK(controller.model().sample.week.size() == 1);
        CHECK(fake.calls == 1);
        if (!fake.requests.empty()) {
            CHECK(fake.requests[0].url.rfind(
                      L"https://api.open-meteo.com/v1/forecast?latitude=35.6895&longitude=139.6917", 0) == 0);
            CHECK(fake.requests[0].maxBytes == 262144);
        }
        CHECK(std::filesystem::exists(root / "weather-profile.weather.json"));
        controller.shutdown();
        setHttpClient(nullptr);
    }
    {
        // A second run restores the cached forecast without issuing a request.
        FakeWeatherClient fake;
        setHttpClient(&fake);
        ShellController controller;
        CHECK(controller.initialize(QString::fromStdWString(profile.wstring()), true));
        controller.updateModel(false, false);
        CHECK(controller.model().sample[Weather].digits == L"19");
        CHECK(fake.calls == 0);
        controller.shutdown();
        setHttpClient(nullptr);
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return true;
}

} // namespace

int main() {
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    int argc = 0;
    char** argv = nullptr;
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);

    struct Case { const char* name; bool (*run)(); };
    const Case cases[] = {
        {"overlay_placement_and_config", testOverlayPlacementAndConfigRoundTrip},
        {"map_canvas_persistent_render_and_config", testMapCanvasPersistentRenderAndConfig},
        {"parent_directories_on_save", testParentDirectoriesCreatedOnSave},
        {"single_instance_ipc_and_quit", testSingleInstanceIpcAndQuit},
        {"qt_paths_and_xdg_locations", testQtPathsAndXdgLocations},
        {"qt_http_client_transport", testQtHttpClientTransport},
        {"shell_weather_fetch_and_cache", testShellWeatherFetchAndCache},
    };
    int passed = 0;
    for (const auto& item : cases) {
        const bool ok = item.run();
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << item.name << std::endl;
        if (!ok) return 1;
        ++passed;
    }
    std::cout << passed << "/" << int(std::size(cases)) << " Qt shell tests passed." << std::endl;
    return 0;
}
