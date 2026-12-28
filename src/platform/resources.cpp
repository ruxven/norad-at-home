#include "resources.hpp"
#include "../platform_types.hpp"
#include <filesystem>
#include <fstream>
#include <string>

namespace hud {
namespace {
#ifdef _WIN32
const wchar_t* pathFor(unsigned id) {
    switch (id) {
    case 3: return L"world";
    case 4: return L"catalog";
    case 7: return L"plants";
    case 9: return L"context";
    case 15: return L"borders";
    case 16: return L"transport";
    case 17: return L"marnet";
    case 19: return L"parks";
    case 20: return L"physical";
    case 21: return L"news-places";
    case 22: return L"towns";
    default: return nullptr;
    }
}
#else
const char* relativePath(unsigned id) {
    switch (id) {
    case 3: return "third_party/maps/world.bin";
    case 4: return "third_party/stations/catalog.bin";
    case 7: return "third_party/energy/plants.bin";
    case 9: return "third_party/maps/context.bin";
    case 15: return "third_party/maps/borders.bin";
    case 16: return "third_party/maps/transport.bin";
    case 17: return "third_party/maps/marnet.bin";
    case 19: return "third_party/maps/parks.bin";
    case 20: return "third_party/maps/physical.bin";
    case 21: return "third_party/maps/news-places.bin";
    case 22: return "third_party/maps/towns.bin";
    default: return nullptr;
    }
}
#endif
} // namespace

std::string resourceData(unsigned id) {
#ifdef _WIN32
    if (!pathFor(id)) return {};
    auto module = GetModuleHandleW(nullptr);
    auto res = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return {};
    auto bytes = static_cast<const char*>(LockResource(LoadResource(module, res)));
    auto size = SizeofResource(module, res);
    return bytes && size ? std::string(bytes, size) : std::string{};
#else
    const char* relative = relativePath(id);
    if (!relative) return {};
    std::filesystem::path path;
#ifdef NORAD_RESOURCE_ROOT
    path = std::filesystem::path(NORAD_RESOURCE_ROOT) / relative;
    if (!std::filesystem::exists(path)) {
        std::error_code ec;
        auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (!ec) path = exe.parent_path() / relative;
    }
#else
    path = relative;
#endif
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    auto size = in.tellg();
    if (size < 0) return {};
    in.seekg(0);
    std::string out(static_cast<size_t>(size), '\0');
    if (size > 0) in.read(out.data(), static_cast<std::streamsize>(size));
    return out;
#endif
}

bool resourceAvailable(unsigned id) {
    return !resourceData(id).empty();
}
} // namespace hud
