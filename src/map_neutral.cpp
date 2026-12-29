// Portable implementations of the map atlas/search helpers that map.cpp and
// map-search.cpp provide for the legacy Windows build. Compiled for Linux and
// for the Qt shell's neutral core (NORAD_NEUTRAL_HTTP), never for the legacy
// Win32 executable where map.cpp/map-search.cpp own these symbols.
#if !defined(_WIN32) || defined(NORAD_NEUTRAL_HTTP)
#include "map-search.hpp"
#include "platform/resources.hpp"
#include "platform/strings.hpp"
#include "platform/text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace hud {
namespace {
constexpr double rad = 3.14159265358979323846 / 180;
constexpr double earth = 3958.76;
constexpr int step = 3, cols = 360 / step, rows = 180 / step, unit = 4096, edge = step * unit;

struct Reader {
    const unsigned char* p = nullptr;
    const unsigned char* end = nullptr;
    size_t left() const { return size_t(end - p); }
    unsigned word() {
        unsigned value = p[0] + 256u * p[1];
        p += 2;
        return value;
    }
    bool delta(int& value) {
        if (!left() || (p[0] >= 128 && left() < 2)) return false;
        unsigned n = *p++;
        if (n & 128) n = (n & 127) + 128u * (*p++);
        value += n & 1 ? -int(n / 2) - 1 : int(n / 2);
        return value >= 0 && value <= edge;
    }
};

struct Atlas {
    std::string bytes;
    const unsigned char* index = nullptr;
    const unsigned char* data = nullptr;
    size_t size = 0;
    Atlas(int id, const char* magic) {
        bytes = resourceData(unsigned(id));
        constexpr size_t header = 4 + 4 * (rows * cols + 1);
        if (bytes.size() < header || std::memcmp(bytes.data(), magic, 4) != 0) return;
        index = reinterpret_cast<const unsigned char*>(bytes.data()) + 4;
        data = reinterpret_cast<const unsigned char*>(bytes.data()) + header;
        size = bytes.size() - header;
    }
    Reader tile(int id) const {
        uint32_t bounds[2];
        std::memcpy(bounds, index + 4 * id, sizeof(bounds));
        if (bounds[0] > bounds[1] || bounds[1] > size) return {data, data};
        return {data + bounds[0], data + bounds[1]};
    }
};

struct Projection {
    double sl, cl, lon, scale;
    bool globe = false;
    struct Point { float X, Y; };
    Point operator()(double latitude, double longitude) const {
        double phi = latitude * rad, dl = (longitude - lon) * rad;
        double s = std::sin(phi), c = std::cos(phi), z = c * std::cos(dl);
        double east = c * std::sin(dl), north = cl * s - sl * z;
        if (globe) {
            double depth = sl * s + cl * z;
            double f = scale * (depth < 0 ? 1 - depth : 1);
            return {float(f * east), float(-f * north)};
        }
        double len = std::sqrt(east * east + north * north);
        double f = len > 1e-12 ? scale * std::atan2(len, sl * s + cl * z) / len : scale;
        return {float(f * east), float(-f * north)};
    }
};

template <class Fn>
void townGroups(int id, Fn consume) {
    static const Atlas towns(22, "TWN1");
    if (!towns.data) return;
    auto tile = towns.tile(id);
    while (tile.left() >= 6) {
        const auto* region = tile.p;
        tile.p += 4;
        auto length = tile.word();
        if (length > tile.left()) break;
        consume(Reader{tile.p, tile.p + length}, region);
        tile.p += length;
    }
}
} // namespace

search::Edition search::newsEdition(const Place& city) {
    const hud::Atlas places(21, "NWS1");
    if (!places.data || !city.valid()) return {};
    int row = std::min(rows - 1, int((city.lat + 90) / step));
    int col = std::min(cols - 1, int((city.lon + 180) / step));
    int x = int(std::round((city.lon + 180 - col * step) * unit));
    int y = int(std::round((city.lat + 90 - row * step) * unit));
    auto r = places.tile(row * cols + col);
    while (r.left() >= 5) {
        int a = r.word(), b = r.word(), flags = *r.p++, len = flags & 127;
        if (len < 2 || size_t(len) > r.left()) break;
        if (x == a && y == b) {
            auto code = fromBytes({reinterpret_cast<const char*>(r.p), size_t(len)});
            if (code.size() >= 2) {
                bool us = code.substr(0, 2) == L"US";
                return {code.substr(0, 2), us ? code.substr(2) : L"", us ? L"" : code.substr(2),
                        bool(flags & 128)};
            }
        }
        r.p += len;
    }
    return {};
}

bool MapSweep::matches(const Config& c) const {
    return origin.lat == c.place.lat && origin.lon == c.place.lon && origin.valid() &&
           radius == c.windowRadius && std::abs(aspect - c.windowAspect) < .01;
}

