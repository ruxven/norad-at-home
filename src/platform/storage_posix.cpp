#ifndef _WIN32
#include "../instruments.hpp"
#include "../json_util.hpp"
#include <cstdlib>
#include <filesystem>
#include <unistd.h>

namespace hud {
using Json = json::Json;

wstring settingsPath(bool fallback) {
    if (fallback) {
        const char* xdg = std::getenv("XDG_CONFIG_HOME");
        string base = (xdg && *xdg) ? xdg : "";
        if (base.empty()) {
            const char* home = std::getenv("HOME");
            if (home && *home) base = string(home) + "/.config";
        }
        if (base.empty()) return {};
        return wideFromUtf8(base + "/norad-at-home/norad-at-home.json");
    }
    char exe[32768]{};
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    wstring path = n > 0 ? wideFromUtf8(string(exe, size_t(n))) : wstring();
    auto slash = path.find_last_of(L'/');
    return (slash == wstring::npos ? wstring() : path.substr(0, slash + 1)) + L"norad-at-home.json";
}

namespace json {
bool loadObject(const wstring& path, Json& obj) {
    if (path.empty()) return false;
    const string narrow = utf8(path);
    FILE* f = fopen(narrow.c_str(), "rb");
    if (!f) return false;
    string bytes(65536, '\0');
    size_t n = fread(bytes.data(), 1, bytes.size(), f);
    fclose(f);
    if (!n || n == bytes.size()) return false;
    bytes.resize(n);
    return picojson::parse(obj, bytes).empty() && obj.is<picojson::object>();
}
bool saveObject(const wstring& path, const picojson::object& obj) {
    if (path.empty()) return false;
    auto encoded = Json(obj).serialize(true);
    auto tmp = path + format(L".%lu.tmp", static_cast<unsigned long>(processSeed()));
    const string narrowTmp = utf8(tmp), narrowPath = utf8(path);
    std::error_code ec;
    const auto parent = std::filesystem::path(narrowPath).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    FILE* f = fopen(narrowTmp.c_str(), "wb");
    if (!f) return false;
    size_t written = fwrite(encoded.data(), 1, encoded.size(), f);
    bool ok = (fclose(f) == 0) && written == encoded.size();
    if (ok && rename(narrowTmp.c_str(), narrowPath.c_str()) == 0) return true;
    remove(narrowTmp.c_str());
    return false;
}
} // namespace json
} // namespace hud
#endif
