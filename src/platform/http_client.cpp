#include "../instruments.hpp"
#include "../map-search.hpp"
#include "../parsers.hpp"
#include "platform.hpp"
#include "platform/strings.hpp"
#include "platform/time.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <mutex>

namespace hud {

static std::atomic<HttpClient*> g_httpClient{nullptr};

void setHttpClient(HttpClient* client) {
    g_httpClient.store(client, std::memory_order_release);
}

HttpClient* httpClient() {
    return g_httpClient.load(std::memory_order_acquire);
}

// On Windows the legacy full core uses data.cpp's WinHTTP transport. The
// platform-neutral (Linux and Qt shell) builds use HttpClient here.
#if !defined(_WIN32) || defined(NORAD_NEUTRAL_HTTP)
namespace {
constexpr const wchar_t* defaultUserAgent =
    L"norad-at-home/1.11 (https://github.com/ChrisToumanian/norad-at-home)";


// Fixed HTTPS endpoints only. Never block the tray thread or allow a redirect
// to send a location to a different service. Mirrors data.cpp's WinHTTP
// transport: provider backoff, per-minute AIS vessel slots, POST for trains,
// compressed responses (QNetworkAccessManager negotiates gzip/deflate),
// Retry-After on 429/503 and conservative body limits.
string download(const wchar_t* host, const wstring& path, bool schedule = false,
                unsigned* retrySeconds = nullptr, size_t cap = 0, bool quick = false) {
    const bool orbit = !wcscmp(host, L"celestrak.org");
    const bool marine = !wcscmp(host, L"ais.openwaters.io");
    static std::mutex gate;
    static std::map<wstring, Tick> blocked;
    static std::array<Tick, 19> vesselCalls{};
    {
        std::lock_guard<std::mutex> lock(gate);
        const auto now = utcSeconds();
        if (auto until = blocked[host]; until > now) {
            if (retrySeconds) *retrySeconds = unsigned(until - now);
            return {};
        }
        if (marine && path.rfind(L"/v1/vessels?", 0) == 0) {
            auto slot = std::min_element(vesselCalls.begin(), vesselCalls.end());
            if (now < *slot + 60) return {};
            *slot = now;
        }
    }
    const size_t limit = cap ? cap : orbit ? 8u * 1024u * 1024u
                       : marine ? 4u * 1024u * 1024u
                       : schedule ? 3u * 1024u * 1024u
                       : retrySeconds ? 1024u * 1024u : 262144u;
    const bool slow = cap && (!wcscmp(host, L"www.adsb.lol") ||
                              !wcscmp(host, L"ssd-api.jpl.nasa.gov") ||
                              !wcscmp(host, L"api.ioda.inetintel.cc.gatech.edu"));
    const uint32_t timeoutMs = quick ? 2200u
                              : schedule ? 45000u
                              : slow ? 35000u
                              : cap ? 10000u : 6000u;

    HttpClient* client = httpClient();
    if (!client) return {};
    HttpRequest req;
    req.url = L"https://";
    req.url += host;
    req.url += path;
    req.userAgent = defaultUserAgent;
    req.timeoutMs = timeoutMs;
    req.followRedirects = false;
    req.maxBytes = limit;
    const bool trains = !wcscmp(host, L"rata.digitraffic.fi") &&
                        path == L"/api/v2/graphql/graphql";
    if (trains) {
        req.method = L"POST";
        req.headers.push_back({L"Content-Type", L"application/json"});
        req.headers.push_back({L"Digitraffic-User", L"ZIPFX/NORAD-at-home"});
        req.body.assign(railQuery, sizeof(railQuery) - 1);
    }
    HttpResponse response;
    try {
        response = client->fetch(req);
    } catch (...) {
        return {};
    }
    if (response.status == 429 || response.status == 503) {
        unsigned delay = response.retryAfterSeconds;
        if (response.status == 429 || delay) {
            delay = std::max<unsigned>(response.status == 429 ? 300u : 1u, delay);
            if (retrySeconds) *retrySeconds = delay;
            std::lock_guard<std::mutex> lock(gate);
            blocked[host] = std::max(blocked[host], utcSeconds() + delay);
        }
    }
    if (response.status != 200 || !response.error.empty() || response.body.size() > limit)
        return {};
    return response.body;
}

wstring placePath(const wstring& city, Language language, unsigned count) {
    wstring url = L"/v1/search?count=" + std::to_wstring(count) +
                  L"&language=" + locales[size_t(language)].code + L"&name=";
    for (unsigned char ch : utf8FromWide(city)) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-') url += wchar_t(ch);
        else url += format(L"%%%02X", unsigned(ch));
    }
    return url;
}
} // namespace

