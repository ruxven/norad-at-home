#include "../instruments.hpp"
#include <shellscalingapi.h>

namespace hud {

static BOOL CALLBACK monitorCallback(HMONITOR m, HDC, LPRECT, LPARAM ptr) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    UINT x = 96, y = 96;
    if (GetMonitorInfoW(m, &info)) {
        GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &x, &y);
        reinterpret_cast<vector<Screen>*>(ptr)->push_back({info.szDevice, info.rcWork, x, (info.dwFlags & MONITORINFOF_PRIMARY) != 0});
    }
    return TRUE;
}

vector<Screen> screens() {
    vector<Screen> list;
    EnumDisplayMonitors(nullptr, nullptr, monitorCallback, reinterpret_cast<LPARAM>(&list));
    std::stable_partition(list.begin(), list.end(), [](auto& m) { return m.primary; });
    return list;
}

} // namespace hud
