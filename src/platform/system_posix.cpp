// Linux system, media and local telemetry providers.
//
// Everything here is best-effort and reads standard /proc, /sys and
// /proc/net interfaces (or optional user-session tools such as busctl/pactl).
// Unsupported readings are published as explicit "N/A" rather than zero.
#include "hud.hpp"
#include "instruments.hpp"
#include "platform/platform.hpp"
#include "platform/strings.hpp"
#include "platform/text.hpp"
#include "platform/time.hpp"

#include <picojson.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <net/if.h>
#include <netdb.h>
#include <optional>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <thread>
#include <unistd.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <mntent.h>

namespace hud {

bool PublicAddress::select(const AdapterInfo& adapter, Tick now) {
    if (id == adapter.id && local == adapter.localIp) return false;
    id = adapter.id;
    local = adapter.localIp;
    address.clear();
    due = now;
    return true;
}

void PublicAddress::accept(wstring value, Tick now) {
    address = std::move(value);
    due = now + (address.empty() ? 5 : 30) * 60000;
}

namespace {

using namespace std::chrono;

bool readFirstLine(const std::string& path, std::string& out) {
    std::ifstream in(path);
    if (!in) return false;
    if (!std::getline(in, out)) return false;
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n')) out.pop_back();
    return true;
}

bool readLongFile(const std::string& path, long long& out) {
    std::string text;
    if (!readFirstLine(path, text)) return false;
    char* end = nullptr;
    errno = 0;
    long long value = std::strtoll(text.c_str(), &end, 10);
    if (errno || end == text.c_str()) return false;
    while (*end == ' ' || *end == '\t') ++end;
    if (*end) return false;
    out = value;
    return true;
}

std::string runCommand(const std::string& command, size_t cap = 131072, int timeoutMs = 1200) {
    // Commands are built from validated bus names/constant diagnostics only.
    // Use timeout(1) so a stuck user session service can never hold a worker.
    std::string wrapped = "timeout " + std::to_string(std::max(1, timeoutMs / 1000 + (timeoutMs % 1000 ? 1 : 0))) +
                          "s " + command + " 2>/dev/null";
    FILE* pipe = popen(wrapped.c_str(), "r");
    if (!pipe) return {};
    std::string out;
    char buffer[4096];
    while (out.size() < cap) {
        size_t n = std::fread(buffer, 1, sizeof(buffer), pipe);
        if (!n) break;
        out.append(buffer, n);
    }
    pclose(pipe);
    if (out.size() > cap) out.resize(cap);
    return out;
}

std::wstring trimWide(std::wstring value) {
    auto isSpace = [](wchar_t ch) { return isSpaceW(ch); };
    auto first = std::find_if_not(value.begin(), value.end(), isSpace);
    auto last = std::find_if_not(value.rbegin(), value.rend(), isSpace).base();
    if (first >= last) return {};
    return std::wstring(first, last);
}

void setNa(Reading& r, const wchar_t* title, const wchar_t* key, const wchar_t* detail = L"",
           const wchar_t* note = L"N/A") {
    r.title = title;
    r.shortName = key;
    r.digits = L"N/A";
    r.unit.clear();
    r.detail = detail;
    r.note = note;
    r.sideTitle = title;
    r.sideValue = r.digits;
    r.sideUnit.clear();
    r.percent = false;
    r.value = 0;
}

Instrument naInstrument(const wchar_t* caption, const wchar_t* legend = L"N/A") {
    Instrument v;
    v.headline = L"N/A";
    v.caption = caption;
    v.legend = legend;
    return v;
}

void setPercent(Reading& r, double value, const wchar_t* name, const wchar_t* key,
                const std::wstring& detail, const std::wstring& note) {
    r.title = name;
    r.shortName = key;
    r.unit = L"%";
    r.percent = true;
    r.value = std::clamp(value, 0.0, 100.0);
    r.digits = format(L"%.0f", r.value);
    r.detail = detail;
    r.note = note;
    r.sideTitle = name;
    r.sideValue = r.digits;
    r.sideUnit = L"%";
}

std::wstring decimalValue(double x) {
    return x >= 99.95 ? format(L"%.0f", x) : format(L"%.1f", x);
}

bool validTemperature(double value) { return std::isfinite(value) && value > 0 && value < 160; }

struct CpuTimes {
    unsigned long long busy = 0, idle = 0;
    bool valid = false;
};

CpuTimes readCpuTimes() {
    CpuTimes result;
    std::ifstream in("/proc/stat");
    std::string line;
    if (!std::getline(in, line) || line.rfind("cpu ", 0) != 0) return result;
    unsigned long long v[8]{};
    int n = std::sscanf(line.c_str() + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                        &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    if (n < 4) return result;
    unsigned long long total = 0;
    for (int i = 0; i < 8; ++i) total += v[i];
    unsigned long long idle = v[3] + v[4];
    result.idle = idle;
    result.busy = total > idle ? total - idle : 0;
    result.valid = true;
    return result;
}

struct MemInfo {
    bool valid = false;
    double totalGiB = 0, usedGiB = 0, percent = 0;
};

MemInfo readMemInfo() {
    MemInfo result;
    std::ifstream in("/proc/meminfo");
    std::string line;
    double total = 0, available = 0, freeMem = 0, buffers = 0, cached = 0;
    while (std::getline(in, line)) {
        char key[64]{};
        double value = 0;
        if (std::sscanf(line.c_str(), "%63[^:]: %lf", key, &value) != 2) continue;
        if (!std::strcmp(key, "MemTotal")) total = value;
        else if (!std::strcmp(key, "MemAvailable")) available = value;
        else if (!std::strcmp(key, "MemFree")) freeMem = value;
        else if (!std::strcmp(key, "Buffers")) buffers = value;
        else if (!std::strcmp(key, "Cached")) cached = value;
    }
    if (!(total > 0)) return result;
    if (!(available >= 0) || available == 0) available = freeMem + buffers + cached;
    available = std::clamp(available, 0.0, total);
    constexpr double GiB = 1024.0 * 1024.0;
    result.valid = true;
    result.totalGiB = total / GiB;
    // total and available are both in KiB.
    result.usedGiB = (total - available) / (1024.0 * 1024.0);
    result.percent = 100.0 * (total - available) / total;
    return result;
}

struct NetCounters {
    unsigned long long rx = 0, tx = 0;
    bool valid = false;
};

NetCounters readNetCounters() {
    NetCounters result;
    std::ifstream in("/proc/net/dev");
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) {
        if (++rows <= 2) continue;
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        auto name = trimWide(wideFromUtf8(line.substr(0, colon)));
        if (name == L"lo") continue;
        std::istringstream values(line.substr(colon + 1));
        unsigned long long rx = 0, a = 0, b = 0, c = 0, d = 0, e = 0, f = 0, g = 0, tx = 0;
        if (!(values >> rx >> a >> b >> c >> d >> e >> f >> g >> tx)) continue;
        result.rx += rx;
        result.tx += tx;
        result.valid = true;
    }
    return result;
}

double readUptimeSeconds() {
    std::ifstream in("/proc/uptime");
    double value = 0;
    if (in >> value && value >= 0) return value;
    return 0;
}

std::wstring osPrettyName() {
    std::ifstream in("/etc/os-release");
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("PRETTY_NAME=", 0) != 0) continue;
        auto value = line.substr(12);
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        if (!value.empty()) return wideFromUtf8(value);
    }
    return L"Linux";
}

std::wstring cpuModel() {
    std::ifstream in("/proc/cpuinfo");
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("model name", 0) == 0 || line.rfind("Hardware", 0) == 0 ||
            line.rfind("Model", 0) == 0) {
            auto colon = line.find(':');
            if (colon != std::string::npos) {
                auto value = trimWide(wideFromUtf8(line.substr(colon + 1)));
                if (!value.empty()) return value;
            }
        }
    }
    return {};
}

