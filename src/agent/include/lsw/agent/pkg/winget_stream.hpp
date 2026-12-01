#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lsw::agent::pkg {
// Reads what winget writes to a pseudo console. The pseudo console sends a screen, not a stream:
// it repaints only the cells that changed and moves the cursor around to do it. So this keeps a
// small terminal screen (cursor moves, erases, carriage returns, backspaces), hands the lines the
// cursor has left to the item's log (without spinners and progress bars), and picks the download
// progress and the phase out of the screen.
class WingetStream {
public:
    enum class Phase { Starting, Downloading, Installing };

    explicit WingetStream(std::string id);

    // The lines this chunk finished, each ending in '\n', for the log.
    [[nodiscard]] std::string feed(std::string_view bytes);
    // The unfinished last line, for the log, once the process has ended.
    [[nodiscard]] std::string finish();

    [[nodiscard]] Phase phase() const noexcept { return phase_; }
    [[nodiscard]] std::optional<std::uint64_t> bytes() const noexcept { return bytes_; }
    [[nodiscard]] std::optional<std::uint64_t> total_bytes() const noexcept { return total_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] const std::string& version() const noexcept { return version_; }

    // Whether the phase, the progress or the name changed since the last call.
    [[nodiscard]] bool take_changed() noexcept;

    [[nodiscard]] static bool noise(std::string_view line);
    [[nodiscard]] static std::optional<std::pair<std::uint64_t, std::uint64_t>>
    progress(std::string_view line);

private:
    enum class Vt { Text, Escape, Csi, Osc, OscEscape, Intermediate };

    static constexpr std::size_t kWidth = 200;
    static constexpr std::size_t kHeight = 50;

    void codepoint(char32_t c);
    void control(char c);
    void csi(char final_byte);
    void line_feed();
    [[nodiscard]] std::u32string& row();
    void emit_rows_above_cursor();
    [[nodiscard]] std::string emit(std::size_t index);
    void look_at(const std::string& line, bool finished);

    std::string id_;
    Vt vt_ = Vt::Text;
    std::string params_;
    std::string pending_utf8_;
    std::vector<std::u32string> rows_{std::u32string{}};
    std::size_t top_ = 0;
    std::size_t cursor_row_ = 0;
    std::size_t cursor_col_ = 0;
    std::size_t emitted_ = 0;
    std::string out_;

    Phase phase_ = Phase::Starting;
    std::optional<std::uint64_t> bytes_;
    std::optional<std::uint64_t> total_;
    std::string name_;
    std::string version_;
    bool changed_ = false;
};

}