string downloadFeed(const wchar_t* host, const wstring& path) {
    if (!wcscmp(host, L"news.google.com"))
        return download(host, path, false, nullptr, 1024 * 1024, true);
    if (path == L"/feed/" || path == L"/news/local-news/feed/" ||
        path == L"/local/rss2.0.xml" || path == L"/news/local-news.rss")
        return download(host, path, false, nullptr, 768 * 1024, true);
    const bool fire = !wcscmp(host, L"firms.modaps.eosdis.nasa.gov");
    const size_t cap = ((fire || !wcscmp(host, L"api.weather.gov")) ? 16u : 4u) * 1024u * 1024u;
    return download(host, path, false, nullptr, cap);
}

string wikiData(const wstring& path, unsigned& retry) {
    return download(L"www.wikidata.org", path, false, &retry, 3 * 1024 * 1024, true);
}

string downloadLookup(const wchar_t* host, const wstring& path, unsigned& retry) {
    return download(host, path, false, &retry, 1024 * 1024);
}

string terrainData(int z, int x, int y, unsigned& retry) {
    auto path = format(L"/elevation-tiles-prod/terrarium/%d/%d/%d.png", z, x, y);
    return download(L"s3.amazonaws.com", path, false, &retry, 512 * 1024, true);
}

string streetData(const wstring& path, unsigned& retry) {
    return download(L"tiles.openfreemap.org", path, false, &retry, 3 * 1024 * 1024, true);
}

wstring fetchAddress(bool ipv6) {
    return parseAddress(download(ipv6 ? L"api6.ipify.org" : L"api.ipify.org", L"/"), ipv6);
}

std::string fetchOrbits() {
    return download(L"celestrak.org",
                    L"/NORAD/elements/gp.php?GROUP=active&FORMAT=csv");
}

string search::requestData(Metric type, const wstring& path, unsigned& retry) {
    return download(type == Aircraft ? L"api.adsb.lol" : L"ais.openwaters.io",
                    path, false, &retry, 524288, true);
}

AircraftFeed search::flightPositions(const string& body, const Place& center) {
    return readAircraft(body, true, maxDensity, &center);
}

AircraftFeed fetchAircraft(Place center, bool regional) {
    return fetchMapAircraft(center, regional, 0);
}

AircraftFeed fetchMapAircraft(Place center, bool regional, int density) {
    if (!center.valid()) return {};
    // Widen an existing request rather than making a second API call.
    double miles = flightRadius(regional, density);
    auto path = format(L"/v2/point/%.4f/%.4f/%d", center.lat, center.lon,
                       int(std::ceil(miles / 1.150779448)));
    unsigned delay = 0;
    auto feed = parseAircraft(download(L"api.adsb.lol", path, false, &delay,
                                      density ? 4u * 1024u * 1024u : 0),
                              regional, density);
    feed.retrySeconds = delay;
    return feed;
}

MarineFeed search::vesselPositions(const string& body, const Place& center, Tick utc) {
    return readMarine(body, center, utc, nullptr, 50, 12438, true);
}

MarineFeed fetchMarine(Place center) {
    return fetchMapMarine(center, mapFeedLimit);
}

MarineFeed fetchMapMarine(Place center, size_t capacity, int radius) {
    MarineFeed all;
    for (const auto& path : marineQueries(center, radius)) {
        unsigned retry = 0;
        auto body = download(L"ais.openwaters.io", path, false, &retry);
        if (body.empty()) {
            MarineFeed failed;
            failed.retrySeconds = retry;
            return failed;
        }
        auto part = readMarine(body, center, utcSeconds(), nullptr, capacity, radius);
        if (!part.ok) return {};
        if (!all.ok) all = std::move(part);
        else {
            for (auto& ship : part.mapShips) all.include(ship, capacity);
            for (auto& ship : part.mapMoving) all.include(ship, capacity);
        }
    }
    return all;
}

LaunchFeed fetchLaunches(bool development) {
    // One anonymous global schedule page. No user location is sent to LL2.
    auto host = development ? L"lldev.thespacedevs.com" : L"ll.thespacedevs.com";
    return parseLaunches(download(host,
        L"/2.3.0/launches/upcoming/?mode=normal&format=json&limit=100&ordering=net&hide_recent_previous=true",
        true));
}

search::Reply search::cities(const wstring& query, Language language) {
    if (query.empty()) return {};
    unsigned retry = 0;
    auto body = download(L"geocoding-api.open-meteo.com",
                         placePath(query, language, 40), false, &retry, 262144, true);
    auto reply = decodeCities(body, query);
    reply.retry = retry;
    return reply;
}

Report searchPlaces(wstring city, Language language) {
    auto body = download(L"geocoding-api.open-meteo.com",
                         placePath(city, language, 10));
    if (body.empty()) return {{}, {}, L"Search failed. Check your internet connection."};
    return parsePlaces(body);
}

Report forecast(Place p) {
    wstring path = format(L"/v1/forecast?latitude=%.4f&longitude=%.4f", p.lat, p.lon);
    path += L"&current=temperature_2m,weather_code&daily=weather_code,temperature_2m_min,"
            L"temperature_2m_max,precipitation_probability_max&timezone=auto&forecast_days=7";
    return parseWeather(download(L"api.open-meteo.com", path));
}
#endif

} // namespace hud
