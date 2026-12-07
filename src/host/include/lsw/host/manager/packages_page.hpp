#pragma once

#include "lsw/host/services/package_catalog.hpp"
#include "lsw/host/services/package_wire.hpp"

#include <QHash>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>
#include <cstdint>

class QComboBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QVBoxLayout;

namespace lsw::host::services {
class PackagesService;
}

namespace lsw::host::ui {
class FlowLayout;
class SegmentedControl;
class ToggleSwitch;
}  // namespace lsw::host::ui

namespace lsw::host::manager {

class CardGrid;
class CategoryChip;
class CommandBox;
class LogoBook;
class PackagesBrowseView;
class PackageDetailsView;
class PackagesActivityView;
class PackagesInstalledView;
class PackagesPacksView;
class SearchField;
class StateBox;
class WarningStrip;

// The Packages page: Discover (LSW's picks, Browse all of winget, search, queue), a package's
// details, Installed, Updates, Activity and Packs. Everything it does goes through
// PackagesService.
class PackagesPage : public QWidget {
    Q_OBJECT
public:
    enum class View : std::uint8_t { Discover, Details, Installed, Updates, Packs, Activity };

    explicit PackagesPage(services::PackagesService& service, QWidget* parent = nullptr);

    [[nodiscard]] QWidget* bar_actions() const noexcept { return bar_; }

    [[nodiscard]] QString summary() const;
    [[nodiscard]] QStringList status_facts() const;

    void show_view(View view);

    [[nodiscard]] View view() const noexcept { return view_; }

    void open_details(const QString& id);
    void set_guest_running(bool running);

    [[nodiscard]] PackageDetailsView* details() const noexcept { return details_; }

    [[nodiscard]] PackagesInstalledView* installed() const noexcept { return installed_; }

    [[nodiscard]] PackagesInstalledView* updates() const noexcept { return updates_; }

    [[nodiscard]] PackagesActivityView* activity() const noexcept { return activity_; }

    [[nodiscard]] PackagesPacksView* packs() const noexcept { return packs_; }

    [[nodiscard]] PackagesBrowseView* browse() const noexcept { return browse_; }

    [[nodiscard]] LogoBook* logos() const noexcept { return logos_; }

    // Discover shows LSW's picks, or with browsing on, all of winget.
    void set_browsing(bool browsing);

    [[nodiscard]] bool browsing() const noexcept { return browsing_; }

    // Browse's chips: a category key, "letters" or "publishers".
    void browse_to(const QString& chip);

    [[nodiscard]] SearchField* search_field() const noexcept { return search_; }

    [[nodiscard]] QPushButton* install_button() const noexcept { return go_; }

    [[nodiscard]] CommandBox* queue_command() const noexcept { return command_; }

    void set_category(const QString& category);
    void search_winget(const QString& source = {});

Q_SIGNALS:
    void summary_changed();
    void start_requested();
    void usb_requested();
    void restart_requested();
    void update_requested();

protected:
    void showEvent(QShowEvent* event) override;

private:
    QWidget* build_top();
    QWidget* build_discover();
    QWidget* build_queue();
    void build_bar();
    void refresh_tabs();
    void refresh_banner();
    void refresh_grid();
    void refresh_queue();
    void set_install_text(const QString& text);
    void refresh_bar();
    void refresh_browse_chips();
    void refresh_index_note();
    void add_card(CardGrid* grid, const services::pkg::CatalogEntry& entry);
    void import_pack();
    void save_queue_as_pack();
    [[nodiscard]] QString name_of(const QString& id) const;
    [[nodiscard]] QString color_of(const QString& id) const;

    services::PackagesService& service_;
    LogoBook* logos_ = nullptr;
    View view_ = View::Discover;
    bool browsing_ = false;
    View before_details_ = View::Discover;
    bool guest_running_ = false;

    QWidget* bar_ = nullptr;
    QPushButton* import_button_ = nullptr;
    QPushButton* export_button_ = nullptr;
    QPushButton* new_pack_button_ = nullptr;
    QPushButton* refresh_button_ = nullptr;

    WarningStrip* banner_ = nullptr;
    QWidget* top_ = nullptr;
    ui::SegmentedControl* tabs_ = nullptr;
    SearchField* search_ = nullptr;
    QWidget* chips_box_ = nullptr;
    QVector<CategoryChip*> chips_;
    QString category_;
    QWidget* mode_row_ = nullptr;
    ui::SegmentedControl* mode_ = nullptr;
    QLabel* index_note_ = nullptr;
    QWidget* browse_chips_box_ = nullptr;
    QVector<CategoryChip*> browse_chips_;
    QString browse_chip_;
    QStackedWidget* stack_ = nullptr;
    QStackedWidget* discover_stack_ = nullptr;
    PackagesBrowseView* browse_ = nullptr;
    QPushButton* store_ = nullptr;
    QLabel* store_text_ = nullptr;

    QLabel* list_head_ = nullptr;
    QComboBox* sort_ = nullptr;
    QWidget* note_box_ = nullptr;
    QLabel* note_ = nullptr;
    QLabel* more_text_ = nullptr;
    QWidget* grid_box_ = nullptr;
    CardGrid* grid_ = nullptr;
    QLabel* none_ = nullptr;
    QPushButton* more_ = nullptr;
    QWidget* live_box_ = nullptr;
    QLabel* live_head_ = nullptr;
    QLabel* live_state_ = nullptr;
    CardGrid* live_grid_ = nullptr;
    QString live_query_;
    bool live_busy_ = false;
    QVector<services::pkg::SearchHit> live_hits_;
    QHash<QString, QString> names_;

    QLabel* queue_count_ = nullptr;
    QPushButton* queue_clear_ = nullptr;
    QVBoxLayout* queue_list_ = nullptr;
    ui::SegmentedControl* scope_ = nullptr;
    ui::ToggleSwitch* interactive_ = nullptr;
    CommandBox* command_ = nullptr;
    QPushButton* save_pack_ = nullptr;
    QPushButton* go_ = nullptr;
    QGridLayout* queue_foot_ = nullptr;

    PackageDetailsView* details_ = nullptr;
    PackagesInstalledView* installed_ = nullptr;
    PackagesInstalledView* updates_ = nullptr;
    PackagesActivityView* activity_ = nullptr;
    PackagesPacksView* packs_ = nullptr;
};

}  // namespace lsw::host::manager
