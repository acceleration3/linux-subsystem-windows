#include "lsw/host/services/automation/keyboard.hpp"

#include "lsw/host/services/automation/us_keyboard.hpp"
#include "lsw/linkproto/commands.hpp"
#include "lsw/linkproto/features.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

namespace {

using Failure = Outcome::Failure;
using nlohmann::json;
using namespace std::chrono_literals;

}  // namespace

Outcome Keyboard::press(const QVector<QStringList>& chords, const Timing& timing) {
    const auto lock = automation_.hold_input();
    json keys = json::array();
    for (const auto& chord : chords) {
        keys.push_back(chord.join(QLatin1Char('+')).toStdString());
    }
    for (int round = 0; round < timing.repeat; ++round) {
        for (const auto& chord : chords) {
            if (const auto down = input_.press(chord); !down.ok()) {
                return Automation::from_qmp(down);
            }
            Automation::pause(timing.hold);
            auto up = input_.release(chord);
            if (!up.ok()) {
                // Keys left down would stay down in the guest until something releases them.
                up = input_.release(chord);
            }
            if (!up.ok()) {
                return Automation::from_qmp(up);
            }
            Automation::pause(timing.delay);
        }
    }
    return Outcome::done({{"keys", std::move(keys)}, {"repeat", timing.repeat}});
}

Outcome Keyboard::type(const QString& text, Via via,
                       std::optional<std::chrono::milliseconds> char_delay,
                       std::optional<std::chrono::milliseconds> timeout) {
    const auto with_keys = [&](const QString& why) {
        Outcome typed =
            type_with_keys(text, std::max(char_delay.value_or(kKeyCharDelay), kLeastKeyCharDelay));
        if (typed.ok() && !why.isEmpty()) {
            typed.detail["fallback"] = why.toStdString();
        }
        return typed;
    };
    if (via == Via::Keys) {
        return with_keys({});
    }
    if (via == Via::Auto && !automation_.has(linkproto::feature::kTypeText)) {
        return with_keys(QStringLiteral("the agent cannot type: it does not answer, or it has "
                                        "no type_text"));
    }
    if (via == Via::Agent) {
        if (Outcome needed = automation_.need(linkproto::feature::kTypeText,
                                              QStringLiteral("typing through the agent"));
            !needed.ok()) {
            return needed;
        }
    }
    const auto delay = char_delay.value_or(0ms);
    Outcome typed;
    std::int64_t sent = 0;
    {
        const auto lock = automation_.hold_input();
        for (const QString& part : parts(text, delay)) {
            const auto budget = std::chrono::duration_cast<std::chrono::milliseconds>(
                (delay + 2ms) * part.size() + Automation::kCallTimeout);
            typed =
                automation_.call(linkproto::cmd::kTypeText,
                                 {{"text", part.toStdString()}, {"char_delay_ms", delay.count()}},
                                 timeout.value_or(budget));
            if (!typed.ok()) {
                break;
            }
            sent += typed.detail.value("sent", std::int64_t{0});
        }
    }
    if (typed.ok()) {
        return Outcome::done({{"via", "agent"}, {"sent", sent}});
    }
    // A refusal types nothing, so the keys do not type it twice; after a part went through they
    // would.
    if (via == Via::Auto && sent == 0 &&
        (typed.failure == Failure::Refused || typed.failure == Failure::Unreachable)) {
        return with_keys(QStringLiteral("the agent did not type it: %1").arg(typed.error));
    }
    typed.detail = {{"via", "agent"}, {"sent", sent}};
    return typed;
}

QStringList Keyboard::parts(const QString& text, std::chrono::milliseconds char_delay) {
    if (char_delay.count() <= 0) {
        return {text};
    }
    const auto most = std::max<qsizetype>(1, kAgentTypingBudget / char_delay);
    QStringList out;
    qsizetype begin = 0;
    while (begin < text.size()) {
        qsizetype end = std::min(text.size(), begin + most);
        // One character, or one line break, is never cut in two.
        if (end < text.size() && end - begin > 1 &&
            ((text[end - 1].isHighSurrogate() && text[end].isLowSurrogate()) ||
             (text[end - 1] == QLatin1Char('\r') && text[end] == QLatin1Char('\n')))) {
            --end;
        }
        out << text.mid(begin, end - begin);
        begin = end;
    }
    return out;
}

Outcome Keyboard::type_with_keys(const QString& text, std::chrono::milliseconds char_delay) {
    const UsKeyboard::Plan plan = UsKeyboard::plan(text);
    const auto lock = automation_.hold_input();
    int sent = 0;
    for (const auto& stroke : plan.strokes) {
        const QStringList keys = stroke.shift ? QStringList{QStringLiteral("shift"), stroke.qcode}
                                              : QStringList{stroke.qcode};
        if (const auto answer = input_.tap(keys); !answer.ok()) {
            Outcome failed = Automation::from_qmp(answer);
            failed.detail = {{"via", "keys"}, {"sent", sent}};
            return failed;
        }
        ++sent;
        Automation::pause(char_delay);
    }
    json detail = {{"via", "keys"}, {"sent", sent}};
    if (!plan.skipped.isEmpty()) {
        detail["skipped"] = plan.skipped.toStdString();
        detail["warning"] = QStringLiteral("a US keyboard cannot type %1, so it was left out")
                                .arg(plan.skipped)
                                .toStdString();
    }
    return Outcome::done(std::move(detail));
}

}  // namespace lsw::host::services::automation
