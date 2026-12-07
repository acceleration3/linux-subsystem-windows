#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>
#include <cstdio>
#include <nlohmann/json_fwd.hpp>

namespace lsw::host::cli {

enum class ExitCode : std::uint8_t {
    Done = 0,
    Failed = 1,
    Usage = 2,
    NoMatch = 3,
    Offline = 4,
};

// What every area prints through: results to stdout (plain text, or one JSON document with
// --json), progress and errors to stderr. Tables are aligned when stdout is a terminal and
// tab-separated, without header or footer, when it is not.
class Output {
public:
    enum class Tone : std::uint8_t { Plain, Faint, Ok, Warn, Bad, Info, Bold };

    Output(std::FILE* out, std::FILE* err, bool json);

    [[nodiscard]] static Output standard(bool json);

    [[nodiscard]] bool json() const noexcept { return json_; }

    [[nodiscard]] bool out_is_tty() const noexcept { return out_tty_; }

    [[nodiscard]] bool err_is_tty() const noexcept { return err_tty_; }

    void force_tty(bool out_tty, bool err_tty);

    void table(const QStringList& headers, const QVector<QStringList>& rows,
               const QString& foot = {});
    void line(const QString& text, Tone tone = Tone::Plain);
    void document(const nlohmann::json& body);
    void raw(const QString& text);
    void binary(const QByteArray& bytes);

    void progress(const QString& text);
    void progress_done();
    void note(const QString& text);
    void error(const QString& text, const QString& hint = {});

    [[nodiscard]] QString paint(const QString& text, Tone tone, bool tty) const;

private:
    void write(std::FILE* stream, const QString& text);

    std::FILE* out_;
    std::FILE* err_;
    bool json_;
    bool out_tty_ = false;
    bool err_tty_ = false;
    bool color_ = false;
    bool progress_open_ = false;
};

}  // namespace lsw::host::cli