std::wstring gpuModel() {
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/proc/driver/nvidia/gpus", ec)) {
        if (ec) break;
        std::ifstream in(entry.path() / "information");
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("Model:", 0) == 0) {
                auto value = trimWide(wideFromUtf8(line.substr(6)));
                if (!value.empty()) return value;
            }
        }
    }
    // DRM device uevent exposes the driver, not a product name. Report the
    // detected driver as a useful real value rather than inventing a model.
    for (auto& entry : std::filesystem::directory_iterator("/sys/class/drm", ec)) {
        auto name = entry.path().filename().string();
        if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos) continue;
        std::ifstream in(entry.path() / "device/uevent");
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("DRIVER=", 0) == 0 && line.size() > 7)
                return upperCopy(wideFromUtf8(line.substr(7)));
        }
    }
    return {};
}

std::wstring displayMode() {
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/sys/class/drm", ec)) {
        auto name = entry.path().filename().string();
        if (name.find("card") != 0 || name.find('-') == std::string::npos) continue;
        std::ifstream statusIn(entry.path() / "status");
        std::string status;
        std::getline(statusIn, status);
        if (status != "connected") continue;
        std::ifstream modesIn(entry.path() / "modes");
        std::string mode;
        if (std::getline(modesIn, mode) && !mode.empty()) {
            auto x = mode.find('x');
            if (x != std::string::npos) {
                auto w = static_cast<unsigned long>(std::strtoul(mode.c_str(), nullptr, 10));
                auto h = static_cast<unsigned long>(std::strtoul(mode.c_str() + x + 1, nullptr, 10));
                if (w && h) return format(L"%lu × %lu", w, h);
            }
        }
    }
    return L"N/A";
}

std::wstring interfaceSpeed(const std::string& iface) {
    long long mbps = 0;
    if (!readLongFile("/sys/class/net/" + iface + "/speed", mbps) || mbps <= 0) return {};
    if (mbps >= 1000) return format(L"%.3g Gbps", double(mbps) / 1000.0);
    return format(L"%lld Mbps", mbps);
}

std::string defaultRouteInterface() {
    std::ifstream in("/proc/net/route");
    std::string line;
    std::getline(in, line); // header
    std::string best;
    long bestMetric = 0;
    while (std::getline(in, line)) {
        char name[64]{};
        unsigned long destination = 0, gateway = 0, flags = 0, mask = 0;
        unsigned refCount = 0, use = 0;
        long metric = 0;
        if (std::sscanf(line.c_str(), "%63s %lx %lx %lx %u %u %ld %lx",
                        name, &destination, &gateway, &flags, &refCount, &use,
                        &metric, &mask) < 8) continue;
        if (destination != 0 || mask != 0 || !(flags & 1u)) continue;
        if (best.empty() || metric < bestMetric) {
            best = name;
            bestMetric = metric;
        }
    }
    return best;
}

std::wstring localAddressFor(const std::string& iface, bool wantV6) {
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return {};
    std::wstring result;
    for (auto* item = list; item; item = item->ifa_next) {
        if (!item->ifa_addr || !item->ifa_name) continue;
        if (iface != item->ifa_name) continue;
        int family = item->ifa_addr->sa_family;
        if (!wantV6 && family == AF_INET) {
            char buf[INET_ADDRSTRLEN]{};
            auto* addr = reinterpret_cast<sockaddr_in*>(item->ifa_addr);
            if (inet_ntop(AF_INET, &addr->sin_addr, buf, sizeof(buf))) {
                result = wideFromUtf8(buf);
                break;
            }
        } else if (wantV6 && family == AF_INET6) {
            char buf[INET6_ADDRSTRLEN]{};
            auto* addr = reinterpret_cast<sockaddr_in6*>(item->ifa_addr);
            if (IN6_IS_ADDR_LINKLOCAL(&addr->sin6_addr)) continue;
            if (inet_ntop(AF_INET6, &addr->sin6_addr, buf, sizeof(buf))) {
                result = wideFromUtf8(buf);
                break;
            }
        }
    }
    freeifaddrs(list);
    return result;
}

std::vector<Reading> localDrives() {
    std::vector<Reading> drives;
    FILE* mounts = setmntent("/proc/mounts", "r");
    if (!mounts) return drives;
    std::set<std::string> seenDevices;
    std::set<std::string> pseudo = {
        "proc", "sysfs", "tmpfs", "devtmpfs", "devpts", "cgroup", "cgroup2", "pstore",
        "securityfs", "debugfs", "tracefs", "configfs", "fusectl", "mqueue", "hugetlbfs",
        "autofs", "binfmt_misc", "rpc_pipefs", "nsfs", "squashfs", "efivarfs", "ramfs"
    };
    struct mntent entry{};
    char buffer[4096];
    while (getmntent_r(mounts, &entry, buffer, sizeof(buffer))) {
        if (!entry.mnt_fsname || !entry.mnt_dir || !entry.mnt_type) continue;
        std::string device = entry.mnt_fsname, mount = entry.mnt_dir, type = entry.mnt_type;
        if (pseudo.count(type)) continue;
        if (device.rfind("/dev/", 0) != 0 && mount != "/") continue;
        if (!seenDevices.insert(device).second) continue;
        struct statvfs vfs{};
        if (statvfs(mount.c_str(), &vfs) != 0 || vfs.f_blocks == 0) continue;
        const unsigned long long total = static_cast<unsigned long long>(vfs.f_blocks) * vfs.f_frsize;
        const unsigned long long freeBytes = static_cast<unsigned long long>(vfs.f_bavail) * vfs.f_frsize;
        if (!total) continue;
        double totalGiB = double(total) / 1073741824.0;
        double left = double(freeBytes) / 1073741824.0;
        auto unit = left >= 1024 ? L"TiB" : L"GiB";
        auto shown = decimalValue(left >= 1024 ? left / 1024 : left);
        std::wstring label = mount == "/" ? L"/" : wideFromUtf8(mount);
        if (label.size() > 12) label = L"…" + label.substr(label.size() - 11);
        Reading r;
        setPercent(r, 100.0 * (1.0 - double(freeBytes) / double(total)), L"DISK USED", label.c_str(),
                   label + L" FREE", shown + L" " + unit);
        r.capacityGiB = totalGiB;
        r.volumeName = wideFromUtf8(mount);
        r.unnamedDrive = device.rfind("/dev/", 0) != 0;
        r.sideTitle = label + L" " + r.volumeName;
        r.sideValue = shown;
        r.sideUnit = unit;
        drives.push_back(std::move(r));
    }
    endmntent(mounts);
    return drives;
}

std::optional<double> readBatteryPercent(std::wstring& state) {
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/sys/class/power_supply", ec)) {
        auto name = entry.path().filename().string();
        if (name.rfind("BAT", 0) != 0 && name.rfind("bat", 0) != 0) continue;
        long long capacity = -1;
        if (!readLongFile((entry.path() / "capacity").string(), capacity)) continue;
        if (capacity < 0 || capacity > 100) continue;
        std::string status;
        readFirstLine((entry.path() / "status").string(), status);
        if (status == "Charging") state = L"CHARGING";
        else if (status == "Full") state = L"AC";
        else if (status == "Discharging") state = L"BATTERY";
        else state = L"POWER";
        return double(capacity);
    }
    return std::nullopt;
}

