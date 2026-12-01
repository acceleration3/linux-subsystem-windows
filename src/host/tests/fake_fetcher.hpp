#pragma once

#include "lsw/host/services/winget/web_fetcher.hpp"

#include <QFile>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>

// Answers GETs from a table instead of the network: an unknown URL gets no answer at all, as
// with no network. Records what was asked, with the headers.
class FakeFetcher final : public lsw::host::services::winget::WebFetcher {
public:
    struct Asked {
        QString url;
        Headers headers;
    };

    void answer(const QString& url, Response response) { table_.insert(url, std::move(response)); }

    void answer_file(const QString& url, const QString& path) {
        QFile file(path);
        Response response;
        if (file.open(QIODevice::ReadOnly)) {
            response.status = 200;
            response.body = file.readAll();
        }
        table_.insert(url, response);
    }

    void forget(const QString& url) { table_.remove(url); }

    void get(const QUrl& url, const Headers& headers, QObject* context, Done done) override {
        const QString key = url.toString();
        asked_.push_back({key, headers});
        Response response;
        if (const auto it = table_.constFind(key); it != table_.constEnd()) {
            response = *it;
        } else {
            response.error = QStringLiteral("no network in tests");
        }
        QPointer<QObject> guard(context);
        QMetaObject::invokeMethod(
            context,
            [guard, done = std::move(done), response] {
                if (!guard.isNull()) {
                    done(response);
                }
            },
            Qt::QueuedConnection);
    }

    [[nodiscard]] const QVector<Asked>& asked() const { return asked_; }

    [[nodiscard]] int count(const QString& needle) const {
        int n = 0;
        for (const auto& a : asked_) {
            n += a.url.contains(needle) ? 1 : 0;
        }
        return n;
    }

    void clear_asked() { asked_.clear(); }

private:
    QHash<QString, Response> table_;
    QVector<Asked> asked_;
};
