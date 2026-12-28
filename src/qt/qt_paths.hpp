#pragma once

#include "platform/platform.hpp"

namespace hud::qt {

// QStandardPaths-backed provider installed by the Qt shell before any config
// or cache path is resolved. On Linux AppConfigLocation matches the legacy
// $XDG_CONFIG_HOME/norad-at-home path; on Windows the old %LOCALAPPDATA%
// profile is migrated separately via legacySettingsPath().
class QtPaths final : public Paths {
public:
    std::wstring configDir() const override;
    std::wstring dataDir() const override;
    std::wstring cacheDir() const override;
};

} // namespace hud::qt
