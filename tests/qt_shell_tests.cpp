// M2 Qt shell tests. Run under QT_QPA_PLATFORM=offscreen with an isolated
// temporary profile so the user's real config is never touched.
#include "qt/overlay_widget.hpp"
#include "qt/placeholder_windows.hpp"
#include "qt/shell_controller.hpp"
#include "qt/qt_util.hpp"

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
#include <QScreen>
#include <QThread>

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
        {"parent_directories_on_save", testParentDirectoriesCreatedOnSave},
        {"single_instance_ipc_and_quit", testSingleInstanceIpcAndQuit},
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
