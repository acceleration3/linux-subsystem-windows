#include "lsw/host/manager/packages_page.hpp"

#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/manager/warning_strip.hpp"
#include "lsw/host/services/packages_service.hpp"
#include "lsw/host/services/winget/categories.hpp"
#include "lsw/host/ui/elided_label.hpp"
#include "lsw/host/ui/flow_layout.hpp"
#include "lsw/host/ui/line_icon.hpp"
#include "lsw/host/ui/segmented_control.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/toggle_switch.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QComboBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace lsw::host::manager {

namespace {

using services::PackagesService;
using ui::LineIcon;
using ui::Theme;
using ui::Widgets;
namespace pkg = services::pkg;

constexpr int kQueueWidth = 280;
constexpr int kQueueFootMargin = 12;
constexpr int kCardWidth = 232;

QString age(const QDateTime& when) {
    if (!when.isValid()) {
        return {};
    }
    const qint64 seconds = when.secsTo(QDateTime::currentDateTime());
    if (seconds < 60) {
        return QStringLiteral("just now");
    }
    if (seconds < 3600) {
        return QStringLiteral("%1 min ago").arg(seconds / 60);
    }
    return QStringLiteral("%1 h ago").arg(seconds / 3600);
}

}  // namespace

PackagesPage::PackagesPage(services::PackagesService& service, QWidget* parent)
    : QWidget(parent), service_(service), logos_(new LogoBook(service, this)) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    build_bar();

    banner_ = new WarningStrip;
    banner_->setVisible(false);
    root->addWidget(banner_);
    root->addWidget(build_top());

    stack_ = new QStackedWidget;
    stack_->addWidget(build_discover());
    details_ = new PackageDetailsView(service_);
    details_->set_logos(logos_);
    installed_ = new PackagesInstalledView(service_);
    activity_ = new PackagesActivityView(service_);
    packs_ = new PackagesPacksView(service_);
    packs_->set_logos(logos_);
    stack_->addWidget(details_);
    stack_->addWidget(installed_);
    stack_->addWidget(activity_);
    stack_->addWidget(packs_);
    root->addWidget(stack_, 1);

    connect(details_, &PackageDetailsView::back_requested, this,
            [this] { show_view(before_details_); });
    connect(details_, &PackageDetailsView::category_requested, this,
            [this](const QString& category) {
                set_browsing(false);
                set_category(category);
                show_view(View::Discover);
            });
    connect(browse_, &PackagesBrowseView::details_requested, this,
            [this](const QString& id, const QString& source) {
                details_->show_package(id, source);
                show_view(View::Details);
            });
    connect(&service_, &PackagesService::catalog_changed, this, [this] {
        refresh_index_note();
        refresh_browse_chips();
        Q_EMIT summary_changed();
    });
    connect(details_, &PackageDetailsView::activity_requested, this,
            [this] { show_view(View::Activity); });
    connect(installed_, &PackagesInstalledView::details_requested, this,
            &PackagesPage::open_details);
    connect(installed_, &PackagesInstalledView::activity_requested, this,
            [this] { show_view(View::Activity); });
    connect(installed_, &PackagesInstalledView::start_requested, this,
            &PackagesPage::start_requested);
    connect(installed_, &PackagesInstalledView::update_requested, this,
            &PackagesPage::update_requested);
    connect(installed_, &PackagesInstalledView::shown_changed, this, [this] {
        if (view_ == View::Installed || view_ == View::Updates) {
            view_ = installed_->shown() == PackagesService::Shown::Updates ? View::Updates
                                                                           : View::Installed;
            refresh_tabs();
        }
    });
    connect(activity_, &PackagesActivityView::restart_requested, this,
            &PackagesPage::restart_requested);
    connect(activity_, &PackagesActivityView::usb_requested, this, &PackagesPage::usb_requested);
    connect(activity_, &PackagesActivityView::start_requested, this,
            &PackagesPage::start_requested);
    connect(activity_, &PackagesActivityView::update_requested, this,
            &PackagesPage::update_requested);
    connect(packs_, &PackagesPacksView::discover_requested, this,
            [this] { show_view(View::Discover); });
    connect(packs_, &PackagesPacksView::activity_requested, this,
            [this] { show_view(View::Activity); });

    connect(&service_, &PackagesService::status_changed, this, [this] {
        refresh_banner();
        refresh_queue();
        Q_EMIT summary_changed();
    });
    connect(&service_, &PackagesService::online_changed, this, [this] {
        refresh_banner();
        refresh_queue();
        Q_EMIT summary_changed();
    });
    connect(&service_, &PackagesService::installed_changed, this, [this] {
        refresh_tabs();
        refresh_grid();
        refresh_queue();
        Q_EMIT summary_changed();
    });
    connect(&service_, &PackagesService::jobs_changed, this, [this] {
        refresh_tabs();
        Q_EMIT summary_changed();
    });
    connect(&service_, &PackagesService::queue_changed, this, [this] {
        refresh_grid();
        refresh_queue();
    });
    connect(&service_, &PackagesService::packs_changed, this, &PackagesPage::refresh_tabs);
    connect(&service_, &PackagesService::start_windows_requested, this,
            &PackagesPage::start_requested);

    auto* slash = new QShortcut(QKeySequence(QStringLiteral("/")), this);
    slash->setContext(Qt::WidgetWithChildrenShortcut);
    connect(slash, &QShortcut::activated, this, [this] {
        if (view_ != View::Discover) {
            show_view(View::Discover);
        }
        search_->edit()->setFocus(Qt::ShortcutFocusReason);
        search_->edit()->selectAll();
    });

    refresh_tabs();
    refresh_banner();
    refresh_grid();
    refresh_queue();
    show_view(View::Discover);
}