bool readProcesses(Instrument& v) {
    struct Row { std::string name; double cpu = -1, mb = 0; };
    std::vector<Row> rows;
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/proc", ec)) {
        auto name = entry.path().filename().string();
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos) continue;
        std::ifstream statIn(entry.path() / "stat");
        std::string stat;
        if (!std::getline(statIn, stat)) continue;
        auto open = stat.find('(');
        auto close = stat.rfind(')');
        if (open == std::string::npos || close == std::string::npos || close <= open) continue;
        auto comm = stat.substr(open + 1, close - open - 1);
        std::istringstream rest(stat.substr(close + 1));
        std::string token;
        unsigned long long utime = 0, stime = 0, rssPages = 0;
        // Fields after comm: state(3) ppid(4) ... utime(14) stime(15) ... rss(24)
        std::vector<std::string> fields;
        while (rest >> token) fields.push_back(token);
        if (fields.size() < 22) continue;
        try {
            utime = std::stoull(fields[11]);
            stime = std::stoull(fields[12]);
            rssPages = std::stoull(fields[21]);
        } catch (...) { continue; }
        const long page = sysconf(_SC_PAGESIZE);
        Row row;
        row.name = comm;
        row.mb = double(rssPages) * double(page > 0 ? page : 4096) / 1048576.0;
        row.cpu = double(utime + stime) / std::max(1.0, double(sysconf(_SC_CLK_TCK))) * 100.0;
        rows.push_back(std::move(row));
    }
    if (rows.empty()) return false;
    for (bool ram : {false, true}) {
        std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
            return ram ? a.mb > b.mb : a.cpu > b.cpu;
        });
        for (size_t i = 0; i < std::min<size_t>(3, rows.size()); ++i) {
            const auto& row = rows[i];
            if (!ram && row.cpu < 0) continue;
            Contact pt;
            pt.name = wideFromUtf8(row.name);
            pt.subtitle = ram ? format(L"%.0f MiB", row.mb) : format(L"%.1f%%", row.cpu);
            if (row.cpu >= 0) pt.fields.push_back({L"CPU", format(L"%.1f", row.cpu), L"%"});
            pt.fields.push_back({L"RAM", format(L"%.0f", row.mb), L"MiB"});
            v.points.push_back(std::move(pt));
        }
    }
    v.kind = Instrument::Table;
    v.caption = L"CPU / RAM";
    return !v.points.empty();
}

bool readVolume(double& percent, bool& muted) {
    auto out = runCommand("pactl get-sink-volume @DEFAULT_SINK@");
    if (!out.empty()) {
        auto pct = out.find('%');
        if (pct != std::string::npos) {
            auto start = pct;
            while (start > 0 && (std::isdigit(static_cast<unsigned char>(out[start - 1])) || out[start - 1] == '.')) --start;
            char* end = nullptr;
            double v = std::strtod(out.c_str() + start, &end);
            if (end != out.c_str() + start && v >= 0 && v <= 150) {
                percent = v;
                auto muteText = runCommand("pactl get-sink-mute @DEFAULT_SINK@");
                muted = muteText.find("yes") != std::string::npos;
                return true;
            }
        }
    }
    auto wp = runCommand("wpctl get-volume @DEFAULT_AUDIO_SINK@");
    if (!wp.empty()) {
        auto pos = wp.find("Volume:");
        if (pos != std::string::npos) {
            char* end = nullptr;
            double v = std::strtod(wp.c_str() + pos + 7, &end);
            if (end != wp.c_str() + pos + 7 && v >= 0 && v <= 1.5) {
                percent = v * 100.0;
                muted = wp.find("MUTED") != std::string::npos;
                return true;
            }
        }
    }
    return false;
}

// ---- MPRIS over busctl (best effort) --------------------------------------
std::string readBusctlString(const std::string& text, size_t& pos) {
    while (pos < text.size() && text[pos] != '"') ++pos;
    if (pos >= text.size()) return {};
    ++pos;
    std::string out;
    while (pos < text.size() && text[pos] != '"') {
        if (text[pos] == '\\' && pos + 1 < text.size()) {
            char c = text[++pos];
            switch (c) {
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            default: out.push_back(c); break;
            }
        } else out.push_back(text[pos]);
        ++pos;
    }
    if (pos < text.size()) ++pos;
    return out;
}

std::string busctlProperty(const std::string& player, const char* property) {
    return runCommand("busctl --user get-property -- " + player +
                      " /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player " + property);
}

std::string metadataField(const std::string& metadata, const char* key, bool listValue) {
    auto keyPos = metadata.find(std::string("\"") + key + "\"");
    if (keyPos == std::string::npos) return {};
    size_t pos = keyPos + std::strlen(key) + 2;
    while (pos < metadata.size() && metadata[pos] == ' ') ++pos;
    if (listValue) {
        if (pos >= metadata.size() || metadata[pos] != 'a') return {};
        while (pos < metadata.size() && metadata[pos] != '"') ++pos;
        return readBusctlString(metadata, pos);
    }
    if (pos >= metadata.size() || metadata[pos] != 's') return {};
    ++pos;
    return readBusctlString(metadata, pos);
}

struct LinuxSystemInfoProvider : SystemInfoProvider {
    CpuTimes cpu;
    NetCounters net;
    std::chrono::steady_clock::time_point netAt{};
    SystemSample sample() override {
        SystemSample out;
        auto currentCpu = readCpuTimes();
        if (currentCpu.valid) {
            if (cpu.valid) {
                const auto db = currentCpu.busy >= cpu.busy ? currentCpu.busy - cpu.busy : 0;
                const auto di = currentCpu.idle >= cpu.idle ? currentCpu.idle - cpu.idle : 0;
                if (db + di > 0) out.cpuPercent = 100.0 * double(db) / double(db + di);
            }
            cpu = currentCpu;
        }
        auto mem = readMemInfo();
        if (mem.valid) out.memoryPercent = mem.percent;

        auto currentNet = readNetCounters();
        const auto now = std::chrono::steady_clock::now();
        if (currentNet.valid) {
            if (net.valid) {
                double elapsed = std::chrono::duration<double>(now - netAt).count();
                if (elapsed > 0.05) {
                    if (currentNet.rx >= net.rx)
                        out.downloadBps = double(currentNet.rx - net.rx) / elapsed;
                    if (currentNet.tx >= net.tx)
                        out.uploadBps = double(currentNet.tx - net.tx) / elapsed;
                }
            }
            net = currentNet;
            netAt = now;
        }
        if (auto up = readUptimeSeconds(); up > 0) out.uptimeSeconds = up;
        return out;
    }
};

struct LinuxMediaProvider : MediaProvider {
    MediaReader reader;
    MediaState state() override {
        Song song = reader.poll(defaultNowMs());
        MediaState out;
        out.available = song.available();
        out.playing = song.available();
        out.title = std::move(song.title);
        out.artist = std::move(song.artist);
        return out;
    }
};

} // namespace

std::unique_ptr<SystemInfoProvider> makeSystemInfoProvider() {
    return std::make_unique<LinuxSystemInfoProvider>();
}

std::unique_ptr<MediaProvider> makeMediaProvider() {
    return std::make_unique<LinuxMediaProvider>();
}

// Keep the actual model number over vendor boilerplate in the narrow column.
wstring compactDeviceName(wstring name) {
    auto eraseAll = [&](const wchar_t* part) {
        const auto n = std::wcslen(part);
        for (size_t i = 0; (i = name.find(part, i)) != wstring::npos;) name.erase(i, n);
    };
    for (auto token : {L"(R)", L"(TM)", L"(tm)", L"®", L"™"}) eraseAll(token);
    for (auto suffix : {L" @ ", L" with Radeon", L" w/ Radeon", L" with Intel", L" Processor",
                        L" Laptop GPU", L" CPU"}) {
        auto pos = name.find(suffix);
        if (pos != wstring::npos && pos > 0) name.resize(pos);
    }
    if (auto core = name.find(L"-Core"); core != wstring::npos) {
        while (core && isDigitW(name[core - 1])) --core;
        if (core && name[core - 1] == L' ') name.resize(core);
    }
    auto gen = name.find(L" Gen Intel ");
    if (gen != wstring::npos) name.erase(0, gen + 5);
    for (auto vendor : {L"Intel Core ", L"AMD Ryzen ", L"NVIDIA GeForce ", L"AMD Radeon "}) {
        if (name.rfind(vendor, 0) == 0) name.erase(0, name.find(L' ') + 1);
    }
    wstring value;
    for (auto ch : name) {
        if (!isSpaceW(ch)) value += ch;
        else if (!value.empty() && value.back() != L' ') value += L' ';
    }
    if (!value.empty() && value.back() == L' ') value.pop_back();
    return value;
}

