#pragma once

#include "lsw/host/services/automation/actions.hpp"
#include "lsw/host/services/automation/macro.hpp"
#include "lsw/host/services/automation/outcome.hpp"

#include <QHash>
#include <QString>
#include <QVector>
#include <functional>
#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

// Runs a parsed macro through Actions: retries, delays, captures and screenshots on failure, as
// Macro::reference() tells.
class MacroRunner {
public:
    struct StepResult {
        int index = 0;
        QString action;
        Outcome::Failure failure = Outcome::Failure::None;
        QString error;
        qint64 ms = 0;
        int attempts = 0;
        nlohmann::json detail = nlohmann::json::object();
        QString screenshot;

        [[nodiscard]] bool ok() const noexcept { return failure == Outcome::Failure::None; }

        [[nodiscard]] nlohmann::json to_json() const;
    };

    struct Result {
        QVector<StepResult> steps;
        int skipped = 0;
        QString output_dir;
        qint64 ms = 0;

        [[nodiscard]] bool ok() const;

        // The first failed step's, None when all went well.
        [[nodiscard]] Outcome::Failure failure() const;

        [[nodiscard]] nlohmann::json to_json() const;
    };

    using Progress = std::function<void(const StepResult& step)>;

    explicit MacroRunner(Actions& actions) : actions_(actions) {}

    // progress hears each step as it ends.
    [[nodiscard]] Result run(const Macro& macro, const Progress& progress = {});

private:
    // args with each "$name" and "$name.field" replaced by what it names.
    [[nodiscard]] std::optional<nlohmann::json>
    substitute(const nlohmann::json& value, const std::string& key, QString* error) const;

    Actions& actions_;
    QHash<QString, nlohmann::json> captures_;
};

}  // namespace lsw::host::services::automation