void PackagesPage::build_bar() {
    bar_ = new QWidget;
    auto* row = new QHBoxLayout(bar_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    import_button_ = Widgets::button(QStringLiteral("Import a pack"), Theme::Role::kQuiet);
    export_button_ = Widgets::button(QStringLiteral("Export as pack"), Theme::Role::kQuiet);
    new_pack_button_ = Widgets::button(QStringLiteral("New pack"));
    refresh_button_ = new QPushButton;
    refresh_button_->setObjectName(QString::fromLatin1(Theme::Role::kIconButton));
    refresh_button_->setIcon(LineIcon::icon(LineIcon::Shape::Refresh));
    refresh_button_->setCursor(Qt::PointingHandCursor);
    row->addWidget(import_button_);
    row->addWidget(export_button_);
    row->addWidget(new_pack_button_);
    row->addWidget(refresh_button_);
    connect(import_button_, &QPushButton::clicked, this, &PackagesPage::import_pack);
    connect(export_button_, &QPushButton::clicked, this, [this] { installed_->export_as_pack(); });
    connect(new_pack_button_, &QPushButton::clicked, this, [this] { packs_->new_pack(); });
    connect(refresh_button_, &QPushButton::clicked, this, [this] {
        if (view_ == View::Installed || view_ == View::Updates) {
            service_.refresh_installed();
        } else {
            service_.refresh_sources();
        }
    });
}

QWidget* PackagesPage::build_top() {
    top_ = new QWidget;
    top_->setObjectName(QStringLiteral("PkTop"));
    top_->setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(top_);
    column->setContentsMargins(14, 12, 14, 11);
    column->setSpacing(10);

    auto* tabs_row = new QHBoxLayout;
    tabs_row->setSpacing(10);
    tabs_ = new ui::SegmentedControl;
    tabs_row->addWidget(tabs_);
    tabs_row->addStretch(1);
    terminal_hint_ = pk_label({}, "PkTerminalHint");
    terminal_hint_->setTextFormat(Qt::RichText);
    tabs_row->addWidget(terminal_hint_);
    column->addLayout(tabs_row);
    connect(tabs_, &ui::SegmentedControl::chosen, this,
            [this](const QVariant& value) { show_view(static_cast<View>(value.toInt())); });

    search_ = new SearchField(QStringLiteral("Search by name, id, publisher or tag"), false);
    column->addWidget(search_);
    connect(search_->edit(), &QLineEdit::textChanged, this, [this] {
        if (browsing_) {
            browse_->set_search(search_->edit()->text());
            return;
        }
        live_hits_.clear();
        live_query_.clear();
        refresh_grid();
    });
    connect(search_->edit(), &QLineEdit::returnPressed, this, [this] {
        if (!browsing_ && !search_->edit()->text().trimmed().isEmpty() &&
            service_.search_catalog(search_->edit()->text(), category_).isEmpty()) {
            search_winget();
        }
    });

    mode_row_ = new QWidget;
    auto* mode_row = new QHBoxLayout(mode_row_);
    mode_row->setContentsMargins(0, 0, 0, 0);
    mode_row->setSpacing(10);
    mode_ = new ui::SegmentedControl;
    mode_->set_options(
        {{QStringLiteral("LSW picks"), {}, 0}, {QStringLiteral("Browse all of winget"), {}, 1}});
    mode_->set_current(0);
    connect(mode_, &ui::SegmentedControl::chosen, this,
            [this](const QVariant& value) { set_browsing(value.toInt() == 1); });
    mode_row->addWidget(mode_);
    index_note_ = Widgets::meta({});
    mode_row->addWidget(index_note_, 1);
    column->addWidget(mode_row_);

    browse_chips_box_ = new QWidget;
    auto* browse_chips = new ui::FlowLayout(browse_chips_box_, ui::FlowLayout::Mode::Wrap, 6, 6);
    browse_chips->setContentsMargins(0, 0, 0, 0);
    QVector<QPair<QString, QString>> keys{{QString{}, QStringLiteral("All")}};
    for (const auto& category : services::winget::Categories::all()) {
        keys.push_back({category.key, category.label});
    }
    keys.push_back({QStringLiteral("letters"), QStringLiteral("A–Z")});
    keys.push_back({QStringLiteral("publishers"), QStringLiteral("Publishers")});
    for (const auto& [key, label] : keys) {
        const bool counted = key != QLatin1String("letters") && key != QLatin1String("publishers");
        auto* chip = new CategoryChip(label, counted ? 0 : -1);
        chip->setProperty("browse", key);
        browse_chips->addWidget(chip);
        browse_chips_.push_back(chip);
        const QString target = key;
        connect(chip, &QAbstractButton::clicked, this, [this, target] { browse_to(target); });
    }
    browse_chips_box_->setVisible(false);

    chips_box_ = new QWidget;
    auto* chips = new ui::FlowLayout(chips_box_, ui::FlowLayout::Mode::Wrap, 6, 6);
    chips->setContentsMargins(0, 0, 0, 0);
    QStringList categories{QString{}};
    categories += service_.catalog().categories();
    for (const QString& category : categories) {
        auto* chip = new CategoryChip(category.isEmpty() ? QStringLiteral("All") : category, 0);
        chip->setProperty("category", category);
        chips->addWidget(chip);
        chips_.push_back(chip);
        connect(chip, &QAbstractButton::clicked, this,
                [this, category] { set_category(category); });
    }
    column->addWidget(chips_box_);
    column->addWidget(browse_chips_box_);
    return top_;
}

QWidget* PackagesPage::build_discover() {
    auto* body = new QWidget;
    auto* columns = new QHBoxLayout(body);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget;
    auto* column = new QVBoxLayout(list);
    column->setContentsMargins(14, 12, 14, 14);
    column->setSpacing(10);

    auto* head = new QHBoxLayout;
    head->setSpacing(9);
    list_head_ = pk_label({}, "PkSectionName");
    list_count_ = Widgets::meta({});
    head->addWidget(list_head_);
    head->addWidget(list_count_);
    head->addStretch(1);
    head->addWidget(pk_label(QStringLiteral("Sort"), "PkSortLabel"));
    sort_ = new QComboBox;
    sort_->addItems({QStringLiteral("Suggested"), QStringLiteral("Name")});
    sort_->setToolTip(QStringLiteral("Suggested is LSW's own order; winget publishes no download "
                                     "counts, so nothing here is sorted by popularity."));
    Widgets::compact(sort_);
    head->addWidget(sort_);
    connect(sort_, &QComboBox::currentIndexChanged, this, &PackagesPage::refresh_grid);
    column->addLayout(head);

    note_box_ = new QWidget;
    auto* note_layout = new QVBoxLayout(note_box_);
    note_layout->setContentsMargins(0, 0, 0, 0);
    note_layout->setSpacing(0);
    intro_ = pk_label(QStringLiteral("Apps that have no Linux version, or only a web one: what "
                                     "LSW is for. Search finds everything else in winget."),
                      "PkIntro");
    intro_->setWordWrap(true);
    note_layout->addWidget(intro_);
    note_ = new QLabel(QStringLiteral(
        "These talk to their device over USB, so pass the device to Windows on the "
        "<a href=\"usb\" style=\"color:#f0c393\">USB page</a> first. Lighting on the "
        "motherboard or RAM, which sits on the SMBus rather than USB, can't reach a VM."));
    note_->setObjectName(QString::fromLatin1(Theme::Role::kCallout));
    note_->setWordWrap(true);
    note_->setTextFormat(Qt::RichText);
    connect(note_, &QLabel::linkActivated, this, [this](const QString& link) {
        if (link == QLatin1String("usb")) {
            Q_EMIT usb_requested();
        }
    });
    note_layout->addWidget(note_);
    column->addWidget(note_box_);

    grid_box_ = new QWidget;
    grid_ = new CardGrid(grid_box_, kCardWidth, 8);
    column->addWidget(grid_box_);

    none_ = pk_label(QStringLiteral("Nothing in LSW’s catalog matches."), "PkNone");
    none_->setAlignment(Qt::AlignCenter);
    column->addWidget(none_);

    more_ = new QPushButton;
    more_->setObjectName(QStringLiteral("PkMore"));
    more_->setCursor(Qt::PointingHandCursor);
    {
        auto* row = new QHBoxLayout(more_);
        row->setContentsMargins(12, 0, 12, 0);
        row->setSpacing(10);
        auto* glyph = new QLabel;
        glyph->setPixmap(LineIcon::icon(LineIcon::Shape::Search).pixmap(16, 16));
        glyph->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(glyph);
        more_text_ = pk_label({}, "PkMoreText");
        more_text_->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(more_text_, 1);
        auto* meta = Widgets::meta(QStringLiteral("winget's index on this computer"));
        meta->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(meta);
        more_->setMinimumHeight(40);
    }
    connect(more_, &QPushButton::clicked, this, [this] { search_winget(); });
    column->addWidget(more_);

    store_ = new QPushButton;
    store_->setObjectName(QStringLiteral("PkMore"));
    store_->setCursor(Qt::PointingHandCursor);
    {
        auto* row = new QHBoxLayout(store_);
        row->setContentsMargins(12, 0, 12, 0);
        row->setSpacing(10);
        auto* glyph = new QLabel;
        glyph->setPixmap(LineIcon::icon(LineIcon::Shape::Search).pixmap(16, 16));
        glyph->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(glyph);
        store_text_ = pk_label({}, "PkMoreText");
        store_text_->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(store_text_, 1);
        auto* meta = Widgets::meta(QStringLiteral("runs winget search in Windows"));
        meta->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(meta);
        store_->setMinimumHeight(40);
    }
    connect(store_, &QPushButton::clicked, this,
            [this] { search_winget(QStringLiteral("msstore")); });
    column->addWidget(store_);

    live_box_ = new QWidget;
    auto* live_column = new QVBoxLayout(live_box_);
    live_column->setContentsMargins(0, 6, 0, 0);
    live_column->setSpacing(10);
    auto* live_head_row = new QHBoxLayout;
    live_head_ = pk_label(QStringLiteral("From winget"), "PkSectionName");
    live_head_row->addWidget(live_head_);
    live_state_ = Widgets::meta({});
    live_head_row->addWidget(live_state_);
    live_head_row->addStretch(1);
    live_column->addLayout(live_head_row);
    auto* live_grid_box = new QWidget;
    live_grid_ = new CardGrid(live_grid_box, kCardWidth, 8);
    live_column->addWidget(live_grid_box);
    column->addWidget(live_box_);
    column->addStretch(1);

    scroll->setWidget(list);
    discover_stack_ = new QStackedWidget;
    discover_stack_->addWidget(scroll);
    browse_ = new PackagesBrowseView(service_, *logos_);
    discover_stack_->addWidget(browse_);
    columns->addWidget(discover_stack_, 1);
    columns->addWidget(build_queue());
    return body;
}

void PackagesPage::set_browsing(bool browsing) {
    const bool first = browsing && !browsing_ && browse_->page().rows.isEmpty();
    browsing_ = browsing;
    mode_->set_current(browsing ? 1 : 0);
    discover_stack_->setCurrentIndex(browsing ? 1 : 0);
    search_->edit()->setPlaceholderText(
        browsing ? QStringLiteral("Search all of winget by name, id, moniker, tag or command")
                 : QStringLiteral("Search by name, id, publisher or tag"));
    if (browsing) {
        browse_->set_search(search_->edit()->text());
        refresh_browse_chips();
        if (first) {
            browse_to(browse_chip_);
        }
    } else {
        refresh_grid();
    }
    show_view(View::Discover);
}

void PackagesPage::browse_to(const QString& chip) {
    browse_chip_ = chip;
    if (chip == QLatin1String("letters")) {
        browse_->show_letters();
    } else if (chip == QLatin1String("publishers")) {
        browse_->show_publishers();
    } else {
        browse_->show_category(chip);
    }
    for (auto* each : browse_chips_) {
        each->setChecked(each->property("browse").toString() == chip);
    }
}

void PackagesPage::refresh_browse_chips() {
    for (auto* each : browse_chips_) {
        each->setChecked(each->property("browse").toString() == browse_chip_);
    }
    if (!browsing_) {
        return;
    }
    service_.categories(
        [this](const PackagesService::Reply<QVector<PackagesService::Count>>& reply) {
            if (!reply.ok()) {
                return;
            }
            int all = 0;
            if (const auto index = service_.winget().index()) {
                for (const auto& entry : index->entries()) {
                    all += entry.variant ? 0 : 1;
                }
            }
            for (auto* each : browse_chips_) {
                const QString key = each->property("browse").toString();
                if (key.isEmpty()) {
                    each->set_count(all);
                }
                for (const auto& category : reply.value) {
                    if (category.key == key) {
                        each->set_count(category.count);
                    }
                }
            }
        });
}

void PackagesPage::refresh_index_note() {
    const auto status = service_.catalog_status();
    QString note;
    if (status.state == QLatin1String("ready")) {
        note = QStringLiteral("%1 packages in winget's index on this computer · works with Windows "
                              "off")
                   .arg(QLocale().toString(status.packages));
        if (status.fetched_at.isValid()) {
            note += QStringLiteral(" · checked %1").arg(age(status.fetched_at.toLocalTime()));
        }
    } else if (status.state == QLatin1String("loading")) {
        note = QStringLiteral("fetching winget's index…");
    } else if (status.state == QLatin1String("unavailable")) {
        note = QStringLiteral("winget's index could not be fetched: %1").arg(status.error);
    }
    index_note_->setText(note);
    index_note_->setToolTip(QStringLiteral("Kept in %1").arg(status.dir));
}

QWidget* PackagesPage::build_queue() {
    auto* panel = new QWidget;
    panel->setObjectName(QStringLiteral("PkQueue"));
    panel->setAttribute(Qt::WA_StyledBackground);
    panel->setFixedWidth(kQueueWidth);
    auto* column = new QVBoxLayout(panel);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    auto* header = new QWidget;
    header->setObjectName(QStringLiteral("PkQueueHead"));
    header->setAttribute(Qt::WA_StyledBackground);
    auto* head = new QHBoxLayout(header);
    head->setContentsMargins(12, 10, 12, 10);
    head->setSpacing(8);
    head->addWidget(pk_label(QStringLiteral("Queue"), "PkSectionName"));
    queue_count_ = pk_label(QStringLiteral("0"), "PkCount");
    queue_count_->setAlignment(Qt::AlignCenter);
    head->addWidget(queue_count_);
    head->addStretch(1);
    queue_clear_ = Widgets::button(QStringLiteral("Clear"), Theme::Role::kQuiet);
    Widgets::compact(queue_clear_);
    head->addWidget(queue_clear_);
    connect(queue_clear_, &QPushButton::clicked, &service_, &PackagesService::clear_queue);
    column->addWidget(header);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // The list and its options scroll together: on a short window the options move under the
    // list instead of the list running over them.
    auto* inner = new QWidget;
    auto* inner_column = new QVBoxLayout(inner);
    inner_column->setContentsMargins(0, 0, 0, 0);
    inner_column->setSpacing(0);
    auto* list = new QWidget;
    queue_list_ = new QVBoxLayout(list);
    queue_list_->setContentsMargins(6, 6, 6, 6);
    queue_list_->setSpacing(1);
    inner_column->addWidget(list, 1);
    scroll->setWidget(inner);
    scroll->setMinimumHeight(120);
    column->addWidget(scroll, 1);

    auto* options = new QWidget;
    options->setObjectName(QStringLiteral("PkQueueOptions"));
    options->setAttribute(Qt::WA_StyledBackground);
    auto* opts = new QVBoxLayout(options);
    opts->setContentsMargins(12, 10, 12, 10);
    opts->setSpacing(9);
    auto* scope_row = new QHBoxLayout;
    scope_row->addWidget(pk_label(QStringLiteral("Install for"), "PkOption"));
    scope_row->addStretch(1);
    scope_ = new ui::SegmentedControl;
    scope_row->addWidget(scope_);
    opts->addLayout(scope_row);
    connect(scope_, &ui::SegmentedControl::chosen, this, [this](const QVariant& value) {
        service_.set_queue_scope(static_cast<pkg::Scope>(value.toInt()));
    });
    auto* interactive_row = new QHBoxLayout;
    interactive_row->addWidget(pk_label(QStringLiteral("Show installer windows"), "PkOption"));
    interactive_row->addStretch(1);
    interactive_ = new ui::ToggleSwitch;
    interactive_->setToolTip(QStringLiteral("Show each installer's own window instead of a silent "
                                            "install"));
    interactive_row->addWidget(interactive_);
    opts->addLayout(interactive_row);
    connect(interactive_, &QAbstractButton::toggled, &service_,
            &PackagesService::set_queue_interactive);
    command_ = new CommandBox;
    opts->addWidget(command_);
    inner_column->addWidget(options);

    auto* foot = new QWidget;
    foot->setObjectName(QStringLiteral("PkQueueFoot"));
    foot->setAttribute(Qt::WA_StyledBackground);
    queue_foot_ = new QGridLayout(foot);
    queue_foot_->setContentsMargins(kQueueFootMargin, 10, kQueueFootMargin, 10);
    queue_foot_->setSpacing(7);
    save_pack_ = Widgets::button(QStringLiteral("Save as pack"));
    go_ = Widgets::button(QStringLiteral("Install"), Theme::Role::kPrimary);
    queue_foot_->addWidget(save_pack_, 0, 0);
    queue_foot_->addWidget(go_, 0, 1);
    queue_foot_->setColumnStretch(1, 1);
    connect(save_pack_, &QPushButton::clicked, this, &PackagesPage::save_queue_as_pack);
    connect(go_, &QPushButton::clicked, this, [this] {
        service_.run_queue([this](const PackagesService::Reply<QString>& reply) {
            if (reply.ok()) {
                show_view(View::Activity);
            } else if (reply.failure != PackagesService::Failure::Offline) {
                QMessageBox::warning(
                    this, QStringLiteral("Install"),
                    QStringLiteral("The install did not start: %1").arg(reply.error));
            }
        });
    });
    column->addWidget(foot);
    return panel;
}

void PackagesPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (service_.online() && service_.status().available) {
        service_.refresh_installed();
    }
}

