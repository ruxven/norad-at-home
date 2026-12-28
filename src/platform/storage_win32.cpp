#include "../instruments.hpp"
#include "../json_util.hpp"
#include <filesystem>
#include <shlobj.h>

namespace hud {
using Json = json::Json;

wstring settingsPath(bool fallback) {
    if (fallback) {
        wchar_t folder[MAX_PATH]{};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, folder))) return {};
        return wstring(folder) + L"\\norad-at-home.json";
    }
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, 32768);
    const wstring path(exe);
    return path.substr(0, path.find_last_of(L"\\/") + 1) + L"norad-at-home.json";
}

namespace json {
// A reader may briefly hold the previous settings file open after a save.
// Retry only sharing conflicts and keep the last good file on disk.
static bool retryFileAccess(DWORD error, unsigned attempt) {
    if (attempt >= 4 || (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION &&
                         error != ERROR_ACCESS_DENIED)) return false;
    Sleep(5u << attempt);
    return true;
}
bool loadObject(const wstring& path, Json& obj) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    for (unsigned i = 0; !f && retryFileAccess(GetLastError(), i); ++i)
        f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    // Allow settings saved by v1.5.0 with ten fully populated mode selections.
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
    auto tmp = path + format(L".%lu.tmp", GetCurrentProcessId());
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(f, encoded.data(), DWORD(encoded.size()), &written, nullptr) && written == encoded.size();
    CloseHandle(f);
    for (unsigned i = 0; ok; ++i) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        if (!retryFileAccess(GetLastError(), i)) break;
    }
    DeleteFileW(tmp.c_str());
    return false;
}
} // namespace json
} // namespace hud
