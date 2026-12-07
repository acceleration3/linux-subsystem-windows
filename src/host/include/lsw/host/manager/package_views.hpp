#pragma once

#include "lsw/host/services/package_packs.hpp"
#include "lsw/host/services/package_wire.hpp"
#include "lsw/host/services/packages_service.hpp"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QVBoxLayout;

namespace lsw::host::ui {
class FlowLayout;
class SegmentedControl;
class ToggleSwitch;
}  // namespace lsw::host::ui

namespace lsw::host::manager {

class CardGrid;
class CommandBox;
class LogoBook;
class PackageTile;
class SearchField;
class StateBox;

// The state a view shows instead of its content when Windows or winget can't answer.
// Returns false when the view's content can show.
bool show_unavailable(const services::PackagesService& service, bool running, StateBox* state,
                      QObject* receiver, const std::function<void()>& start,
                      const std::function<void()>& update, const std::function<void()>& bootstrap);

class PackageDetailsView final : public QWidget {
    Q_OBJECT
public:
    explicit PackageDetailsView(services::PackagesService& service, QWidget* parent = nullptr);

    void show_package(const QString& id, const QString& source = {});

    void set_logos(LogoBook* logos) { logos_ = logos; }

    [[nodiscard]] const QString& id() const noexcept { return id_; }

    [[nodiscard]] const std::optional<services::pkg::Details>& details() const noexcept {
        return details_;
    }

    [[nodiscard]] bool loading() const noexcept { return loading_; }

    // The build picker, when the package has builds of other languages or installers.
    [[nodiscard]] QComboBox* build_box() const noexcept { return build_box_; }

    [[nodiscard]] QString terminal_command() const;

Q_SIGNALS:
    void back_requested();
    void category_requested(const QString& category);
    void activity_requested();

private:
    void render();
    void load(bool versions);
    void install();

    services::PackagesService& service_;
    LogoBook* logos_ = nullptr;
    QString id_;
    QString source_;
    std::optional<services::pkg::Details> details_;
    bool loading_ = false;
    bool all_versions_ = false;
    QString chosen_version_;
    QString error_;
    QVBoxLayout* root_ = nullptr;
    QWidget* body_ = nullptr;
    QLabel* crumb_ = nullptr;
    QComboBox* build_box_ = nullptr;
};

// Installed lists what Windows has (All, Pinned, Not from winget) to uninstall or pin; Updates
// lists only what has an update, to update or hold back. Each keeps its own filter, selection and
// actions, and neither leads to the other.
class PackagesInstalledView final : public QWidget {
    Q_OBJECT
public:
    enum class Kind : std::uint8_t { Installed, Updates };

    PackagesInstalledView(services::PackagesService& service, Kind kind,
                          QWidget* parent = nullptr);

    [[nodiscard]] Kind kind() const noexcept { return kind_; }

    // Installed's filter: All, Pinned or Not from winget. Updates always shows the updates.
    void set_shown(services::PackagesService::Shown shown);

    [[nodiscard]] services::PackagesService::Shown shown() const noexcept { return shown_; }

    void set_guest_running(bool running);
    [[nodiscard]] QStringList selected() const;
    void select(const QStringList& ids);

    [[nodiscard]] QTableWidget* table() const noexcept { return table_; }

    void export_as_pack();

Q_SIGNALS:
    void details_requested(const QString& id);
    void activity_requested();
    void start_requested();
    void update_requested();

private:
    void rebuild();
    void refresh_selection();
    void run(services::pkg::Request::Verb verb, const QStringList& ids);
    void pin(const QString& id, bool on);

    services::PackagesService& service_;
    Kind kind_;
    services::PackagesService::Shown shown_ = services::PackagesService::Shown::All;
    bool running_ = false;
    QStringList selected_;
    QStackedWidget* stack_ = nullptr;
    StateBox* state_ = nullptr;
    SearchField* filter_ = nullptr;
    ui::SegmentedControl* filters_ = nullptr;
    QPushButton* update_all_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* empty_ = nullptr;
    QWidget* foot_ = nullptr;
    QLabel* foot_count_ = nullptr;
    QLabel* foot_diffs_ = nullptr;
    QPushButton* foot_pin_ = nullptr;
    QPushButton* foot_update_ = nullptr;
};

class PackagesActivityView final : public QWidget {
    Q_OBJECT
public:
    explicit PackagesActivityView(services::PackagesService& service, QWidget* parent = nullptr);

    void set_guest_running(bool running);
    void follow(const QString& job, int item);

