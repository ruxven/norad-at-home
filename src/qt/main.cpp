#include "shell_controller.hpp"
#include "qt_http_client.hpp"
#include "qt_paths.hpp"
#include "platform/platform.hpp"
#include "platform/time.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>

namespace {

QString runtimeDirectory() {
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!runtime.isEmpty()) {
        QDir().mkpath(runtime);
        return runtime;
    }
    return QDir::tempPath();
}

QByteArray instanceKey() {
    QString exe = QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
    if (exe.isEmpty()) exe = QCoreApplication::applicationFilePath();
    const QString seed = exe + QLatin1Char('\n') + QDir::homePath();
    return QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha1).toHex().left(12);
}

QString lockFilePath() {
    return runtimeDirectory() + QStringLiteral("/norad-at-home-") +
           QString::fromLatin1(instanceKey()) + QStringLiteral(".lock");
}

QString serverName() {
    // Short name: Unix domain sockets have a small path limit and Qt places
    // relative QLocalServer names under QDir::tempPath().
    return QStringLiteral("norad-at-home-") + QString::fromLatin1(instanceKey());
}

enum class NotifyResult { NoInstance, Sent, Timeout };

NotifyResult notifyInstance(const QString& command, bool waitExit) {
    QLocalSocket socket;
    socket.connectToServer(serverName());
    if (!socket.waitForConnected(1000)) return NotifyResult::NoInstance;
    if (command.isEmpty()) {
        socket.disconnectFromServer();
        return NotifyResult::Sent;
    }
    const QByteArray line = command.toUtf8() + '\n';
    socket.write(line);
    if (!socket.waitForBytesWritten(2000)) return NotifyResult::Timeout;
    if (waitExit) {
        return socket.waitForDisconnected(60000) ? NotifyResult::Sent : NotifyResult::Timeout;
    }
    // Wait for the "ok" acknowledgement so the action has run before a
    // second launcher process exits (useful for scripts and tests).
    QElapsedTimer timer;
    timer.start();
    while (socket.state() == QLocalSocket::ConnectedState && !socket.canReadLine() &&
           timer.elapsed() < 2000) {
        const int wait = int(std::max<qint64>(1, std::min<qint64>(200, 2000 - timer.elapsed())));
        socket.waitForReadyRead(wait);
    }
    socket.readAll();
    return NotifyResult::Sent;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("norad-at-home"));
    QApplication::setApplicationDisplayName(QStringLiteral("NORAD@home"));
    QApplication::setApplicationVersion(QStringLiteral("1.30.0"));
    QApplication::setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("NORAD@home Qt desktop HUD shell"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption quitOption(QStringList{QStringLiteral("quit")},
                                        QStringLiteral("Ask the running instance to quit."));
    const QCommandLineOption settingsOption(QStringList{QStringLiteral("settings")},
                                            QStringLiteral("Open the Settings window."));
    const QCommandLineOption mapOption(QStringList{QStringLiteral("map")},
                                       QStringLiteral("Open the map window."));
    const QCommandLineOption startupOption(QStringList{QStringLiteral("startup")},
                                           QStringLiteral("Startup launch (no second-instance UI action)."));
    const QCommandLineOption marineOption(QStringList{QStringLiteral("marine")},
                                          QStringLiteral("Start on the Marine reading."));
    const QCommandLineOption satellitesOption(QStringList{QStringLiteral("satellites")},
                                              QStringLiteral("Start on the Satellite reading."));
    const QCommandLineOption configOption(QStringList{QStringLiteral("config")},
                                          QStringLiteral("Use an explicit profile JSON path."),
                                          QStringLiteral("path"));
    parser.addOptions({quitOption, settingsOption, mapOption, startupOption, marineOption,
                       satellitesOption, configOption});
    parser.process(app);

    const bool quitFlag = parser.isSet(quitOption);
    const bool settingsFlag = parser.isSet(settingsOption);
    const bool mapFlag = parser.isSet(mapOption);
    const bool startupFlag = parser.isSet(startupOption);
    const bool marineFlag = parser.isSet(marineOption);
    const bool satellitesFlag = parser.isSet(satellitesOption);
    const bool explicitConfig = parser.isSet(configOption);
    const QString configPath = parser.value(configOption);

    if (quitFlag) {
        const NotifyResult result = notifyInstance(QStringLiteral("quit"), true);
        return result == NotifyResult::Timeout ? 1 : 0;
    }

    QLockFile lock(lockFilePath());
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(0)) {
        const QString command = hud::qt::ShellController::commandForLaunch(mapFlag, settingsFlag, startupFlag);
        if (!command.isEmpty()) notifyInstance(command, false);
        return 0;
    }

    QLocalServer server;
    QLocalServer::removeServer(serverName());
    if (!server.listen(serverName())) {
        qWarning().noquote() << "NORAD@home: could not start single-instance IPC server:" << server.errorString();
    }

    // Install the QStandardPaths path provider and the QNetworkAccessManager
    // transport before any config or feed work resolves paths or fetches.
    static hud::qt::QtPaths qtPaths;
    static hud::qt::QtHttpClient qtHttp;
    hud::setPaths(&qtPaths);
    hud::setHttpClient(&qtHttp);

    int code = 0;
    {
        hud::qt::ShellController controller;
        controller.initialize(configPath, explicitConfig);

        QObject::connect(&server, &QLocalServer::newConnection, &controller, [&server, &controller] {
            while (QLocalSocket* connection = server.nextPendingConnection()) {
                connection->setProperty("noradBuffer", QByteArray());
                auto drain = [&controller, connection] {
                    QByteArray buffer = connection->property("noradBuffer").toByteArray();
                    buffer += connection->readAll();
                    for (;;) {
                        const int newline = buffer.indexOf('\n');
                        if (newline < 0) break;
                        const QByteArray line = buffer.left(newline).trimmed();
                        buffer.remove(0, newline + 1);
                        if (line.isEmpty()) continue;
                        const QString command = QString::fromUtf8(line);
                        if (command == QLatin1String("quit")) {
                            connection->write("ok\n");
                            connection->flush();
                            QTimer::singleShot(0, &controller, [&controller] { controller.quit(); });
                        } else {
                            controller.handleCommand(command);
                            connection->write("ok\n");
                            connection->flush();
                        }
                    }
                    connection->setProperty("noradBuffer", buffer);
                };
                QObject::connect(connection, &QLocalSocket::readyRead, connection, drain);
                // Windows named pipes can deliver the request before readyRead is
                // connected; drain anything already buffered so second-instance
                // commands are never dropped.
                if (connection->bytesAvailable() > 0) drain();
                QObject::connect(connection, &QLocalSocket::disconnected, connection, &QObject::deleteLater);
            }
        });
        QObject::connect(&app, &QCoreApplication::aboutToQuit, &controller, [&controller] {
            controller.shutdown();
        });

        controller.start(mapFlag, settingsFlag, startupFlag, marineFlag, satellitesFlag);
        code = app.exec();
        controller.shutdown();
    }
    // Deleting the shell widgets unregisters any active style animations.
    // Qt defers stopping its animation driver through queued metacalls; drain
    // those before QApplication/thread-static teardown removes Qt's globals.
    for (int i = 0; i < 4; ++i) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    server.close();
    return code;
}
