#include "lsw/host/services/winget/web_fetcher.hpp"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace lsw::host::services::winget {

NetworkFetcher::NetworkFetcher(std::chrono::milliseconds timeout) : timeout_(timeout) {}

NetworkFetcher::~NetworkFetcher() {
    delete manager_.data();
}

QNetworkAccessManager* NetworkFetcher::manager() {
    if (manager_.isNull()) {
        manager_ = new QNetworkAccessManager;
    }
    return manager_.data();
}

void NetworkFetcher::get(const QUrl& url, const Headers& headers, QObject* context, Done done) {
    QNetworkRequest request(url);
    request.setTransferTimeout(static_cast<int>(timeout_.count()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LSW"));
    // One connection per host carries every request at once (Qt's default; said here because
    // the logos rely on it: HTTP/1.1 would hold them to six connections).
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, true);
    for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
        request.setRawHeader(it.key(), it.value());
    }
    QNetworkReply* reply = manager()->get(request);
    QObject::connect(reply, &QNetworkReply::finished, context, [reply, done = std::move(done)] {
        Response response;
        response.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError && response.status == 0) {
            response.error = reply->errorString();
        }
        response.body = reply->readAll();
        response.http2 = reply->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool();
        for (const auto& [name, value] : reply->rawHeaderPairs()) {
            response.headers.insert(name.toLower(), value);
        }
        reply->deleteLater();
        done(response);
    });
    // A context that goes away first leaves the reply to finish on its own.
    QObject::connect(context, &QObject::destroyed, reply, [reply] {
        reply->abort();
        reply->deleteLater();
    });
}

}  // namespace lsw::host::services::winget
