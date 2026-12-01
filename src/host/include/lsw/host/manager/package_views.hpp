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
}  // namespace lsw::host::ui

namespace lsw::host::manager {

class CardGrid;
class CommandBox;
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

    [[nodiscard]] const QString& id() const noexcept { return id_; }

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
};

class PackagesInstalledView final : public QWidget {
    Q_OBJECT
public:
    explicit PackagesInstalledView(services::PackagesService& service, QWidget* parent = nullptr);

    void set_shown(services::PackagesService::Shown shown);

    [[nodiscard]] services::PackagesService::Shown shown() const noexcept { return shown_; }

    void set_guest_running(bool running);
    [[nodiscard]] QStringList selected() const;
    void select(const QStringList& ids);

    [[nodiscard]] QTableWidget* table() const noexcept { return table_; }

    void export_as_pack();

Q_SIGNALS:
    void shown_changed(services::PackagesService::Shown shown);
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
    services::PackagesService::Shown shown_ = services::PackagesService::Shown::Updates;
    bool running_ = false;
    QStringList selected_;
    QStackedWidget* stack_ = nullptr;
    StateBox* state_ = nullptr;
    SearchField* filter_ = nullptr;
    ui::SegmentedControl* filters_ = nullptr;
    QPushButton* update_selected_ = nullptr;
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
    QLabel* yours_count_ = nullptr;
    CardGrid* yours_ = nullptr;
    CardGrid* starters_ = nullptr;
};

}  // namespace lsw::host::manager