void PackagesPage::set_guest_running(bool running) {
    guest_running_ = running;
    installed_->set_guest_running(running);
    activity_->set_guest_running(running);
    refresh_banner();
}

QString PackagesPage::name_of(const QString& id) const {
    if (const auto* entry = service_.catalog().find(id)) {
        return entry->name;
    }
    if (const auto* have = service_.installed_entry(id)) {
        return have->name;
    }
    if (const auto index = service_.winget().index()) {
        if (const auto* entry = index->find(id)) {
            return entry->title;
        }
    }
    return names_.value(id.toLower(), id);
}

QString PackagesPage::color_of(const QString& id) const {
    return service_.catalog().color_of(id);
}

void PackagesPage::set_category(const QString& category) {
    category_ = category;
    refresh_grid();
}

void PackagesPage::show_view(View view) {
    if (view == View::Details && view_ != View::Details) {
        before_details_ = view_;
    }
    view_ = view;
    switch (view) {
    case View::Discover:
        stack_->setCurrentIndex(0);
        break;
    case View::Details:
        stack_->setCurrentWidget(details_);
        break;
    case View::Installed:
        installed_->set_shown(installed_->shown() == PackagesService::Shown::Updates
                                  ? PackagesService::Shown::Managed
                                  : installed_->shown());
        stack_->setCurrentWidget(installed_);
        break;
    case View::Updates:
        installed_->set_shown(PackagesService::Shown::Updates);
        stack_->setCurrentWidget(installed_);
        break;
    case View::Packs:
        stack_->setCurrentWidget(packs_);
        break;
    case View::Activity:
        stack_->setCurrentWidget(activity_);
        break;
    }
    top_->setVisible(view != View::Details);
    search_->setVisible(view == View::Discover);
    mode_row_->setVisible(view == View::Discover);
    chips_box_->setVisible(view == View::Discover && !browsing_);
    browse_chips_box_->setVisible(view == View::Discover && browsing_);
    if (view == View::Discover) {
        refresh_index_note();
    }
    top_->layout()->setContentsMargins(14, 12, 14, view == View::Discover ? 11 : 12);
    if ((view == View::Installed || view == View::Updates) && service_.online() &&
        service_.status().available && !service_.installed_loaded()) {
        service_.refresh_installed();
    }
    refresh_tabs();
    refresh_bar();
    Q_EMIT summary_changed();
}

