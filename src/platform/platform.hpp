#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hud {

struct HttpResponse {
    int status = 0;
    std::string body;
    std::wstring contentType;
    std::wstring error;
    bool ok() const { return status >= 200 && status < 300 && error.empty(); }
};

struct HttpRequest {
    std::wstring url;
    std::wstring method = L"GET";
    std::wstring userAgent;
    std::vector<std::pair<std::wstring, std::wstring>> headers;
    std::string body;
    uint32_t timeoutMs = 15000;
    // WinHTTP fetches in this app explicitly set REDIRECT_POLICY_NEVER.
    bool followRedirects = false;
};

class HttpClient {
public:
    virtual ~HttpClient() = default;
    virtual HttpResponse fetch(const HttpRequest& request) = 0;
};

// Process-wide transport used by pure feed/scheduling code until M4 ports
// every fetch call site onto HttpClient. Non-owning pointer; caller keeps the
// client alive. Thread-safe for feed worker threads.
void setHttpClient(HttpClient* client);
HttpClient* httpClient();

class Clock {
public:
    virtual ~Clock() = default;
    virtual std::uint64_t nowMs() const = 0; // monotonic milliseconds
    virtual std::uint64_t unixSeconds() const = 0; // seconds since 1970-01-01 UTC
};

// Default monotonic + wall clock. Note hud's utcSeconds() uses FILETIME-epoch
// seconds (1601), so convert at boundaries via platform/time.hpp constants.
class SystemClock : public Clock {
public:
    std::uint64_t nowMs() const override {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    std::uint64_t unixSeconds() const override {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
    }
};

class Paths {
public:
    virtual ~Paths() = default;
    virtual std::wstring configDir() const = 0;
    virtual std::wstring dataDir() const = 0;
    virtual std::wstring cacheDir() const = 0;
};

struct SystemSample {
    std::optional<double> cpuPercent;
    std::optional<double> memoryPercent;
    std::optional<double> downloadBps;
    std::optional<double> uploadBps;
    std::optional<double> uptimeSeconds;
};

class SystemInfoProvider {
public:
    virtual ~SystemInfoProvider() = default;
    virtual SystemSample sample() = 0;
};

struct MediaState {
    bool available = false;
    bool playing = false;
    std::wstring title;
    std::wstring artist;
};

class MediaProvider {
public:
    virtual ~MediaProvider() = default;
    virtual MediaState state() = 0;
};

} // namespace hud
