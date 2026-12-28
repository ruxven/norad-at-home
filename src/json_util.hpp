#pragma once
#include "instruments.hpp"
#include "platform/strings.hpp"
#include <picojson.h>

// Internal JSON/file helpers shared by config, skins and feed parsers.
// Kept in hud::json so legacy translation units with their own static
// wide/str/num/utf8 helpers can include this header without collisions.
namespace hud::json {
using Json = picojson::value;

inline wstring wide(const string& s) {
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    wstring buf(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), buf.data(), n);
    return buf;
#else
    return wideFromUtf8(s);
#endif
}

inline string utf8(const wstring& s) {
#ifdef _WIN32
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    string buf(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), buf.data(), n, nullptr, nullptr);
    return buf;
#else
    return utf8FromWide(s);
#endif
}

inline double num(const Json& obj, const char* key, double fallback) {
    const auto& v = obj.get(key);
    return v.is<double>() && std::isfinite(v.get<double>()) ? v.get<double>() : fallback;
}

inline wstring str(const Json& obj, const char* key) {
    const auto& v = obj.get(key);
    return v.is<string>() ? wide(v.get<string>()).substr(0, 120) : wstring();
}

inline Place location(const Json& obj) {
    return {str(obj, "name"), num(obj, "latitude", 999), num(obj, "longitude", 999), str(obj, "region")};
}

bool loadObject(const wstring& path, picojson::value& obj);
bool saveObject(const wstring& path, const picojson::object& obj);

} // namespace hud::json