    [[nodiscard]] QPlainTextEdit* log() const noexcept { return log_; }

Q_SIGNALS:
    void restart_requested();
    void usb_requested();
    void start_requested();
    void update_requested();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void rebuild();
    void poll_log();
    QWidget* job_header(const services::pkg::Job& job);
    QWidget* item_row(const services::pkg::Job& job, int index);

    services::PackagesService& service_;
    bool running_ = false;
    QStackedWidget* stack_ = nullptr;
    StateBox* state_ = nullptr;
    QVBoxLayout* list_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
    QTimer* log_timer_ = nullptr;
    QString log_job_;
    int log_item_ = -1;
    qint64 log_offset_ = 0;
    bool log_done_ = false;
    bool log_busy_ = false;
    bool log_pinned_ = false;
    QStringList hidden_;
};

class PackagesPacksView final : public QWidget {
    Q_OBJECT
public:
    explicit PackagesPacksView(services::PackagesService& service, QWidget* parent = nullptr);

    void set_logos(LogoBook* logos) { logos_ = logos; }

    void import_pack(const QString& path = {});
    void edit_pack(const QString& name);
    void new_pack(const QVector<services::pkg::PackRef>& refs = {});
    void export_pack(const QString& name);

Q_SIGNALS:
    void discover_requested();
    void activity_requested();

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void rebuild();
    QWidget* card(const services::pkg::Pack& pack);
    void install(const services::pkg::Pack& pack);

    services::PackagesService& service_;
    LogoBook* logos_ = nullptr;
    QLabel* yours_count_ = nullptr;
    CardGrid* yours_ = nullptr;
};

// Discover's Browse: all of winget from its index on this computer, by category (with its tags),
// first letter or publisher, sorted and a page at a time, with logos. Windows can stay off;
// installed and update marks come from Windows when it runs.
class PackagesBrowseView final : public QWidget {
    Q_OBJECT
public:
    enum class Mode : std::uint8_t { Category, Letters, Publishers };

    PackagesBrowseView(services::PackagesService& service, LogoBook& logos,
                       QWidget* parent = nullptr);

    // An empty key is every category.
    void show_category(const QString& key);
    void show_letters(const QString& letter = {});
    void show_publishers(const QString& publisher = {});
    void set_search(const QString& text);
    void set_sort(services::PackagesService::Sort sort);
    void set_tag(const QString& tag);
    void go_to_page(int page);
    void reload();

    [[nodiscard]] Mode mode() const noexcept { return mode_; }

    [[nodiscard]] const QString& category() const noexcept { return category_; }

    [[nodiscard]] const services::PackagesService::BrowsePage& page() const noexcept {
        return page_;
    }

    [[nodiscard]] bool busy() const noexcept { return busy_; }

    [[nodiscard]] const QString& error() const noexcept { return error_; }

    [[nodiscard]] QPushButton* next_button() const noexcept { return next_; }

Q_SIGNALS:
    void details_requested(const QString& id, const QString& source);
    void loaded();

private:
    void request();
    void render();
    void render_tags();
    void render_publishers();
    [[nodiscard]] services::PackagesService::BrowseQuery query() const;

    services::PackagesService& service_;
    LogoBook& logos_;
    Mode mode_ = Mode::Category;
    QString category_;
    QString letter_;
    QString publisher_;
    QString tag_;
    QString search_;
    services::PackagesService::Sort sort_ = services::PackagesService::Sort::Name;
    int page_number_ = 1;
    int generation_ = 0;
    bool busy_ = false;
    QString error_;
    services::PackagesService::BrowsePage page_;
    QVector<services::PackagesService::Count> publishers_;
    QTimer* search_timer_ = nullptr;

    QLabel* title_ = nullptr;
    QLabel* count_ = nullptr;
    QComboBox* sort_box_ = nullptr;
    ui::ToggleSwitch* logos_switch_ = nullptr;
    QWidget* tags_box_ = nullptr;
    ui::FlowLayout* tags_ = nullptr;
    QWidget* letters_box_ = nullptr;
    QWidget* publishers_box_ = nullptr;
    SearchField* publisher_filter_ = nullptr;
    ui::FlowLayout* publisher_list_ = nullptr;
    QLabel* state_ = nullptr;
    QWidget* grid_box_ = nullptr;
    CardGrid* grid_ = nullptr;
    QWidget* pager_ = nullptr;
    QPushButton* previous_ = nullptr;
    QLabel* pager_text_ = nullptr;
    QPushButton* next_ = nullptr;
};

}  // namespace lsw::host::manager