SystemSummary querySystemSummary(const wstring& monitor) {
    (void)monitor;
    SystemSummary info;
    struct utsname name{};
    if (uname(&name) == 0) {
        std::string machine = name.machine;
        if (machine == "x86_64" || machine == "amd64") info.architecture = L"x64";
        else if (machine == "aarch64" || machine == "arm64") info.architecture = L"ARM64";
        else info.architecture = upperCopy(wideFromUtf8(machine));
    } else info.architecture = L"Linux";
    auto cpu = compactDeviceName(cpuModel());
    auto gpu = compactDeviceName(gpuModel());
    auto res = displayMode();
    info.rows = {
        {L"OS", osPrettyName()},
        {L"RES", res.empty() ? L"N/A" : res},
        {L"CPU", cpu.empty() ? L"N/A" : cpu},
        {L"GPU", gpu.empty() ? L"N/A" : gpu},
        {L"RAM", L"N/A"},
    };
    long threads = sysconf(_SC_NPROCESSORS_ONLN);
    if (threads > 0) info.rows.push_back({L"THR", std::to_wstring(threads)});
    if (uname(&name) == 0 && name.release[0]) info.rows.push_back({L"BLD", wideFromUtf8(name.release)});
    return info;
}

AdapterInfo activeAdapter() {
    AdapterInfo info;
    std::string iface = defaultRouteInterface();
    if (iface.empty()) return info;
    auto local = localAddressFor(iface, false);
    if (local.empty()) local = localAddressFor(iface, true);
    if (local.empty()) return info;
    info.id = static_cast<Tick>(if_nametoindex(iface.c_str()));
    if (!info.id) info.id = static_cast<Tick>(std::hash<std::string>{}(iface));
    info.name = wideFromUtf8(iface);
    info.localIp = local;
    info.speed = interfaceSpeed(iface);
    return info;
}

// ---- Linux Sampler ---------------------------------------------------------
struct Sampler::Impl {
    std::unique_ptr<SystemInfoProvider> provider = makeSystemInfoProvider();
    Tick time = 0;
    Tick diskDue = 0, infoDue = 0, adapterDue = 0;
    std::wstring monitor;
    SystemSummary info;
    AdapterInfo adapter;
    std::vector<Reading> drives;
    std::unique_ptr<MediaReader> player;
    std::unique_ptr<CoolingReader> cooling;
    std::vector<Reading> processRows;
    Reading processReading;
    bool processDue = false;

    void fillNetwork(Sample& s, const SystemSample& providerSample, unsigned mask) {
        if (mask & bit(Rx)) {
            if (providerSample.downloadBps && std::isfinite(*providerSample.downloadBps))
                traffic(s[Rx], *providerSample.downloadBps, true);
            else setNa(s[Rx], L"RECEIVE", L"RX", L"ADAPTER", L"N/A");
        }
        if (mask & bit(Tx)) {
            if (providerSample.uploadBps && std::isfinite(*providerSample.uploadBps))
                traffic(s[Tx], *providerSample.uploadBps, false);
            else setNa(s[Tx], L"SEND", L"TX", L"ADAPTER", L"N/A");
        }
        if ((mask & bit(Rx)) && (mask & bit(Tx)) && !s[Rx].digits.empty() && !s[Tx].digits.empty() &&
            s[Rx].digits != L"N/A" && s[Tx].digits != L"N/A") {
            s[Rx].detail = L"SEND";
            s[Rx].note = s[Tx].digits + L" " + s[Tx].unit;
            s[Tx].detail = L"RECEIVE";
            s[Tx].note = s[Rx].digits + L" " + s[Rx].unit;
        }
    }
};

Sampler::Sampler() : impl(new Impl) {}
Sampler::~Sampler() = default;