Place MapSweep::next(const Config& c, Metric id, double reach) {
    if (!c.browsingMap || !c.place.valid()) {
        *this = {};
        return c.place;
    }
    if (!matches(c)) {
        origin = c.place;
        radius = c.windowRadius;
        aspect = c.windowAspect;
        stops.clear();
        turn = pass = 0;
    }
    if (reach <= 0 || radius * std::hypot(1., aspect) <= reach || radius <= 0 || aspect <= 0)
        return origin;
    if (turn < stops.size()) return stops[turn++];

    const Atlas atlas(3, "HUD1");
    if (!atlas.data) return origin;
    const double width = radius * aspect;
    const int nx = std::clamp(int(std::ceil(width / reach)), 2, 9);
    const int ny = std::clamp(int(std::ceil(radius / reach)), 2, 7);
    const Projection project{std::sin(origin.lat * rad), std::cos(origin.lat * rad), origin.lon, earth};
    struct Anchor {
        Place place;
        double x = 0, y = 0, score = 0;
    };
    std::vector<Anchor> grid(nx * ny);
    unsigned state = processSeed() + 7919u * ++pass + unsigned(id);
    auto consider = [&](double lat, double lon) {
        auto pt = project(lat, lon);
        double x = pt.X, y = pt.Y;
        if (std::abs(x) >= width || std::abs(y) >= radius || std::hypot(x, y) < reach * .55) return;
        bool ca = lon < -112 && lon > -127 && lat > 30 && lat < 44;
        if ((id == Water || id == RoadCameras) && !ca) return;
        if (id == Road && !ca && !(lon > -140 && lon < -114 && lat >= 48 && lat < 61)) return;
        if ((id == Towers || id == Broadcast) && !(lat > 16 && lat < 73 && lon < -60)) return;
        double u = (1 + x / width) * nx * .5, v = (1 + y / radius) * ny * .5;
        auto& cell = grid[std::min(ny - 1, int(v)) * nx + std::min(nx - 1, int(u))];
        state = 1664525u * state + 1013904223u;
        double score = 1.0 + double(state >> 8) / 16777216. - std::hypot(u - int(u) - .5, v - int(v) - .5);
        if (score > cell.score) cell = {{L"Map", lat, lon}, x, y, score};
    };
    for (int i = 0; i < rows * cols; ++i) {
        int south = i / cols * step - 90, west = i % cols * step - 180;
        if (distanceMiles(origin.lat, origin.lon, south + 1.5, west + 1.5) >
            std::hypot(width, radius) + 155)
            continue;
        Reader r = atlas.tile(i);
        if (r.left() < 4) continue;
        unsigned nearBytes = r.word(), farBytes = r.word();
        if (nearBytes + farBytes > r.left()) continue;
        if (id == Marine) {
            if (farBytes) r.p += nearBytes;
            r.end = r.p + (farBytes ? farBytes : nearBytes);
            bool found = false;
            while (!found && r.left() >= 2) {
                unsigned n = r.word();
                int x = 0, y = 0;
                for (unsigned j = 0; j < n; ++j) {
                    if (!r.delta(x) || !r.delta(y)) {
                        found = true;
                        break;
                    }
                    if (x > 0 && x < edge && y > 0 && y < edge) {
                        consider(south + double(y) / unit, west + double(x) / unit);
                        found = true;
                        break;
                    }
                }
            }
        } else {
            r.p += nearBytes + farBytes;
            while (r.left() >= 6) {
                int x = r.word(), y = r.word();
                ++r.p;
                unsigned n = *r.p++;
                if (n > r.left()) break;
                consider(south + double(y) / unit, west + double(x) / unit);
                r.p += n;
            }
        }
    }
    stops.clear();
    stops.push_back(origin);
    std::vector<double> gaps(grid.size(), 1e12);
    double x = 0, y = 0;
    for (;;) {
        double best = 0;
        size_t pick = grid.size();
        const double side = pass % 2 ? 1. : -1.;
        const double targets[][2] = {{-.69 * side, .05}, {.69 * side, -.05}, {.12, .5}, {-.12, -.5}};
        size_t stage = stops.size() - 1;
        for (size_t i = 0; i < grid.size(); ++i)
            if (grid[i].score) {
                gaps[i] = std::min(gaps[i], std::hypot(grid[i].x - x, grid[i].y - y));
                if (gaps[i] <= reach * .55) continue;
                double score = gaps[i];
                if (stage < std::size(targets)) {
                    double dx = grid[i].x / width - targets[stage][0], dy = grid[i].y / radius - targets[stage][1];
                    score = 1. / (.01 + dx * dx + dy * dy);
                }
                if (score > best) {
                    best = score;
                    pick = i;
                }
            }
        if (pick == grid.size()) break;
        auto& a = grid[pick];
        stops.push_back(a.place);
        x = a.x;
        y = a.y;
        a.score = 0;
    }
    turn = 1;
    return stops.front();
}