void PackagesPage::open_details(const QString& id) {
    details_->show_package(id);
    show_view(View::Details);
}

void PackagesPage::refresh_tabs() {
    const int running = service_.running_jobs();
    const bool loaded = service_.installed_loaded();
    const auto count = [loaded](int n) { return loaded ? QString::number(n) : QString{}; };
    tabs_->set_options({
        {QStringLiteral("Discover"), {}, static_cast<int>(View::Discover)},
        {QStringLiteral("Installed"), count(service_.managed_count() + service_.unmanaged_count()),
         static_cast<int>(View::Installed)},
        {QStringLiteral("Updates"), count(service_.update_count()),
         static_cast<int>(View::Updates)},
        {QStringLiteral("Packs"), QString::number(service_.packs().all().size()),
         static_cast<int>(View::Packs)},
        {QStringLiteral("Activity"), running > 0 ? QString::number(running) : QString{},
         static_cast<int>(View::Activity)},
    });
    tabs_->set_current(static_cast<int>(view_ == View::Details ? before_details_ : view_));
    terminal_hint_->setText(
        view_ == View::Activity
            ? QStringLiteral("follow from a terminal: <code>lsw pkg jobs --follow</code>")
            : QStringLiteral("same from a terminal: <code>lsw pkg</code>"));
}