Sample Sampler::poll(unsigned mask, const wstring& monitor, bool displayChanged, bool nowPlaying) {
    auto& a = *impl;
    const Tick now = defaultNowMs();
    const Tick elapsed = now - a.time;
    a.time = now;
    Sample s{};

    const SystemSample sys = a.provider ? a.provider->sample() : SystemSample{};

    if (mask & bit(Adapter)) {
        if (now >= a.adapterDue || elapsed > 5000) {
            a.adapter = activeAdapter();
            a.adapterDue = now + 5000;
        }
        s.adapter = a.adapter;
    } else {
        a.adapter = {};
        a.adapterDue = 0;
    }

    if (mask & bit(Cpu)) {
        if (sys.cpuPercent && std::isfinite(*sys.cpuPercent)) {
            setPercent(s[Cpu], *sys.cpuPercent, L"CPU LOAD", L"CPU", L"30s PEAK", L"");
        } else {
            setNa(s[Cpu], L"CPU LOAD", L"CPU", L"PERCENT", L"SAMPLING");
        }
    }

    if (mask & bit(SystemInfo)) {
        if (displayChanged || now >= a.infoDue || elapsed > 5000 || monitor != a.monitor) {
            a.info = querySystemSummary(monitor);
            a.monitor = monitor;
            a.infoDue = now + 60000;
        }
        s.info = a.info;
        if (mask & bit(Uptime)) {
            double up = sys.uptimeSeconds.value_or(0);
            unsigned long long seconds = static_cast<unsigned long long>(std::max(0.0, up));
            s.info.rows.push_back({L"UP", format(L"%02llu:%02llu:%02llu",
                                                 seconds / 3600, seconds / 60 % 60, seconds % 60)});
            auto& r = s[Uptime];
            r.title = r.sideTitle = L"UPTIME";
            r.shortName = L"UP";
            unsigned long long mins = seconds / 60;
            r.digits = mins >= 1440 ? format(L"%llud %lluh", mins / 1440, mins / 60 % 24)
                                    : format(L"%lluh %02llum", mins / 60, mins % 60);
            r.unit.clear();
            r.detail = L"SESSION";
            r.note = seconds ? L"" : L"N/A";
            if (!seconds) setNa(r, L"UPTIME", L"UP", L"SESSION");
        }
    } else {
        a.infoDue = 0;
    }

    if (mask & (bit(Ram) | bit(SystemInfo))) {
        auto mem = readMemInfo();
        if (mem.valid) {
            auto memory = decimalValue(mem.usedGiB) + L" / " + decimalValue(mem.totalGiB) + L" GiB";
            for (auto& row : s.info.rows) if (row.key == L"RAM") row.value = memory;
            if (mask & bit(Ram)) {
                auto& r = s[Ram];
                setPercent(r, mem.percent, L"MEMORY", L"RAM", L"USED", memory);
                r.sideTitle = L"RAM USED";
                r.sideValue = decimalValue(mem.usedGiB);
                r.sideUnit = L"GiB";
                r.capacityGiB = mem.totalGiB;
            }
        } else if (mask & bit(Ram)) {
            setNa(s[Ram], L"MEMORY", L"RAM", L"USED");
        } else {
            for (auto& row : s.info.rows) if (row.key == L"RAM") row.value = L"N/A";
        }
    }

    if (mask & bit(Disk)) {
        if (now >= a.diskDue) {
            a.drives = localDrives();
            a.diskDue = now + 30000;
        }
        s.drives = a.drives;
        if (!s.drives.empty()) s[Disk] = s.drives.front();
        else setNa(s[Disk], L"DISK USED", L"DSK", L"FREE", L"N/A");
    } else {
        a.diskDue = 0;
    }

    if (mask & (bit(Rx) | bit(Tx))) a.fillNetwork(s, sys, mask);

    if (mask & bit(Gpu)) {
        double peak = -1;
        std::error_code ec;
        for (auto& entry : std::filesystem::directory_iterator("/sys/class/drm", ec)) {
            auto name = entry.path().filename().string();
            if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos) continue;
            long long busy = -1;
            if (readLongFile((entry.path() / "device/gpu_busy_percent").string(), busy) &&
                busy >= 0 && busy <= 100) peak = std::max(peak, double(busy));
        }
        if (peak >= 0) setPercent(s[Gpu], peak, L"GPU LOAD", L"GPU", L"ENGINE", L"BUSIEST");
        else setNa(s[Gpu], L"GPU LOAD", L"GPU", L"ENGINE");
    }

    if (mask & bit(Battery)) {
        std::wstring state;
        if (auto level = readBatteryPercent(state); level) {
            auto& r = s[Battery];
            setPercent(r, *level, L"BATTERY", L"BAT", L"POWER", state);
        } else {
            setNa(s[Battery], L"BATTERY", L"BAT", L"POWER", L"N/A");
        }
    }

    if (mask & (bit(Temperatures) | bit(Fans))) {
        if (!a.cooling) a.cooling = std::make_unique<CoolingReader>();
        s.cooling = a.cooling->poll(mask, now);
    } else {
        a.cooling.reset();
    }

    if (nowPlaying) {
        if (!a.player) a.player = std::make_unique<MediaReader>();
        s.song = a.player->poll(now);
    } else {
        a.player.reset();
    }

    if (mask & bit(Audio)) {
        double volume = 0;
        bool muted = false;
        if (readVolume(volume, muted)) {
            auto& r = s[Audio];
            setPercent(r, volume, L"VOLUME", L"VOL", L"OUTPUT", muted ? L"MUTED" : L"ON");
        } else {
            setNa(s[Audio], L"VOLUME", L"VOL", L"OUTPUT", L"N/A");
        }
    }

    if (mask & bit(Processes)) {
        // Count processes and threads directly; this is cheap and always real.
        unsigned count = 0, threads = 0;
        std::error_code ec;
        for (auto& entry : std::filesystem::directory_iterator("/proc", ec)) {
            auto name = entry.path().filename().string();
            if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos) continue;
            std::ifstream status(entry.path() / "status");
            std::string line;
            unsigned pidThreads = 0;
            while (std::getline(status, line)) {
                if (line.rfind("Threads:", 0) == 0) {
                    pidThreads = static_cast<unsigned>(std::strtoul(line.c_str() + 8, nullptr, 10));
                    break;
                }
            }
            ++count;
            threads += pidThreads;
        }
        if (count) {
            auto& r = s[Processes];
            r.title = r.sideTitle = L"PROCESSES";
            r.shortName = L"PROC";
            r.value = count;
            r.digits = r.sideValue = std::to_wstring(count);
            r.detail = L"THREADS";
            r.note = std::to_wstring(threads);
        } else {
            setNa(s[Processes], L"PROCESSES", L"PROC", L"THREADS");
        }
    }

    if (mask & bit(Idle)) {
        auto text = runCommand("xprintidle", 64, 500);
        char* end = nullptr;
        unsigned long long ms = std::strtoull(text.c_str(), &end, 10);
        if (!text.empty() && end != text.c_str()) {
            unsigned long long sec = ms / 1000;
            auto& r = s[Idle];
            r.value = double(sec);
            r.digits = r.sideValue = std::to_wstring(sec < 60 ? sec : sec < 3600 ? sec / 60 : sec / 3600);
            r.unit = r.sideUnit = sec < 60 ? L"s" : sec < 3600 ? L"min" : L"h";
            r.title = r.sideTitle = L"IDLE TIME";
            r.shortName = L"IDLE";
            r.detail = L"SESSION";
            r.note = L"NO INPUT";
        } else {
            setNa(s[Idle], L"IDLE TIME", L"IDLE", L"SESSION", L"N/A");
        }
    }

    (void)mask;
    return s;
}

// ---- Linux cooling ---------------------------------------------------------
struct CoolingReader::Impl {
    Tick due = 0;
    unsigned enabled = 0;
    Cooling snapshot;
};

CoolingReader::CoolingReader() : impl(new Impl) {}
CoolingReader::~CoolingReader() = default;

Cooling CoolingReader::poll(unsigned mask, Tick now) {
    auto& a = *impl;
    mask &= bit(Temperatures) | bit(Fans);
    if (!mask) return {};
    if (now < a.due && a.enabled == mask) return a.snapshot;
    Cooling out;
    a.enabled = mask;
    a.due = now + 5000;

    std::set<std::wstring> seen;
    auto addTemp = [&](const std::wstring& rawLabel, double celsius) {
        if (!validTemperature(celsius)) return;
        auto label = compactDeviceName(trimWide(rawLabel));
        if (label.empty()) label = L"SENSOR";
        if (label.size() > 18) label.resize(18);
        if (!seen.insert(L"T" + label).second) return;
        if (out.temps.size() >= 32) return;
        bool cpu = lowerCopy(label).find(L"cpu") != std::wstring::npos ||
                   lowerCopy(label).find(L"package") != std::wstring::npos ||
                   lowerCopy(label).find(L"core") != std::wstring::npos ||
                   lowerCopy(label).find(L"tctl") != std::wstring::npos ||
                   lowerCopy(label).find(L"tdie") != std::wstring::npos;
        bool gpu = lowerCopy(label).find(L"gpu") != std::wstring::npos ||
                   lowerCopy(label).find(L"amdgpu") != std::wstring::npos;
        int warning = cpu ? Sensor::cpuWarning : gpu ? Sensor::gpuWarning() : Sensor::driveWarning(0, 0, true);
        out.temps.push_back({label, int(std::lround(celsius)), Sensor::Celsius, warning});
    };

    if (mask & bit(Temperatures)) {
        std::error_code ec;
        for (auto& entry : std::filesystem::directory_iterator("/sys/class/thermal", ec)) {
            auto name = entry.path().filename().string();
            if (name.rfind("thermal_zone", 0) != 0) continue;
            long long milli = 0;
            if (!readLongFile((entry.path() / "temp").string(), milli)) continue;
            std::string type;
            readFirstLine((entry.path() / "type").string(), type);
            if (type.empty()) type = name;
            addTemp(wideFromUtf8(type), double(milli) / 1000.0);
        }
        for (auto& entry : std::filesystem::directory_iterator("/sys/class/hwmon", ec)) {
            std::string chip;
            readFirstLine((entry.path() / "name").string(), chip);
            for (auto& file : std::filesystem::directory_iterator(entry.path(), ec)) {
                auto filename = file.path().filename().string();
                if (filename.rfind("temp", 0) != 0 || filename.find("_input") == std::string::npos) continue;
                auto prefix = filename.substr(0, filename.find('_'));
                long long milli = 0;
                if (!readLongFile(file.path().string(), milli)) continue;
                std::string label;
                if (!readFirstLine((entry.path() / (prefix + "_label")).string(), label)) label = chip;
                if (label.empty()) label = chip;
                addTemp(wideFromUtf8(label), double(milli) / 1000.0);
            }
        }
    }

    if (mask & bit(Fans)) {
        std::error_code ec;
        for (auto& entry : std::filesystem::directory_iterator("/sys/class/hwmon", ec)) {
            std::string chip;
            readFirstLine((entry.path() / "name").string(), chip);
            for (auto& file : std::filesystem::directory_iterator(entry.path(), ec)) {
                auto filename = file.path().filename().string();
                if (filename.rfind("fan", 0) != 0 || filename.find("_input") == std::string::npos) continue;
                auto prefix = filename.substr(0, filename.find('_'));
                long long rpm = 0;
                if (!readLongFile(file.path().string(), rpm) || rpm < 0 || rpm > 60000) continue;
                std::string label;
                if (!readFirstLine((entry.path() / (prefix + "_label")).string(), label)) label = chip;
                auto wide = trimWide(wideFromUtf8(label.empty() ? chip : label));
                if (wide.empty()) wide = L"FAN";
                out.fans.push_back({wide + L" FAN", int(rpm), Sensor::RPM});
                if (out.fans.size() >= 32) break;
            }
        }
    }

    // Keep CPU/GPU first when possible, matching the Windows provider.
    std::stable_sort(out.temps.begin(), out.temps.end(), [](const Sensor& a, const Sensor& b) {
        auto rank = [](const Sensor& s) {
            auto lower = lowerCopy(s.label);
            if (lower.find(L"cpu") != std::wstring::npos || lower.find(L"package") != std::wstring::npos) return 0;
            if (lower.find(L"gpu") != std::wstring::npos) return 1;
            return 2;
        };
        return rank(a) < rank(b);
    });

    a.snapshot = std::move(out);
    return a.snapshot;
}

