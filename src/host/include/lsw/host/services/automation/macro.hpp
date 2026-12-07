#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <chrono>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::services::automation {

// A macro: steps run one after the other, each an action of ActionSpecs with its fields plus how
// the step runs (timeout_ms, retries, retry_delay_ms, delay_after_ms, as, stop_on_error,
// screenshot_on_error, comment). It is a JSON list of steps, or {"steps": [...]} with
// stop_on_error, screenshot_on_error and output_dir for all of them. parse() checks the whole of
// it before anything runs.
class Macro {
public:
    struct Step {
        int index = 0;
        QString action;
        nlohmann::json args = nlohmann::json::object();
        std::optional<std::chrono::milliseconds> timeout;
        int retries = 0;
        std::chrono::milliseconds retry_delay{500};
        std::chrono::milliseconds delay_after{0};
        QString as;
        std::optional<bool> stop_on_error;
        std::optional<bool> screenshot_on_error;
    };

    QVector<Step> steps;
    bool stop_on_error = true;
    bool screenshot_on_error = false;
    QString output_dir;

    // error names the step (from 1) and the field.
    [[nodiscard]] static std::optional<Macro> parse(const nlohmann::json& document, QString* error);

    // The fields every step takes besides its action's.
    [[nodiscard]] static const QStringList& step_fields();

    // How to write a macro, then every action: run_macro's description and `lsw-manager auto
    // actions`.
    [[nodiscard]] static QString reference();
};

}  // namespace lsw::host::services::automation