void PackagesPage::refresh_bar() {
    const bool installed = view_ == View::Installed || view_ == View::Updates;
    import_button_->setVisible(view_ == View::Discover || view_ == View::Packs);
    export_button_->setVisible(installed);
    export_button_->setEnabled(service_.installed_loaded());
    new_pack_button_->setVisible(view_ == View::Packs);
    refresh_button_->setVisible(view_ == View::Discover || installed);
    refresh_button_->setToolTip(installed ? QStringLiteral("Check again")
                                          : QStringLiteral("Refresh winget's index on this "
                                                           "computer, and winget's sources in "
                                                           "Windows when it runs"));
    // Discover's index refreshes with Windows off too; Installed needs Windows.
    refresh_button_->setEnabled(service_.online() || !installed);
}

void PackagesPage::refresh_banner() {
    banner_->clear_buttons();
    const pkg::Status& status = service_.status();
    if (!service_.online()) {
        banner_->set_message(false,
                             guest_running_ ? QStringLiteral("Windows is starting.")
                                            : QStringLiteral("Windows is off."),
                             QStringLiteral("Search, Browse and details work now from winget's "
                                            "index on this computer. Installing waits for "
                                            "Windows; the queue is kept."));
        if (!guest_running_) {
            connect(banner_->add_button(QStringLiteral("Start Windows"), Theme::Role::kGo),
                    &QPushButton::clicked, this, &PackagesPage::start_requested);
        }
        banner_->setVisible(true);
    } else if (status.too_old) {
        banner_->set_message(false, QString::fromLatin1(pkg::Status::kTooOld) + QLatin1Char('.'),
                             QStringLiteral("Its agent predates Packages. Searching the catalog "
                                            "works; the rest waits for the update."));
        connect(banner_->add_button(QStringLiteral("Update LSW in Windows"), Theme::Role::kPrimary),
                &QPushButton::clicked, this, &PackagesPage::update_requested);
        banner_->setVisible(true);
    } else if (status.known && !status.available) {
        banner_->set_message(false, QStringLiteral("Windows has no winget yet."),
                             status.reason.isEmpty()
                                 ? QStringLiteral("winget comes with App Installer, which LSW can "
                                                  "install from GitHub.")
                                 : status.reason);
        connect(banner_->add_button(QStringLiteral("Install App Installer"), Theme::Role::kPrimary),
                &QPushButton::clicked, this, [this] {
                    service_.bootstrap([this](const PackagesService::Reply<QString>& reply) {
                        if (reply.ok()) {
                            show_view(View::Activity);
                        }
                    });
                });
        banner_->setVisible(true);
    } else {
        banner_->setVisible(false);
    }
    refresh_bar();
}

