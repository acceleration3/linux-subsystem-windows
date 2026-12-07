#pragma once

#include "lsw/host/services/automation/automation.hpp"
#include "lsw/host/services/automation/outcome.hpp"
#include "lsw/host/services/automation/qmp_input.hpp"

#include <QString>
#include <QStringList>
#include <QVector>
#include <chrono>
#include <cstdint>
#include <optional>

namespace lsw::host::services::automation {

// Keys and text for the guest. Key presses always go through QEMU's virtual keyboard, so they
// work wherever the guest is; text goes through the agent, which types any character, and
// through key presses where the agent cannot type.
class Keyboard {
public:
    struct Timing {
        std::chrono::milliseconds hold{40};
        std::chrono::milliseconds delay{40};
        int repeat = 1;
    };

    enum class Via : std::uint8_t { Auto, Agent, Keys };

    static constexpr std::chrono::milliseconds kKeyCharDelay{15};
    static constexpr std::chrono::milliseconds kLeastKeyCharDelay{5};
    // The longest the agent types in one type_text: characters times their delay.
    static constexpr std::chrono::milliseconds kAgentTypingBudget{6000};

    explicit Keyboard(Automation& automation) : automation_(automation), input_(automation.qmp()) {}

    // detail: keys (each chord as qcodes joined by +), repeat.
    [[nodiscard]] Outcome press(const QVector<QStringList>& chords, const Timing& timing);

    // detail: via (agent or keys), sent; with keys, skipped (the characters a US keyboard cannot
    // type) and fallback (why the agent did not type it), when there are any.
    [[nodiscard]] Outcome type(const QString& text, Via via,
                               std::optional<std::chrono::milliseconds> char_delay,
                               std::optional<std::chrono::milliseconds> timeout);

    // text in pieces the agent types each within kAgentTypingBudget at char_delay.
    [[nodiscard]] static QStringList parts(const QString& text,
                                           std::chrono::milliseconds char_delay);

private:
    [[nodiscard]] Outcome type_with_keys(const QString& text, std::chrono::milliseconds char_delay);

    Automation& automation_;
    QmpInput input_;
};

}  // namespace lsw::host::services::automation