// ---- Linux local telemetry (LocalReader) -----------------------------------
namespace {

std::string localRequest(int port, const wchar_t* path, size_t cap = 131072) {
    HttpClient* client = httpClient();
    if (!client) return {};
    HttpRequest req;
    req.url = L"http://127.0.0.1:" + std::to_wstring(port) + path;
    req.timeoutMs = 600;
    req.maxBytes = cap;
    try {
        auto response = client->fetch(req);
        if (response.ok()) {
            recordReceipt(L"local", path, response.body.size());
            return response.body;
        }
    } catch (...) {}
    return {};
}

void inference(Instrument& v, Tick utc) {
    using J = picojson::value;
    auto get = [](const J& a, const char* key) -> const J& {
        static const J empty;
        return a.is<picojson::object>() ? a.get(key) : empty;
    };
    J ollama, comfy;
    if (picojson::parse(ollama, localRequest(11434, L"/api/ps")).empty()) {
        auto& models = get(ollama, "models");
        if (models.is<picojson::array>() && !models.get<picojson::array>().empty()) {
            auto& model = models.get<picojson::array>().front();
            auto& name = get(model, "name");
            auto& bytes = get(model, "size_vram");
            if (name.is<std::string>()) {
                v.headline = fromBytes(name.get<std::string>());
                v.caption = L"OLLAMA";
            }
            if (bytes.is<double>()) v.add(L"VRAM", format(L"%.1f", bytes.get<double>() / 1073741824.), L"GiB");
        }
    }
    if (picojson::parse(comfy, localRequest(8188, L"/prompt")).empty()) {
        auto& n = get(get(comfy, "exec_info"), "queue_remaining");
        if (n.is<double>()) {
            if (v.headline.empty()) { v.headline = L"ComfyUI"; v.caption = L"QUEUE"; }
            v.add(L"COMFYUI", format(L"%.0f", n.get<double>()));
            if (n.get<double>() > 0) { v.event = L"COMFYUI"; v.alertUntil = utc + 15; }
        }
    }
    std::istringstream metrics(localRequest(8080, L"/metrics"));
    std::string line;
    while (std::getline(metrics, line)) {
        if (line.rfind("llamacpp:predicted_tokens_seconds ", 0) != 0) continue;
        double rate = 0;
        if (std::sscanf(line.c_str(), "llamacpp:predicted_tokens_seconds %lf", &rate) != 1 || !(rate > 0)) continue;
        v.add(L"LLAMA.CPP", format(L"%.1f", rate), L"t/s");
        if (v.headline.empty()) v.headline = L"llama.cpp";
    }
}

bool tcpProbe(const char* ip, int port, int timeoutMs, double& elapsedMs) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) { close(fd); return false; }
    auto start = steady_clock::now();
    int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc != 0 && errno == EINPROGRESS) {
        pollfd p{fd, POLLOUT, 0};
        rc = poll(&p, 1, timeoutMs) > 0 ? 0 : -1;
        if (rc == 0) {
            int err = 0;
            socklen_t len = sizeof(err);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err) rc = -1;
        }
    }
    elapsedMs = duration<double, std::milli>(steady_clock::now() - start).count();
    close(fd);
    return rc == 0;
}

void ping(Instrument& v, std::vector<double>& history) {
    double ms = -1;
    if (!tcpProbe("1.1.1.1", 53, 750, ms)) ms = -1;
    history.push_back(ms);
    if (history.size() > 30) history.erase(history.begin());
    int lost = 0, diffs = 0;
    double jitter = 0, prev = -1;
    v.trace.clear();
    for (auto x : history) {
        if (x < 0) { ++lost; continue; }
        if (prev >= 0) { jitter += std::abs(x - prev); ++diffs; }
        prev = x;
        v.trace.push_back(x);
    }
    v.kind = Instrument::Chart;
    v.headline = ms < 0 ? L"TIMEOUT" : format(L"%.0f", ms);
    v.unit = ms < 0 ? L"" : L"ms";
    v.caption = L"1.1.1.1";
    v.legend = L"TCP";
    if (diffs) v.add(L"JITTER", format(L"%.1f", jitter / diffs), L"ms");
    v.add(L"LOSS", format(L"%.1f", 100. * lost / std::max<size_t>(1, history.size())), L"%");
    v.add(L"PROBES", std::to_wstring(history.size()));
}

void health(Instrument& v) {
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/sys/block", ec)) {
        auto name = entry.path().filename().string();
        if (name.rfind("loop", 0) == 0 || name.rfind("ram", 0) == 0 || name.rfind("zram", 0) == 0) continue;
        long long sectors = 0;
        if (!readLongFile((entry.path() / "size").string(), sectors) || sectors <= 0) continue;
        Contact pt;
        pt.name = L"DISK " + upperCopy(wideFromUtf8(name));
        std::string model;
        readFirstLine((entry.path() / "device/model").string(), model);
        if (model.empty()) readFirstLine((entry.path() / "device/name").string(), model);
        auto trimmed = trimWide(wideFromUtf8(model));
        pt.subtitle = L"AVAILABLE";
        pt.fields.push_back({L"MODEL", trimmed.empty() ? L"N/A" : trimmed, {}});
        if (name.rfind("nvme", 0) == 0) pt.fields.push_back({L"TYPE", L"SSD", {}});
        else if (name.rfind("sd", 0) == 0) pt.fields.push_back({L"TYPE", L"DISK", {}});
        long long rotational = -1;
        if (readLongFile((entry.path() / "queue/rotational").string(), rotational))
            pt.fields.push_back({L"TYPE", rotational ? L"HDD" : L"SSD", {}});
        pt.fields.push_back({L"CAPACITY", format(L"%.0f", double(sectors) * 512.0 / 1073741824.0), L"GiB"});
        v.points.push_back(std::move(pt));
        if (v.points.size() >= 8) break;
    }
    if (!v.points.empty()) {
        v.kind = Instrument::Table;
        v.caption = L"LINUX";
        v.legend = L"DISK";
    }
}

void batteryHealth(Instrument& v) {
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/sys/class/power_supply", ec)) {
        auto name = entry.path().filename().string();
        if (name.rfind("BAT", 0) != 0 && name.rfind("bat", 0) != 0) continue;
        auto readEnergy = [&](const char* base, const char* alt) -> double {
            long long full = 0, design = 0;
            if (!readLongFile((entry.path() / (std::string(base) + "_full")).string(), full))
                readLongFile((entry.path() / (std::string(alt) + "_full")).string(), full);
            if (!readLongFile((entry.path() / (std::string(base) + "_full_design")).string(), design))
                readLongFile((entry.path() / (std::string(alt) + "_full_design")).string(), design);
            return full > 0 && design > 0 ? 100.0 * double(full) / double(design) : -1;
        };
        double pct = readEnergy("energy", "charge");
        if (pct < 0) continue;
        v.headline = format(L"%.1f", pct);
        v.unit = L"%";
        v.caption = L"FULL / DESIGN";
        v.add(L"FULL", format(L"%.0f", pct), L"%");
        long long full = 0, design = 0;
        if (readLongFile((entry.path() / "energy_full").string(), full) &&
            readLongFile((entry.path() / "energy_full_design").string(), design) && full > 0 && design > 0) {
            v.add(L"FULL", format(L"%.0f", full / 1000.0), L"mWh");
            v.add(L"DESIGN", format(L"%.0f", design / 1000.0), L"mWh");
        }
        break;
    }
}

} // namespace

