#ifndef _WIN32
#include "platform.hpp"
#include "strings.hpp"

#include <cstdlib>
#include <string>

namespace hud {
namespace {
constexpr const char* appDir = "norad-at-home";

std::string xdgDir(const char* env, const char* homeSuffix) {
    const char* value = std::getenv(env);
    std::string base = (value && *value) ? value : "";
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        if (!home || !*home) return {};
        base = std::string(home) + homeSuffix;
    }
    // XDG says relative paths must be ignored. Fall back to $HOME instead.
    if (base.front() != '/') {
        const char* home = std::getenv("HOME");
        if (!home || !*home) return {};
        base = std::string(home) + homeSuffix;
    }
    return base + "/" + appDir;
}

class PosixPaths final : public Paths {
public:
    std::wstring configDir() const override {
        return wideFromUtf8(xdgDir("XDG_CONFIG_HOME", "/.config"));
    }
    std::wstring dataDir() const override {
        return wideFromUtf8(xdgDir("XDG_DATA_HOME", "/.local/share"));
    }
    std::wstring cacheDir() const override {
        return wideFromUtf8(xdgDir("XDG_CACHE_HOME", "/.cache"));
    }
};
} // namespace

void setPaths(const Paths* provider) {
    detail::g_paths.store(provider, std::memory_order_release);
}

const Paths* paths() {
    if (const Paths* provider = detail::g_paths.load(std::memory_order_acquire)) return provider;
    static const PosixPaths fallback;
    return &fallback;
}

std::wstring legacySettingsPath() {
    // Before M4a the Linux local profile already lived beside the XDG config
    // anchor configured in settingsPath. No extra legacy location is needed.
    return {};
}

} // namespace hud
#endif
