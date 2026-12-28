#pragma once

#include "platform/platform.hpp"

namespace hud::qt {

// Blocking HttpClient transport backed by QNetworkAccessManager. fetch() runs
// its own event loop so sync feed workers (std::async) can use it safely; each
// call owns its manager on the calling thread.
class QtHttpClient final : public HttpClient {
public:
    HttpResponse fetch(const HttpRequest& request) override;
};

} // namespace hud::qt