void search::addPlaces(search::Atlas& out, const Place& origin, double cityMiles, bool towns) {
    const hud::Atlas world(3, "HUD1"), admin(15, "ADM1"), context(9, "GEO1"), physical(20, "PHY1");
    auto add = [&](Place p, Kind kind, unsigned rank = 0) {
        if (!p.valid() ||
            (cityMiles && distanceMiles(origin.lat, origin.lon, p.lat, p.lon) > cityMiles))
            return;
        auto key = fold(p.name + p.region);
        if (!key.empty()) out.push_back({std::move(p), kind, std::move(key), rank});
    };
    add(origin, City, 256);
    for (int id = 0; id < rows * cols; ++id) {
        int south = id / cols * step - 90, west = id % cols * step - 180;
        if (cityMiles &&
            distanceMiles(origin.lat, origin.lon, south + step * .5, west + step * .5) > cityMiles + 155)
            continue;
        if (towns || (!cityMiles && distanceMiles(origin.lat, origin.lon, south + 1.5, west + 1.5) < 240)) {
            townGroups(id, [&](Reader r, const unsigned char* code) {
                wstring region = L", ";
                if (code[2] != ' ') {
                    region.append(reinterpret_cast<const char*>(code + 2),
                                  reinterpret_cast<const char*>(code + 4));
                    region += L", ";
                }
                region.append(reinterpret_cast<const char*>(code),
                              reinterpret_cast<const char*>(code + 2));
                while (r.left() >= 6) {
                    int x = r.word(), y = r.word();
                    unsigned rank = *r.p++, len = *r.p++;
                    if (len > r.left()) break;
                    double lat = south + double(y) / unit, lon = west + double(x) / unit;
                    if (cityMiles || distanceMiles(origin.lat, origin.lon, lat, lon) <= 75)
                        add({fromBytes({reinterpret_cast<const char*>(r.p), len}), lat, lon, region},
                            City, rank);
                    r.p += len;
                }
            });
        }
        auto labels = [&](const hud::Atlas& atlas, Kind kind, unsigned streams) {
            if (!atlas.data) return;
            Reader r = atlas.tile(id);
            if (r.left() < 2 * streams) return;
            unsigned skip = 0;
            for (unsigned i = 0; i < streams; ++i) skip += r.word();
            if (skip > r.left()) return;
            r.p += skip;
            bool summit = kind == Peak;
            if (summit && r.left() < 2) return;
            unsigned left = summit ? r.word() : 65536;
            double scale = summit ? 3. / 2048 : 1. / unit;
            while (left-- && r.left() >= (summit ? 7u : 6u)) {
                int x = r.word(), y = r.word();
                unsigned rank = summit ? r.word() : *r.p++;
                unsigned len = *r.p++;
                if (len > r.left()) return;
                add({fromBytes({reinterpret_cast<const char*>(r.p), len}), south + y * scale,
                     west + x * scale},
                    kind, rank);
                r.p += len;
            }
        };
        labels(world, City, 2);
        if (cityMiles) continue;
        labels(admin, Region, 3);
        labels(context, Peak, 1);
        labels(physical, Region, 0);
    }
    if (cityMiles) return;
    for (char type : {'a', 'p', 'l'}) {
        std::istringstream lines(tile(type, type == 'a' ? Place{} : origin));
        std::string line;
        while (std::getline(lines, line)) {
            auto f = columns(line, '\t');
            if (f.size() < 4) continue;
            Place p{fromBytes(f[2]), std::strtod(f[0].c_str(), nullptr),
                    std::strtod(f[1].c_str(), nullptr)};
            if (type == 'a' && !f[3].empty()) p.region = L" · " + fromBytes(f[3]);
            add(std::move(p), type == 'a' ? Airport : type == 'p' ? Peak : Lookout);
        }
    }
}

namespace search {
wstring cityQuery(const wstring& text) {
    auto start = text.find_first_not_of(L' ');
    if (start == wstring::npos || text.size() > 96) return {};
    wstring q = text.substr(start, text.find_last_not_of(L' ') - start + 1);
    if (q.find_first_not_of(L"0123456789") == wstring::npos)
        return q.size() >= 4 && q.size() <= 6 ? q : wstring{};
    unsigned letters = 0;
    bool qualified = false;
    for (auto ch : q) {
        if (isAlphaW(ch)) {
            ++letters;
            continue;
        }
        if (ch == L',') {
            if (qualified || letters < 2) return {};
            qualified = true;
            letters = 0;
        } else if (ch != L' ' && ch != L'.' && ch != L'-' && ch != L'\'' && ch != 0x2019 &&
                   !(ch >= 0x300 && ch <= 0x36f))
            return {};
    }
    if (letters < 2) return {};
    auto pos = q.rfind(L' ');
    if (!qualified && pos != wstring::npos && pos >= 2 && pos + 3 == q.size()) {
        static const wstring states =
            L" AL AK AZ AR CA CO CT DE DC FL GA HI ID IL IN IA KS KY LA ME MD MA MI MN "
            L"MS MO MT NE NV NH NJ NM NY NC ND OH OK OR PA RI SC SD TN TX UT VT VA WA WV WI WY ";
        auto suffix = fold(q.substr(pos + 1));
        if (suffix.size() == 2 && states.find(L" " + suffix + L" ") != wstring::npos) q.insert(pos, L",");
    }
    return q;
}
} // namespace search

} // namespace hud
#endif
