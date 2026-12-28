#include "qt_paths.hpp"
#include "qt_util.hpp"

#include <QCoreApplication>
#include <QStandardPaths>

namespace hud::qt {
namespace {
std::wstring standardPath(QStandardPaths::StandardLocation location) {
    if (QCoreApplication::instance()) {
        const QString path = QStandardPaths::writableLocation(location);
        if (!path.isEmpty()) return toWString(path);
    }
    return {};
}
} // namespace

std::wstring QtPaths::configDir() const {
    return standardPath(QStandardPaths::AppConfigLocation);
}

std::wstring QtPaths::dataDir() const {
    return standardPath(QStandardPaths::AppDataLocation);
}

std::wstring QtPaths::cacheDir() const {
    return standardPath(QStandardPaths::CacheLocation);
}

} // namespace hud::qt
