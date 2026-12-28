#include "qt_http_client.hpp"
#include "qt_util.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace hud::qt {
namespace {
unsigned parseRetryAfter(const QByteArray& value) {
    const QByteArray trimmed = value.trimmed();
    if (trimmed.isEmpty()) return 0;
    bool ok = false;
    const uint seconds = trimmed.toUInt(&ok);
    if (ok) return seconds;
    QDateTime when = QDateTime::fromString(QString::fromLatin1(trimmed), Qt::RFC2822Date);
    if (!when.isValid()) {
        when = QDateTime::fromString(QString::fromLatin1(trimmed),
                                     QStringLiteral("ddd, dd MMM yyyy HH:mm:ss 'GMT'"));
        if (when.isValid()) when.setTimeZone(QTimeZone::UTC);
    }
    if (!when.isValid()) return 0;
    const qint64 diff = QDateTime::currentDateTimeUtc().secsTo(when.toUTC());
    return diff > 0 ? unsigned(std::min<qint64>(diff, 0xffffffffu)) : 0u;
}
} // namespace

HttpResponse QtHttpClient::fetch(const HttpRequest& request) {
    HttpResponse out;
    const QUrl url(QString::fromStdWString(request.url));
    if (!url.isValid() ||
        (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) {
        out.error = L"Invalid URL";
        return out;
    }

    QNetworkAccessManager manager;
    QNetworkRequest net(url);
    if (!request.userAgent.empty()) {
        net.setHeader(QNetworkRequest::UserAgentHeader, QString::fromStdWString(request.userAgent));
    }
    for (const auto& header : request.headers) {
        net.setRawHeader(toQString(header.first).toUtf8(), toQString(header.second).toUtf8());
    }
    net.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     request.followRedirects ? QNetworkRequest::NoLessSafeRedirectPolicy
                                             : QNetworkRequest::ManualRedirectPolicy);
    if (request.followRedirects) net.setMaximumRedirectsAllowed(5);

    const int timeoutMs = int(std::max<uint32_t>(1, request.timeoutMs));
    QNetworkReply* reply = nullptr;
    const QByteArray method = toQString(request.method).toUtf8().toUpper();
    if (method == QByteArrayLiteral("GET") && request.body.empty()) {
        reply = manager.get(net);
    } else if (method == QByteArrayLiteral("POST")) {
        reply = manager.post(net, QByteArray::fromStdString(request.body));
    } else {
        reply = manager.sendCustomRequest(net, method, QByteArray::fromStdString(request.body));
    }
    if (!reply) {
        out.error = L"Could not start request";
        return out;
    }

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    timer.setInterval(timeoutMs);
    bool timedOut = false;
    bool tooLarge = false;
    QByteArray body;

    auto drain = [&]() {
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty()) return;
        if (request.maxBytes && body.size() + chunk.size() > qsizetype(request.maxBytes)) {
            tooLarge = true;
            reply->abort();
            return;
        }
        body.append(chunk);
    };
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
        drain();
        if (!tooLarge) timer.start();
    });
    QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, [&]() { timer.start(); });
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        reply->abort();
        loop.quit();
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start();
    if (reply->isFinished()) loop.quit();
    else loop.exec();

    // Drain anything that arrived in the same event-loop turn as finished.
    if (!timedOut && !tooLarge) drain();

    out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    out.body.assign(body.constData(), size_t(body.size()));
    out.contentType = toWString(reply->header(QNetworkRequest::ContentTypeHeader).toString());
    out.retryAfterSeconds = parseRetryAfter(reply->rawHeader("Retry-After"));
    if (tooLarge) out.error = L"Response too large";
    else if (timedOut) out.error = L"Request timed out";
    else if (out.status == 0 && reply->error() != QNetworkReply::NoError) {
        out.error = toWString(reply->errorString());
    }
    reply->deleteLater();
    QCoreApplication::sendPostedEvents(reply, QEvent::DeferredDelete);
    return out;
}

} // namespace hud::qt