struct LocalReader::Impl {
    std::array<Tick, EndMetric> due{};
    std::map<Metric, std::vector<double>> history;
    EnergyMeter meter;
    std::vector<double> pingHistory;
    int online = -1;
    Tick since = 0, lastGap = 0, connectivityDue = 0;
    bool connectivityUp = false;
    Tick processesDue = 0, healthDue = 0, batteryDue = 0;

    // Disk I/O and RAPL power counters.
    Tick ioDue = 0, ioAt = 0;
    unsigned long long lastReadSectors = 0, lastWriteSectors = 0;
    bool ioPrimed = false;
    double lastCpuWatts = NAN, lastGpuWatts = NAN;
    Tick powerDue = 0, powerAt = 0;
    unsigned long long lastRaplEnergy = 0;
    bool raplPrimed = false;

    std::vector<double>& append(Metric id, double n) {
        auto& seq = history[id];
        seq.push_back(n);
        if (seq.size() > 32) seq.erase(seq.begin());
        return seq;
    }

    void sampleLink(Series& out, const Config& c, Tick utc, Tick now) {
        if (!c.on(Connectivity) && !c.on(Latency)) return;
        if (now >= connectivityDue || online < 0) {
            double ms = 0;
            connectivityUp = tcpProbe("1.1.1.1", 53, 500, ms);
            connectivityDue = now + 15000;
        }
        if (c.on(Connectivity)) {
            bool ok = connectivityUp;
            if (online != int(ok)) {
                if (online == 0 && utc > since) lastGap = utc - since;
                if (online != -1 || !ok) { out[Connectivity].event = ok ? L"RESTORED" : L"OFFLINE"; out[Connectivity].alertUntil = utc + 20; }
                since = utc;
                online = int(ok);
            }
            auto& v = out[Connectivity];
            v.headline = ok ? L"ONLINE" : L"OFFLINE";
            v.warning = !ok;
            v.caption = L"LINUX ROUTE";
            v.legend = remaining(utc, since);
            if (lastGap) v.add(L"LAST GAP", remaining(lastGap, 0));
        }
    }

    std::pair<double, double> diskIoRate(double elapsed) {
        std::ifstream in("/proc/diskstats");
        std::string line;
        unsigned long long readSectors = 0, writeSectors = 0;
        std::error_code ec;
        std::set<std::string> whole;
        for (auto& entry : std::filesystem::directory_iterator("/sys/block", ec))
            whole.insert(entry.path().filename().string());
        while (std::getline(in, line)) {
            char name[64]{};
            unsigned long long rs = 0, ws = 0;
            // major minor name reads_completed reads_merged sectors_read ... writes_completed writes_merged sectors_written ...
            if (std::sscanf(line.c_str(), "%*u %*u %63s %*u %*u %llu %*u %*u %*u %*u %*u %llu",
                            name, &rs, &ws) < 3) continue;
            if (whole.count(name)) {
                readSectors += rs;
                writeSectors += ws;
            }
        }
        const bool ok = ioPrimed && elapsed > 0 &&
            readSectors >= lastReadSectors && writeSectors >= lastWriteSectors;
        double readRate = NAN, writeRate = NAN;
        if (ok) {
            readRate = double(readSectors - lastReadSectors) * 512.0 / 1048576.0 / elapsed;
            writeRate = double(writeSectors - lastWriteSectors) * 512.0 / 1048576.0 / elapsed;
        }
        lastReadSectors = readSectors;
        lastWriteSectors = writeSectors;
        return {readRate, writeRate};
    }

    void sample(Series& out, const Config& c, Tick utc, Tick now) {
        sampleLink(out, c, utc, now);
        if (c.on(DiskIO)) {
            if (now >= ioDue) {
                double elapsed = ioPrimed ? double(now - ioAt) / 1000.0 : 0;
                auto [readRate, writeRate] = diskIoRate(elapsed);
                ioPrimed = true; ioAt = now; ioDue = now + 1000;
                if (std::isfinite(readRate) && std::isfinite(writeRate)) {
                    auto& v = out[DiskIO];
                    v.kind = Instrument::Chart;
                    v.headline = format(L"%.1f", readRate + writeRate);
                    v.unit = L"MiB/s";
                    v.trace = append(DiskIO, readRate);
                    v.second = append(Count, writeRate);
                    v.caption = L"READ / WRITE";
                    v.legend = L"I/O";
                    v.add(L"READ", format(L"%.2f", readRate), L"MiB/s");
                    v.add(L"WRITE", format(L"%.2f", writeRate), L"MiB/s");
                }
            }
        }
        if (c.on(Vram)) {
            double total = 0, used = 0;
            std::error_code ec;
            for (auto& entry : std::filesystem::directory_iterator("/sys/class/drm", ec)) {
                auto name = entry.path().filename().string();
                if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos) continue;
                long long t = 0, u = 0;
                if (readLongFile((entry.path() / "device/mem_info_vram_total").string(), t) &&
                    readLongFile((entry.path() / "device/mem_info_vram_used").string(), u) && t > 0) {
                    total += double(t); used += double(u);
                }
            }
            if (total > 0 && used >= 0 && used <= total) {
                auto& v = out[Vram];
                double pct = 100.0 * used / total;
                v.headline = format(L"%.1f", pct);
                v.unit = L"%";
                v.kind = Instrument::Chart;
                v.trace = append(Vram, pct);
                v.caption = L"SYSFS";
                v.legend = L"VRAM";
                v.add(L"USED", format(L"%.2f", used / 1073741824.), L"GiB");
                v.add(L"TOTAL", format(L"%.2f", total / 1073741824.), L"GiB");
            }
        }
        if (c.on(CpuWatts) || c.on(GpuWatts)) {
            if (now >= powerDue) {
                double elapsed = raplPrimed ? double(now - powerAt) / 1000.0 : 0;
                double cpu = NAN, gpu = NAN;
                if (raplPrimed && elapsed > 0) {
                    std::error_code ec;
                    unsigned long long total = 0;
                    for (auto& entry : std::filesystem::directory_iterator("/sys/class/powercap", ec)) {
                        auto name = entry.path().filename().string();
                        if (name.rfind("intel-rapl:", 0) != 0) continue;
                        long long e = 0;
                        if (readLongFile((entry.path() / "energy_uj").string(), e) && e >= 0)
                            total += static_cast<unsigned long long>(e);
                    }
                    if (total >= lastRaplEnergy && total > 0)
                        cpu = double(total - lastRaplEnergy) / 1.0e6 / elapsed;
                }
                // amdgpu exposes average power in microwatts.
                std::error_code ec;
                for (auto& entry : std::filesystem::directory_iterator("/sys/class/drm", ec)) {
                    auto name = entry.path().filename().string();
                    if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos) continue;
                    long long u = -1;
                    if (readLongFile((entry.path() / "device/hwmon/hwmon0/power1_average").string(), u) && u >= 0)
                        gpu = double(u) / 1e6;
                }
                lastCpuWatts = cpu; lastGpuWatts = gpu;
                lastRaplEnergy = 0;
                std::error_code ec2;
                for (auto& entry : std::filesystem::directory_iterator("/sys/class/powercap", ec2)) {
                    auto name = entry.path().filename().string();
                    if (name.rfind("intel-rapl:", 0) != 0) continue;
                    long long e = 0;
                    if (readLongFile((entry.path() / "energy_uj").string(), e) && e >= 0)
                        lastRaplEnergy += static_cast<unsigned long long>(e);
                }
                raplPrimed = true; powerAt = now;
                powerDue = now + (std::isfinite(cpu) || std::isfinite(gpu) ? 2000 : 60000);
            }
            for (auto id : {CpuWatts, GpuWatts}) if (c.on(id)) {
                auto watts = id == CpuWatts ? lastCpuWatts : lastGpuWatts;
                if (!(watts >= 0)) continue;
                auto& v = out[id];
                v.kind = Instrument::Chart;
                v.headline = format(L"%.1f", watts);
                v.unit = L"W";
                v.trace = append(id, watts);
                v.caption = id == CpuWatts ? L"RAPL" : L"GPU";
                v.add(L"PEAK", format(L"%.1f", *std::max_element(v.trace.begin(), v.trace.end())), L"W");
            }
        }
    }
};