void PackagesPage::add_card(CardGrid* grid, const pkg::CatalogEntry& entry) {
    PackageCard::Data data;
    data.id = entry.id;
    data.name = entry.name;
    data.publisher = entry.publisher;
    data.why = entry.why;
    data.color = entry.color;
    data.version = QStringLiteral("latest");
    if (const pkg::Installed* have = service_.installed_entry(entry.id)) {
        data.installed = have->installed;
        data.available = have->has_update() ? have->available : QString{};
    }
    data.queued = service_.queued(entry.id);
    auto* card = new PackageCard(data);
    logos_->apply(card->tile(), entry.id);
    connect(card, &PackageCard::toggled, this, [this](const QString& id) {
        QMetaObject::invokeMethod(
            this, [this, id] { service_.toggle_queued({id, {}, {}}); }, Qt::QueuedConnection);
    });
    connect(card, &PackageCard::opened, this, [this](const QString& id) {
        QMetaObject::invokeMethod(this, [this, id] { open_details(id); }, Qt::QueuedConnection);
    });
    grid->addWidget(card);
}

void PackagesPage::refresh_grid() {
    const QString query = search_->edit()->text().trimmed();
    for (auto* chip : chips_) {
        const QString category = chip->property("category").toString();
        chip->set_count(service_.catalog().count(category, query));
        chip->setChecked(category == category_);
    }
    auto entries = service_.search_catalog(query, category_);
    if (sort_->currentIndex() == 1) {
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        });
    }
    list_head_->setText(!query.isEmpty()      ? QStringLiteral("Results for “%1”").arg(query)
                        : category_.isEmpty() ? QStringLiteral("Made for Windows only")
                                              : category_);
    list_count_->setText(entries.size() == 1 ? QStringLiteral("1 package")
                                             : QStringLiteral("%1 packages").arg(entries.size()));
    grid_->clear();
    for (const auto& entry : entries) {
        add_card(grid_, entry);
    }
    grid_box_->setVisible(!entries.isEmpty());

    const bool hardware = category_ == QLatin1String("Hardware");
    const bool intro = category_.isEmpty() && query.isEmpty();
    note_->setVisible(hardware);
    intro_->setVisible(intro);
    note_box_->setVisible(hardware || intro);

    none_->setVisible(!query.isEmpty() && entries.isEmpty());
    more_->setVisible(!query.isEmpty() && live_query_ != query);
    more_text_->setText(QStringLiteral("Search all of winget for “%1”").arg(query));
    store_->setVisible(!query.isEmpty() && live_query_ != query + QStringLiteral(" msstore"));
    store_text_->setText(QStringLiteral("Search the Microsoft Store for “%1”").arg(query));

    live_grid_->clear();
    const bool live = !live_query_.isEmpty() &&
                      (live_query_ == query || live_query_ == query + QStringLiteral(" msstore"));
    live_head_->setText(live_query_.endsWith(QLatin1String(" msstore"))
                            ? QStringLiteral("From the Microsoft Store")
                            : QStringLiteral("From winget"));
    live_box_->setVisible(live);
    if (!live) {
        return;
    }
    if (live_busy_) {
        live_state_->setText(live_query_.endsWith(QLatin1String(" msstore"))
                                 ? QStringLiteral("asking winget in Windows…")
                                 : QStringLiteral("reading winget's index…"));
    }
    int shown = 0;
    for (const auto& hit : live_hits_) {
        if (std::any_of(entries.begin(), entries.end(),
                        [&](const pkg::CatalogEntry& e) { return e.id == hit.id; })) {
            continue;
        }
        PackageCard::Data data;
        data.id = hit.id;
        data.name = hit.name;
        data.publisher = hit.source == QLatin1String("msstore")
                             ? QStringLiteral("Microsoft Store")
                             : names_.value(QStringLiteral("publisher/") + hit.id.toLower(),
                                            QStringLiteral("winget"));
        data.color = color_of(hit.id);
        data.version = hit.version;
        data.source = hit.source;
        if (const pkg::Installed* have = service_.installed_entry(hit.id)) {
            data.installed = have->installed;
            data.available = have->has_update() ? have->available : QString{};
        }
        data.queued = service_.queued(hit.id);
        auto* card = new PackageCard(data);
        logos_->apply(card->tile(), hit.id,
                      hit.source == QLatin1String("winget") ? QString{} : hit.source);
        const QString source = hit.source;
        connect(card, &PackageCard::toggled, this, [this, source](const QString& id) {
            QMetaObject::invokeMethod(
                this,
                [this, id, source] {
                    service_.toggle_queued(
                        {id, {}, source == QLatin1String("winget") ? QString{} : source});
                },
                Qt::QueuedConnection);
        });
        connect(card, &PackageCard::opened, this, [this, source](const QString& id) {
            QMetaObject::invokeMethod(
                this,
                [this, id, source] {
                    details_->show_package(id, source);
                    show_view(View::Details);
                },
                Qt::QueuedConnection);
        });
        live_grid_->addWidget(card);
        ++shown;
    }
    if (!live_busy_) {
        live_state_->setText(shown == 0 ? QStringLiteral("nothing more")
                                        : QStringLiteral("%1 more").arg(shown));
    }
}

