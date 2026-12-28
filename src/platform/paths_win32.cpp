#ifdef _WIN32
#include "platform.hpp"

#include <shlobj.h>

namespace hud {
namespace {
std::wstring localAppData() {
    wchar_t folder[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, folder))) return {};
    return folder;
}

class Win32Paths final : public Paths {
public:
    std::wstring configDir() const override {
        // Legacy norad-at-home stores norad-at-home.json directly in
        // %LOCALAPPDATA%, so the default Windows provider preserves that.
        return localAppData();
    }
    std::wstring dataDir() const override {
        auto base = localAppData();
        return base.empty() ? base : base + L"\\norad-at-home";
    }
    std::wstring cacheDir() const override {
        auto base = localAppData();
        return base.empty() ? base : base + L"\\norad-at-home\\cache";
    }
};
} // namespace

void setPaths(const Paths* provider) {
    detail::g_paths.store(provider, std::memory_order_release);
}

const Paths* paths() {
    if (const Paths* provider = detail::g_paths.load(std::memory_order_acquire)) return provider;
    static const Win32Paths fallback;
    return &fallback;
}

std::wstring legacySettingsPath() {
    // Legacy norad-at-home stored its profile directly in %LOCALAPPDATA%.
    // With the Qt QStandardPaths provider the new profile lives in the app's
    // config directory, so this lets restorePreferences migrate the old file.
    auto base = localAppData();
    return base.empty() ? base : base + L"\\norad-at-home.json";
}

} // namespace hud
#endif
