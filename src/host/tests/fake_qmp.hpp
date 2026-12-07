#pragma once

#include "lsw/host/services/automation/qmp_channel.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <functional>
#include <mutex>
#include <vector>

// QEMU's monitor for tests: records each command and answers with handler, or as a running VM
// that takes everything.
class FakeQmp final : public lsw::host::services::automation::QmpChannel {
public:
    using Handler = std::function<Answer(const QJsonObject& command)>;

    Answer execute(const QJsonObject& command) override {
        Handler handler;
        {
            const std::lock_guard lock{mutex_};
            commands_.push_back(command);
            handler = handler_;
        }
        if (handler) {
            return handler(command);
        }
        Answer answer;
        answer.state = off_ ? Answer::State::Off : Answer::State::Done;
        answer.error = off_ ? QStringLiteral("the VM is off") : QString{};
        return answer;
    }

    void on(Handler handler) {
        const std::lock_guard lock{mutex_};
        handler_ = std::move(handler);
    }

    void set_off(bool off) { off_ = off; }

    void clear() {
        const std::lock_guard lock{mutex_};
        commands_.clear();
    }

    [[nodiscard]] std::vector<QJsonObject> commands() const {
        const std::lock_guard lock{mutex_};
        return commands_;
    }

    // Each input-send-event as one line: +key and -key for keys and buttons down and up, x=N and
    // y=N for tablet moves.
    [[nodiscard]] QStringList events() const {
        QStringList lines;
        for (const auto& command : commands()) {
            if (command.value(QStringLiteral("execute")).toString() !=
                QLatin1String("input-send-event")) {
                continue;
            }
            QStringList words;
            const auto events = command.value(QStringLiteral("arguments"))
                                    .toObject()
                                    .value(QStringLiteral("events"))
                                    .toArray();
            for (const auto& value : events) {
                const auto event = value.toObject();
                const auto data = event.value(QStringLiteral("data")).toObject();
                const QString type = event.value(QStringLiteral("type")).toString();
                const QString sign = data.value(QStringLiteral("down")).toBool()
                                         ? QStringLiteral("+")
                                         : QStringLiteral("-");
                if (type == QLatin1String("key")) {
                    words << sign + data.value(QStringLiteral("key"))
                                        .toObject()
                                        .value(QStringLiteral("data"))
                                        .toString();
                } else if (type == QLatin1String("btn")) {
                    words << sign + data.value(QStringLiteral("button")).toString();
                } else {
                    words << QStringLiteral("%1=%2")
                                 .arg(data.value(QStringLiteral("axis")).toString())
                                 .arg(data.value(QStringLiteral("value")).toInt());
                }
            }
            lines << words.join(QLatin1Char(' '));
        }
        return lines;
    }

private:
    mutable std::mutex mutex_;
    std::vector<QJsonObject> commands_;
    Handler handler_;
    bool off_ = false;
};