void PackagesPage::search_winget(const QString& source) {
    const QString query = search_->edit()->text().trimmed();
    if (query.isEmpty()) {
        return;
    }
    const bool store = source == QLatin1String("msstore");
    const QString key = store ? query + QStringLiteral(" msstore") : query;
    live_query_ = key;
    live_hits_.clear();
    if (store && !service_.online()) {
        live_busy_ = false;
        refresh_grid();
        live_state_->setText(
            QStringLiteral("Windows is off: start it to search the Microsoft Store"));
        Q_EMIT start_requested();
        return;
    }
    live_busy_ = true;
    refresh_grid();
    PackagesService::FindQuery find;
    find.query = query;
    find.live = true;
    find.source = source;
    service_.find(
        find, [this, key](const PackagesService::Reply<QVector<PackagesService::Found>>& reply) {
            if (live_query_ != key) {
                return;
            }
            live_busy_ = false;
            live_hits_.clear();
            for (const auto& found : reply.value) {
                if (!found.from_catalog) {
                    live_hits_.push_back({found.id, found.name, found.version, found.source, {}});
                    names_.insert(found.id.toLower(), found.name);
                    if (!found.publisher.isEmpty()) {
                        names_.insert(QStringLiteral("publisher/") + found.id.toLower(),
                                      found.publisher);
                    }
                }
            }
            refresh_grid();
            if (!reply.ok() && reply.failure != PackagesService::Failure::NoMatch) {
                live_state_->setText(reply.failure == PackagesService::Failure::Offline
                                         ? QStringLiteral("winget's index is not here yet and "
                                                          "Windows is off: start it to search")
                                         : reply.error);
                if (reply.failure == PackagesService::Failure::Offline) {
                    Q_EMIT start_requested();
                }
            }
        });
}

