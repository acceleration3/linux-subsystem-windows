#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <chrono>
#include <functional>

class QNetworkAccessManager;

namespace lsw::host::services::winget {

// An HTTP GET for the winget catalog and the logos. The network one is the real thing; tests
// put a table of canned answers in its place so they never touch the network.
class WebFetcher {
public:
    struct Response {
        // 0 when no answer came (no network, a timeout); the HTTP status otherwise.
        int status = 0;
        QByteArray body;
        QString error;
        // Lower-case header names.
        QHash<QByteArray, QByteArray> headers;
        // The answer came over HTTP/2.
        bool http2 = false;

        [[nodiscard]] bool ok() const noexcept { return status == 200; }
    };

    using Headers = QHash<QByteArray, QByteArray>;
    using Done = std::function<void(const Response&)>;

    WebFetcher() = default;
    virtual ~WebFetcher() = default;
    WebFetcher(const WebFetcher&) = delete;
    WebFetcher& operator=(const WebFetcher&) = delete;

    // Calls done on context's thread, unless context is gone by then.
    virtual void get(const QUrl& url, const Headers& headers, QObject* context, Done done) = 0;
};

class NetworkFetcher final : public WebFetcher {
public:
    explicit NetworkFetcher(std::chrono::milliseconds timeout = std::chrono::seconds(60));
    ~NetworkFetcher() override;

    void get(const QUrl& url, const Headers& headers, QObject* context, Done done) override;

private:
    QNetworkAccessManager* manager();

    std::chrono::milliseconds timeout_;
    QPointer<QNetworkAccessManager> manager_;
};

}  // namespace lsw::host::services::winget
