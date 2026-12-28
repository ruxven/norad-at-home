#include "../instruments.hpp"
#include "platform.hpp"
#include <atomic>

namespace hud {

static std::atomic<HttpClient*> g_httpClient{nullptr};

void setHttpClient(HttpClient* client) {
    g_httpClient.store(client, std::memory_order_release);
}

HttpClient* httpClient() {
    return g_httpClient.load(std::memory_order_acquire);
}

#if !defined(_WIN32) || defined(NORAD_QT_HTTP_FALLBACK)
namespace {
constexpr const wchar_t* defaultUserAgent =
    L"norad-at-home/1.11 (https://github.com/ChrisToumanian/norad-at-home)";

std::string fetchHttps(const wchar_t* host, const std::wstring& path,
                       size_t cap, uint32_t timeoutMs) {
    HttpClient* client = httpClient();
    if (!client) return {};
    HttpRequest req;
    req.url = L"https://";
    req.url += host;
    req.url += path;
    req.method = L"GET";
    req.userAgent = defaultUserAgent;
    req.timeoutMs = timeoutMs;
    req.followRedirects = false;
    try {
        const auto response = client->fetch(req);
        if (!response.ok() || response.body.size() > cap) return {};
        return response.body;
    } catch (...) {
        return {};
    }
}
} // namespace

// Same provider caps and timeout buckets as data.cpp's WinHTTP downloadFeed
// (see src/data.cpp). Actual network transport is injected via setHttpClient()
// (Qt QNetworkAccessManager backend lands in M2/M4).
string downloadFeed(const wchar_t* host, const wstring& path) {
    if (!wcscmp(host, L"news.google.com"))
        return fetchHttps(host, path, 1024 * 1024, 2200);
    if (path == L"/feed/" || path == L"/news/local-news/feed/" ||
        path == L"/local/rss2.0.xml" || path == L"/news/local-news.rss")
        return fetchHttps(host, path, 768 * 1024, 2200);
    const bool fire = !wcscmp(host, L"firms.modaps.eosdis.nasa.gov");
    const size_t cap = ((fire || !wcscmp(host, L"api.weather.gov")) ? 16u : 4u) * 1024u * 1024u;
    return fetchHttps(host, path, cap, 10000);
}

string fetchOrbits() {
    return fetchHttps(L"celestrak.org",
                      L"/NORAD/elements/gp.php?GROUP=active&FORMAT=csv",
                      8 * 1024 * 1024, 6000);
}
#endif

} // namespace hud