void PackagesPage::refresh_queue() {
    const auto& queue = service_.queue();
    queue_count_->setText(QString::number(queue.size()));
    queue_clear_->setEnabled(!queue.isEmpty());
    while (QLayoutItem* item = queue_list_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    int updates = 0;
    for (const auto& ref : queue) {
        auto* row = new QWidget;
        row->setObjectName(QStringLiteral("PkQueueItem"));
        row->setAttribute(Qt::WA_StyledBackground);
        row->setAttribute(Qt::WA_Hover);
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(6, 6, 6, 6);
        line->setSpacing(9);
        const QString name = name_of(ref.id);
        auto* tile = new PackageTile(PackageTile::Size::Small, name, color_of(ref.id));
        logos_->apply(tile, ref.id, ref.source);
        line->addWidget(tile);
        auto* who = new QVBoxLayout;
        who->setSpacing(0);
        // Elided, with the whole text as a tooltip, rather than cut at the panel's edge.
        auto* title = new ui::ElidedLabel(name);
        title->setObjectName(QStringLiteral("PkQueueName"));
        who->addWidget(title);
        const pkg::Installed* have = service_.installed_entry(ref.id);
        QLabel* version = nullptr;
        if (have != nullptr && have->has_update() && ref.version.isEmpty()) {
            version =
                pk_label(QStringLiteral("update %1 → %2").arg(have->installed, have->available),
                         "PkQueueVersion");
            Widgets::set_flag(version, "tone", QStringLiteral("amber"));
            ++updates;
        } else {
            QString text = ref.version.isEmpty() ? QStringLiteral("latest")
                                                 : QStringLiteral("version %1").arg(ref.version);
            // A package of a family says which build it is: German, MSIX package.
            if (const auto index = service_.winget().index()) {
                if (const auto* entry = index->find(ref.id);
                    entry != nullptr && !entry->build.isEmpty()) {
                    text += QStringLiteral(" · %1").arg(PackagesService::build_label(entry->build));
                }
            }
            version = new ui::ElidedLabel(text);
            version->setObjectName(QStringLiteral("PkQueueVersion"));
        }
        version->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        who->addWidget(version);
        line->addLayout(who, 1);
        auto* remove = new QPushButton(QStringLiteral("×"));
        remove->setObjectName(QStringLiteral("PkQueueRemove"));
        remove->setCursor(Qt::PointingHandCursor);
        remove->setToolTip(QStringLiteral("Remove %1").arg(name));
        const QString id = ref.id;
        connect(remove, &QPushButton::clicked, this, [this, id] {
            QMetaObject::invokeMethod(
                this, [this, id] { service_.remove_from_queue(id); }, Qt::QueuedConnection);
        });
        line->addWidget(remove);
        queue_list_->addWidget(row);
    }
    if (queue.isEmpty()) {
        auto* empty = pk_label(QStringLiteral("Pick packages on the left.\nThey install together, "
                                              "one after another, in Windows."),
                               "PkQueueEmpty");
        empty->setAlignment(Qt::AlignCenter);
        empty->setWordWrap(true);
        queue_list_->addWidget(empty);
    }
    queue_list_->addStretch(1);

    const QString user = service_.user_name();
    scope_->set_options({{user, {}, static_cast<int>(pkg::Scope::Default)},
                         {QStringLiteral("All users"), {}, static_cast<int>(pkg::Scope::Machine)}});
    scope_->set_current(static_cast<int>(
        service_.queue_scope() == pkg::Scope::Machine ? pkg::Scope::Machine : pkg::Scope::Default));
    scope_->setToolTip(QStringLiteral("%1: installs run as %1, elevated only when a package needs "
                                      "it. All users: elevated, for everyone on this Windows.")
                           .arg(user));
    {
        const QSignalBlocker block(interactive_);
        interactive_->setChecked(service_.queue_interactive());
    }
    command_->set_command(queue.isEmpty() ? QStringLiteral("lsw pkg install <id>...")
                                          : service_.queue_request().command_line());

    const int installs = static_cast<int>(queue.size()) - updates;
    QString text = QStringLiteral("Install");
    if (installs > 0 && updates > 0) {
        text = QStringLiteral("Install %1, update %2").arg(installs).arg(updates);
    } else if (updates > 0) {
        text = QStringLiteral("Update %1").arg(updates);
    } else if (installs > 0) {
        text = QStringLiteral("Install %1").arg(installs);
    }
    if (service_.queue_waits_for_windows()) {
        text = QStringLiteral("Waits for Windows…");
    } else if (!queue.isEmpty() && !service_.online()) {
        text = QStringLiteral("Start Windows and %1").arg(text.left(1).toLower() + text.mid(1));
    }
    set_install_text(text);
    const bool blocked =
        service_.status().too_old || (service_.status().known && !service_.status().available);
    go_->setEnabled(!queue.isEmpty() && !service_.queue_waits_for_windows() && !blocked);
    save_pack_->setEnabled(!queue.isEmpty());
}

void PackagesPage::set_install_text(const QString& text) {
    // Install beside Save as pack while it fits; a longer one ("Start Windows and install 3")
    // gets the row to itself above it, and elides only past the whole width.
    const int room = kQueueWidth - 2 * kQueueFootMargin;
    go_->setText(text);
    go_->setToolTip({});
    const int frame = go_->sizeHint().width() - go_->fontMetrics().horizontalAdvance(text);
    const bool alone =
        save_pack_->sizeHint().width() + queue_foot_->horizontalSpacing() + go_->sizeHint().width() >
        room;
    queue_foot_->removeWidget(save_pack_);
    queue_foot_->removeWidget(go_);
    if (alone) {
        queue_foot_->addWidget(go_, 0, 0, 1, 2);
        queue_foot_->addWidget(save_pack_, 1, 0, 1, 2);
    } else {
        queue_foot_->addWidget(save_pack_, 0, 0);
        queue_foot_->addWidget(go_, 0, 1);
    }
    if (go_->sizeHint().width() > room) {
        go_->setText(go_->fontMetrics().elidedText(text, Qt::ElideRight, room - frame));
        go_->setToolTip(text);
    }
}

QString PackagesPage::summary() const {
    if (!service_.online()) {
        return QStringLiteral("Windows is off · search, browse and details work without it");
    }
    const pkg::Status& status = service_.status();
    if (status.too_old) {
        return QStringLiteral("LSW in Windows is too old for Packages");
    }
    if (!status.known) {
        return QStringLiteral("asking winget in Windows…");
    }
    if (!status.available) {
        return QStringLiteral("winget is not available in Windows");
    }
    switch (view_) {
    case View::Installed:
    case View::Updates:
        if (!service_.installed_loaded()) {
            return QStringLiteral("asking winget what is installed…");
        }
        return QStringLiteral("%1 in Windows · %2 known to winget · checked %3")
            .arg(service_.installed().size())
            .arg(service_.managed_count())
            .arg(age(service_.installed_checked_at()));
    case View::Activity:
        return QStringLiteral("jobs run in Windows: closing this window does not stop them");
    case View::Packs:
        return QStringLiteral("a pack is a list of package ids, with versions where pinned, kept "
                              "in ~/.config/lsw/packs");
    case View::Discover:
    case View::Details:
        break;
    }
    QStringList sources;
    for (const auto& source : status.sources) {
        sources << source.name;
    }
    QStringList parts{QStringLiteral("winget %1").arg(status.winget_version)};
    if (!sources.isEmpty()) {
        parts << QStringLiteral("sources %1").arg(sources.join(QStringLiteral(", ")));
    }
    QDateTime refreshed;
    for (const auto& source : status.sources) {
        if (source.refreshed_at.isValid() &&
            (!refreshed.isValid() || source.refreshed_at > refreshed)) {
            refreshed = source.refreshed_at;
        }
    }
    if (refreshed.isValid()) {
        parts << QStringLiteral("catalog refreshed %1").arg(age(refreshed.toLocalTime()));
    }
    return parts.join(QStringLiteral(" · "));
}

QStringList PackagesPage::status_facts() const {
    const pkg::Status& status = service_.status();
    QStringList facts;
    facts << (status.available ? QStringLiteral("winget %1 in Windows").arg(status.winget_version)
                               : QStringLiteral("winget not available"));
    facts << QStringLiteral("catalog LSW picks + winget's index on this computer");
    facts << QStringLiteral("runs as %1, elevated only when a package needs it")
                 .arg(service_.user_name());
    return facts;
}

void PackagesPage::import_pack() {
    show_view(View::Packs);
    packs_->import_pack();
}

void PackagesPage::save_queue_as_pack() {
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, QStringLiteral("Save as pack"),
                              QStringLiteral("Name of the pack"), QLineEdit::Normal, {}, &ok)
            .trimmed();
    if (!ok || name.isEmpty()) {
        return;
    }
    const auto reply = service_.save_queue_as_pack(name, QStringLiteral("Saved from the queue."));
    if (!reply.ok()) {
        QMessageBox::warning(this, QStringLiteral("Save as pack"), reply.error);
        return;
    }
    show_view(View::Packs);
}

}  // namespace lsw::host::manager
