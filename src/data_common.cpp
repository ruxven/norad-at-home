// Platform-neutral weather/place parsing, cache and energy-meter persistence.
// Transport call sites live in platform/http_client.cpp on Linux and in the
// legacy WinHTTP data.cpp on Windows.
#include "map-search.hpp"
#include "json_util.hpp"
#include "platform/strings.hpp"
#include "platform/time.hpp"
#include <picojson.h>
#include <cwctype>

namespace hud {
using std::string;
using Json = picojson::value;


#ifdef _WIN32
#ifndef NORAD_NEUTRAL_HTTP
// Legacy Windows full core supplies search::fold() from map-search.cpp.
#endif
#endif

#if !defined(_WIN32) || defined(NORAD_NEUTRAL_HTTP)
namespace {
// Portable fold used by neutral builds (Linux and the Qt shell). It mirrors
// map-search.cpp's Windows FoldStringW behavior closely enough for city and
// object matching: strip Latin accents, uppercase ASCII, keep ASCII letters
// and digits only.
wchar_t foldChar(wchar_t ch) {
    if (ch >= L'a' && ch <= L'z') return wchar_t(ch - L'a' + L'A');
    if (ch >= 0x00c0 && ch <= 0x00ff) {
        static const wchar_t map[] = L"AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTSAAAAAAACEEEEIIIIDNOOOOOxOUUUUYTY";
        const size_t index = size_t(ch - 0x00c0);
        if (index < std::size(map)) return map[index];
        return ch;
    }
    switch (ch) {
    case 0x0100: case 0x0102: case 0x0104: return L'A';
    case 0x0101: case 0x0103: case 0x0105: return L'A';
    case 0x0106: case 0x0108: case 0x010a: case 0x010c: return L'C';
    case 0x0107: case 0x0109: case 0x010b: case 0x010d: return L'C';
    case 0x010e: case 0x0110: return L'D';
    case 0x010f: case 0x0111: return L'D';
    case 0x0112: case 0x0114: case 0x0116: case 0x0118: case 0x011a: return L'E';
    case 0x0113: case 0x0115: case 0x0117: case 0x0119: case 0x011b: return L'E';
    case 0x011c: case 0x011e: case 0x0120: case 0x0122: return L'G';
    case 0x011d: case 0x011f: case 0x0121: case 0x0123: return L'G';
    case 0x0124: case 0x0126: return L'H';
    case 0x0125: case 0x0127: return L'H';
    case 0x0128: case 0x012a: case 0x012c: case 0x012e: case 0x0130: return L'I';
    case 0x0129: case 0x012b: case 0x012d: case 0x012f: case 0x0131: return L'I';
    case 0x0134: return L'J';
    case 0x0135: return L'J';
    case 0x0136: return L'K';
    case 0x0137: return L'K';
    case 0x0139: case 0x013b: case 0x013d: case 0x013f: case 0x0141: return L'L';
    case 0x013a: case 0x013c: case 0x013e: case 0x0140: case 0x0142: return L'L';
    case 0x0143: case 0x0145: case 0x0147: return L'N';
    case 0x0144: case 0x0146: case 0x0148: case 0x0149: return L'N';
    case 0x014c: case 0x014e: case 0x0150: return L'O';
    case 0x014d: case 0x014f: case 0x0151: return L'O';
    case 0x0152: return L'O';
    case 0x0153: return L'O';
    case 0x0154: case 0x0156: case 0x0158: return L'R';
    case 0x0155: case 0x0157: case 0x0159: return L'R';
    case 0x015a: case 0x015c: case 0x015e: case 0x0160: return L'S';
    case 0x015b: case 0x015d: case 0x015f: case 0x0161: return L'S';
    case 0x0162: case 0x0164: case 0x0166: return L'T';
    case 0x0163: case 0x0165: case 0x0167: return L'T';
    case 0x0168: case 0x016a: case 0x016c: case 0x016e: case 0x0170: case 0x0172: return L'U';
    case 0x0169: case 0x016b: case 0x016d: case 0x016f: case 0x0171: case 0x0173: return L'U';
    case 0x0174: return L'W';
    case 0x0175: return L'W';
    case 0x0176: case 0x0178: return L'Y';
    case 0x0177: return L'Y';
    case 0x0179: case 0x017b: case 0x017d: return L'Z';
    case 0x017a: case 0x017c: case 0x017e: return L'Z';
    default: return ch;
    }
}
wstring foldPortable(const wstring& value) {
    wstring out;
    out.reserve(value.size());
    for (wchar_t ch : value) {
        // Combining diacritical marks (from decomposed input) are dropped.
        if ((ch >= 0x0300 && ch <= 0x036f) || ch == 0x00b7 || ch == 0x2014 || ch == 0x2019) continue;
        if (ch >= 128) {
            ch = foldChar(ch);
            if (ch >= 128) continue;
        } else if (ch >= L'a' && ch <= L'z') {
            ch = wchar_t(ch - L'a' + L'A');
        }
        if ((ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9')) out.push_back(ch);
    }
    return out;
}
} // namespace
namespace search {
wstring fold(const wstring& value) { return foldPortable(value); }
} // namespace search
#endif

#if !defined(_WIN32) || defined(NORAD_NEUTRAL_HTTP)
wstring parseAddress(const std::string& body, bool ipv6) {
    if (body.empty() || body.size() > 64 || body.find('\0') != std::string::npos) return {};
    auto last = body.find_last_not_of(" \t\r\n");
    if (last == std::string::npos) return {};
    const auto value = body.substr(0, last + 1);
    if (value.size() > 45) return {};

    auto validV4 = [](const std::string& s) {
        size_t start = 0;
        int dots = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            if (i == s.size() || s[i] == '.') {
                const size_t len = i - start;
                if (len == 0 || len > 3) return false;
                if (len > 1 && s[start] == '0') return false;
                unsigned n = 0;
                for (size_t k = start; k < i; ++k) {
                    if (s[k] < '0' || s[k] > '9') return false;
                    n = n * 10 + unsigned(s[k] - '0');
                }
                if (n > 255) return false;
                if (i < s.size()) ++dots;
                start = i + 1;
            }
        }
        return dots == 3;
    };
    auto hexDigit = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    auto validV6 = [&](const std::string& s) {
        if (s.find('.') != std::string::npos) return false;
        int groups = 0;
        bool compressed = false;
        size_t i = 0;
        while (i < s.size()) {
            if (s[i] == ':') {
                if (compressed || i + 1 >= s.size() || s[i + 1] != ':') return false;
                compressed = true;
                i += 2;
                continue;
            }
            size_t j = i;
            while (j < s.size() && s[j] != ':') {
                if (hexDigit(s[j]) < 0) return false;
                ++j;
            }
            const size_t len = j - i;
            if (len == 0 || len > 4) return false;
            ++groups;
            i = j;
            if (i < s.size()) {
                // A single colon separates fields; leave "::" for the loop.
                if (i + 1 < s.size() && s[i + 1] == ':') continue;
                ++i;
            }
        }
        if (s.size() >= 2 && s.compare(s.size() - 2, 2, "::") == 0) compressed = true;
        return compressed ? groups <= 7 : groups == 8;
    };

    if (!ipv6) {
        if (!validV4(value)) return {};
        return wideFromUtf8(value);
    }
    if (!validV6(value)) return {};
    std::string normalized = value;
    for (auto& ch : normalized) {
        if (ch >= 'A' && ch <= 'F') ch = char(ch - 'A' + 'a');
    }
    return wideFromUtf8(normalized);
}

#endif

wstring streetVersion(const string& jsonText) {
    Json root;
    if (!picojson::parse(root, jsonText).empty() || !root.is<picojson::object>()) return {};
    const auto& tiles = root.get("tiles");
    if (!tiles.is<picojson::array>() || tiles.get<picojson::array>().empty()) return {};
    const auto& first = tiles.get<picojson::array>().front();
    if (!first.is<string>()) return {};
    const auto& url = first.get<string>();
    const string prefix = "https://tiles.openfreemap.org/planet/";
    if (url.rfind(prefix, 0) != 0) return {};
    auto end = url.find('/', prefix.size());
    if (end == string::npos || end == prefix.size() || end > prefix.size() + 80) return {};
    auto key = url.substr(prefix.size(), end - prefix.size());
    if (key.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_.") != string::npos ||
        key.front() == '.') return {};
    return L"/planet/" + fromBytes(key) + L"/";
}

bool reportUrl(const wstring& url) {
    if (url.rfind(L"https://", 0) != 0 || url.size() > 2048) return false;
    for (auto ch : url) {
        if (ch <= 32 || ch == 127 || ch == L'\\' || ch == L'"' || std::iswspace(ch)) return false;
    }
    auto host = url.substr(8, url.find_first_of(L"/?#", 8) - 8);
    auto dot = host.rfind(L'.');
    if (!dot || dot == wstring::npos || dot + 2 >= host.size() || host.size() > 253 ||
        host.find(L"..") != wstring::npos) return false;
    for (auto& ch : host) ch = static_cast<wchar_t>(std::towlower(ch));
    if (host.compare(dot, wstring::npos, L".local") == 0 ||
        host.compare(dot, wstring::npos, L".localhost") == 0) return false;
    for (size_t i = 0; i < host.size(); ++i) {
        auto ch = host[i];
        if (ch >= L'a' && ch <= L'z') continue;
        if (i > dot || (!(ch >= L'0' && ch <= L'9') && ch != L'.' && ch != L'-')) return false;
    }
    return true;
}

void EnergyMeter::load(const wstring& file) {
    path = file;
    Json data;
    if (!json::loadObject(path, data)) return;
    auto stamp = json::num(data, "date", 0);
    if (!(stamp >= 20000101 && stamp <= 99991231)) return;
    date = unsigned(stamp);
    for (unsigned i = 1; i < wh.size(); ++i) {
        auto& row = data.get(std::to_string(i));
        if (!row.is<picojson::object>()) continue;
        double day = json::num(row, "day", 0), month = json::num(row, "month", 0);
        if (day >= 0 && month >= day && month <= 1e8) {
            wh[i].day = day;
            wh[i].month = month;
        }
    }
}

void EnergyMeter::save() {
    if (path.empty() || !dirty) return;
    picojson::object data;
    data["date"] = Json(double(date));
    for (unsigned i = 1; i < wh.size(); ++i) {
        picojson::object totals;
        totals["day"] = Json(wh[i].day);
        totals["month"] = Json(wh[i].month);
        data[std::to_string(i)] = Json(totals);
    }
    if (json::saveObject(path, data)) dirty = false;
}

namespace {
wstring sky(int code) {
    if (code == 0) return L"CLEAR";
    if (code == 1) return L"FAIR";
    if (code <= 3) return L"CLOUDY";
    if (code <= 48) return L"FOG";
    if (code <= 57) return L"DRIZZLE";
    if (code <= 67) return L"RAIN";
    if (code <= 77 || code == 85 || code == 86) return L"SNOW";
    if (code <= 82) return L"SHOWERS";
    return L"STORM";
}

Report readPlaces(const string& body, bool citiesOnly) {
    Report r;
    Json obj;
    if (picojson::parse(obj, body).empty() && obj.is<picojson::object>()) {
        const auto& hits = obj.get("results");
        if (hits.is<picojson::array>()) {
            for (const auto& hit : hits.get<picojson::array>()) {
                if (!hit.is<picojson::object>()) continue;
                if (citiesOnly) {
                    // Open-Meteo also returns peaks, dams and other landmarks.
                    // Keep those in the atlas under their own symbols.
                    auto code = json::str(hit, "feature_code");
                    if (!code.empty() && code.rfind(L"PPL", 0) != 0) continue;
                }
                auto p = json::location(hit);
                if (!p.valid()) continue;
                auto area = json::str(hit, "admin1"), country = json::str(hit, "country_code");
                // Keep the actual name separate from the search result's region.
                p.region = (area.empty() || area == p.name ? L"" : L", " + area) +
                           (country.empty() ? L"" : L", " + country);
                r.matches.push_back(std::move(p));
            }
        }
    }
    if (r.matches.empty()) r.error = L"No match. Try a city and country code.";
    return r;
}
} // namespace

Report parsePlaces(const string& body) { return readPlaces(body, false); }

search::Reply search::decodeCities(const string& body, const wstring& query) {
    if (body.empty()) return {{}, 0, true};
    auto name = fold(query.substr(0, query.find(L',')));
    auto places = readPlaces(body, true);
    Reply reply;
    for (auto& place : places.matches) {
        Result hit{std::move(place), City};
        auto key = fold(hit.place.name);
        hit.rank = key == name ? 0 : key.rfind(name, 0) == 0 ? 3 : 6;
        reply.results.push_back(std::move(hit));
    }
    return reply;
}

Report parseWeather(const string& body) {
    Report r;
    r.error = L"Forecast unavailable";
    Json obj;
    if (!picojson::parse(obj, body).empty() || !obj.is<picojson::object>()) return r;
    const auto& current = obj.get("current");
    const auto& daily = obj.get("daily");
    if (!current.is<picojson::object>() || !daily.is<picojson::object>()) return r;
    auto numberAt = [&](const char* key, size_t index) {
        const auto& v = daily.get(key);
        if (!v.is<picojson::array>() || index >= v.get<picojson::array>().size() ||
            !v.get(index).is<double>()) return 999.;
        double value = v.get(index).get<double>();
        return std::isfinite(value) ? value : 999.;
    };
    auto chance = [&](size_t i) {
        double x = numberAt("precipitation_probability_max", i);
        return x >= 0 && x <= 100 ? int(std::round(x)) : -1;
    };
    double temp = json::num(current, "temperature_2m", 999);
    double code = json::num(current, "weather_code", 999);
    double lo = numberAt("temperature_2m_min", 0), hi = numberAt("temperature_2m_max", 0);
    if (std::abs(temp) > 110 || std::abs(lo) > 110 || std::abs(hi) > 110 || hi < lo ||
        code < 0 || code > 99) return r;
    r.weather = {temp, lo, hi, chance(0), sky(int(code)), utcSeconds()};
    r.weather.currentCode = int(code);
    r.weather.source = body;
    const auto& dates = daily.get("time");
    if (dates.is<picojson::array>()) {
        const auto& times = dates.get<picojson::array>();
        Tick previous = 0;
        for (size_t i = 0; i < std::min<size_t>(7, times.size()); ++i) {
            if (!times[i].is<string>() || times[i].get<string>().size() != 10) continue;
            // Use city-local calendar dates exactly as returned, with no PC time-zone shift.
            auto stamp = parseLaunchTime(json::wide(times[i].get<string>()) + L"T00:00:00Z");
            if (!stamp || stamp <= previous) continue;
            ForecastDay day;
            day.date = calendarFromFileTimeSeconds(stamp);
            if (!day.date.wYear) continue;
            day.low = numberAt("temperature_2m_min", i);
            day.high = numberAt("temperature_2m_max", i);
            if (std::abs(day.low) > 110 || std::abs(day.high) > 110 || day.low > day.high) continue;
            auto condition = numberAt("weather_code", i);
            day.code = condition >= 0 && condition <= 99 ? int(condition) : -1;
            day.rain = chance(i);
            r.weather.days.push_back(day);
            previous = stamp;
        }
    }
    r.error.clear();
    return r;
}

void WeatherCache::accept(WeatherData result, Tick utc) {
    attempted = utc;
    if (result.fetched) {
        data = std::move(result);
        data.fetched = utc;
    } else if (data.fetched && utc >= data.fetched + 24 * hour) {
        data = {};
    }
}

bool WeatherCache::save(const wstring& path, const Place& place) const {
    picojson::object obj;
    obj["location"] = Json(json::utf8(format(L"%.4f,%.4f", place.lat, place.lon)));
    obj["attempted"] = Json(double(attempted));
    obj["fetched"] = Json(double(data.fetched));
    obj["response"] = Json(data.source);
    return json::saveObject(path, obj);
}

bool WeatherCache::load(const wstring& path, const Place& place, Tick utc) {
    Json obj;
    if (!json::loadObject(path, obj) ||
        json::str(obj, "location") != format(L"%.4f,%.4f", place.lat, place.lon)) return false;
    auto tried = json::num(obj, "attempted", 0), received = json::num(obj, "fetched", 0);
    if (tried <= 0 || tried > utc || utc - tried >= 24 * hour || received < 0 || received > tried)
        return false;
    auto& response = obj.get("response");
    WeatherData restored;
    if (received > 0 && utc - received < 24 * hour) {
        if (!response.is<string>()) return false;
        restored = parseWeather(response.get<string>()).weather;
        if (!restored.fetched) return false;
        restored.fetched = Tick(received);
    }
    data = std::move(restored);
    attempted = Tick(tried);
    return true;
}

void applyWeather(Sample& out, const WeatherData& data, const Config& c, Tick utc) {
    auto& r = out[Weather];
    r = {};
    out.week.clear();
    out.cachedWeek = false;
    out.weatherCode = -1;
    if (!c.wantsWeather() || !data.fetched || utc < data.fetched) return;
    const auto age = utc - data.fetched;
    if (c.on(Weekly) && age < 24 * WeatherCache::hour) {
        out.week = data.days;
        out.cachedWeek = age >= WeatherCache::hour;
    }
    if (!c.on(Weather) || age >= 2 * WeatherCache::hour) return;
    r.title = L"WEATHER";
    r.shortName = L"WX";
    out.weatherCode = data.currentCode;
    r.value = c.degrees(data.temp);
    r.digits = std::to_wstring(int(r.value));
    r.unit = c.temperatureUnit();
    r.detail = data.sky;
    if (age >= WeatherCache::hour) r.detail = format(c.tr(L"OLD %llum"), age / 60);
    r.note = format(L"%d° / %d°", c.degrees(data.low), c.degrees(data.high));
    if (data.rain >= 0) r.note += format(L"   %d%%", data.rain);
}

} // namespace hud