LocalReader::LocalReader() : impl(new Impl) {}
LocalReader::~LocalReader() = default;

Series LocalReader::read(const Config& c, Tick utc, Metric selected, const ReadingSet* demand) {
    auto& a = *impl;
    Series out;
    auto due = [&](Metric id) {
        if (!c.on(id)) { a.due[id] = 0; return false; }
        if (demand && (id == Latency || id == Ups) && !(*demand)[id]) return false;
        if (utc < a.due[id]) return false;
        a.due[id] = utc + channel(id).seconds;
        return true;
    };
    bool power = c.on(PcPower) || c.on(EnergyUse);
    Config sensors = c;
    if (power) {
        sensors.enabled.set(CpuWatts);
        sensors.enabled.set(GpuWatts);
    }
    auto file = [&](Metric id, const wchar_t* name) {
        auto rows = parseTelemetry(telemetryPath() + name, id, sensors, utc);
        for (auto& row : rows) if (sensors.on(row.first)) out[row.first] = std::move(row.second);
    };
    if ((power || c.on(Connectivity) || c.on(CpuWatts) || c.on(GpuWatts) || c.on(DiskIO) || c.on(Vram)) &&
        utc >= a.due[Vram]) {
        a.due[Vram] = utc + 2;
        a.sample(out, sensors, utc, defaultNowMs());
        if (sensors.on(CpuWatts) || sensors.on(GpuWatts) || c.on(Vram)) file(Vram, L"power.csv");
        if (power) {
            if (a.meter.path.empty()) {
                auto path = settingsPath(true);
                if (!path.empty()) a.meter.load(path.substr(0, path.size() - 5) + L".energy.json");
            }
            auto watts = [&](Metric id, double native) {
                if (!sensors.on(id)) return double(NAN);
                for (auto& field : out[id].fields) if (field.title == L"watts") {
                    wchar_t* end = nullptr;
                    auto n = std::wcstod(field.value.c_str(), &end);
                    if (end != field.value.c_str() && !*end) return n;
                }
                return native;
            };
            a.meter.update(out, c, utc, watts(CpuWatts, a.lastCpuWatts), watts(GpuWatts, a.lastGpuWatts));
        }
        for (auto id : {Vram, CpuWatts, GpuWatts, DiskIO}) {
            if (!c.on(id)) continue;
            if (!out.count(id) || out[id].empty())
                out[id] = naInstrument(channel(id).name, L"N/A");
        }
        if (!c.on(CpuWatts)) out.erase(CpuWatts);
        if (!c.on(GpuWatts)) out.erase(GpuWatts);
    }
    auto ensure = [&](Metric id, const wchar_t* caption) {
        if (!out.count(id) || out[id].empty())
            out[id] = naInstrument(caption, L"N/A");
    };
    if (due(Health)) { health(out[Health]); file(Health, L"health.csv"); ensure(Health, L"DISK HEALTH"); }
    if (due(BatteryLife)) { batteryHealth(out[BatteryLife]); ensure(BatteryLife, L"BATTERY HEALTH"); }
    if (due(TopApps)) {
        Instrument apps;
        if (readProcesses(apps)) out[TopApps] = std::move(apps);
        file(TopApps, L"apps.csv");
        ensure(TopApps, L"TOP APPS");
    }
    if (due(Ups)) { readUps(out[Ups]); file(Ups, L"ups.csv"); ensure(Ups, L"UPS"); }
    if (due(Latency)) { ping(out[Latency], a.pingHistory); ensure(Latency, L"LATENCY"); }
    if (due(LocalAI)) { inference(out[LocalAI], utc); file(LocalAI, L"ai.csv"); ensure(LocalAI, L"LOCAL AI"); }
    if (c.on(Spectrum)) {
        auto& v = out[Spectrum];
        v.headline = L"N/A";
        v.caption = L"SPECTRUM";
        v.legend = L"UNAVAILABLE";
        if (selected == Spectrum) v.add(L"MODE", L"UNAVAILABLE");
    }
    return out;
}

// ---- Linux MPRIS MediaReader ----------------------------------------------
struct MediaReader::Impl {
    Tick refreshAt = 0;
    Song cached;
    std::string player;
    Tick playerDue = 0;

    std::string findPlayer() {
        auto jsonText = runCommand("busctl --user list --json=short", 524288, 1500);
        picojson::value root;
        if (!picojson::parse(root, jsonText).empty() || !root.is<picojson::array>()) return {};
        std::string fallback;
        for (auto& item : root.get<picojson::array>()) {
            if (!item.is<picojson::object>()) continue;
            auto& obj = item.get<picojson::object>();
            auto name = obj.find("name");
            if (name == obj.end() || !name->second.is<std::string>()) continue;
            const auto& bus = name->second.get<std::string>();
            if (bus.rfind("org.mpris.MediaPlayer2.", 0) != 0) continue;
            auto status = busctlProperty(bus, "PlaybackStatus");
            if (status.find("Playing") != std::string::npos) return bus;
            if (fallback.empty()) fallback = bus;
        }
        return fallback;
    }

    Song poll(Tick now) {
        if (now < refreshAt) return cached;
        refreshAt = now + 3000;
        if (player.empty() || now >= playerDue) {
            auto found = findPlayer();
            if (!found.empty()) { player = found; playerDue = now + 15000; }
        }
        if (player.empty()) { cached = {}; return cached; }
        auto status = busctlProperty(player, "PlaybackStatus");
        if (status.find("Playing") == std::string::npos) {
            cached = {};
            return cached;
        }
        auto metadata = busctlProperty(player, "Metadata");
        auto title = trimWide(wideFromUtf8(metadataField(metadata, "xesam:title", false)));
        auto artist = trimWide(wideFromUtf8(metadataField(metadata, "xesam:artist", true)));
        if (artist.empty()) artist = trimWide(wideFromUtf8(metadataField(metadata, "xesam:albumArtist", true)));
        Song song;
        song.title = title;
        song.artist = artist;
        song.position = -1;
        song.duration = -1;
        song.peak = -1;
        // The MPRIS length is microseconds when exposed.
        auto lengthPos = metadata.find("\"mpris:length\"");
        if (lengthPos != std::string::npos) {
            size_t p = lengthPos + 14;
            while (p < metadata.size() && metadata[p] == ' ') ++p;
            if (p < metadata.size() && (metadata[p] == 'x' || metadata[p] == 't' || metadata[p] == 'u')) {
                char* end = nullptr;
                long long micros = std::strtoll(metadata.c_str() + p + 1, &end, 10);
                if (end != metadata.c_str() + p + 1 && micros > 0)
                    song.duration = double(micros) / 1e6;
            }
        }
        cached = song;
        return cached;
    }
};

MediaReader::MediaReader() : impl(new Impl) {}
MediaReader::~MediaReader() = default;
Song MediaReader::poll(Tick now) { return impl->poll(now); }

} // namespace hud
