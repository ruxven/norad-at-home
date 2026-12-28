#pragma once
#include <filesystem>
#include <string>
namespace hud {
inline bool fileExists(const std::wstring& path) {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path(path), ec);
}
inline std::wstring parentPath(const std::wstring& path) {
    auto slash = path.find_last_of(L"/\\");
    return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash + 1);
}
}
