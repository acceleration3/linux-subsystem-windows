#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/ui/elided_label.hpp"
#include "lsw/host/ui/segmented_control.hpp"
#include "lsw/host/ui/sort_item.hpp"
#include "lsw/host/ui/table_header.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace lsw::host::manager {

namespace {

using services::PackagesService;
using Shown = PackagesService::Shown;
using Verb = services::pkg::Request::Verb;
using ui::LineIcon;
using ui::Theme;
using ui::Widgets;
namespace pkg = services::pkg;

QWidget* cell(QWidget* content, int left = 12) {
    auto* holder = new QWidget;
    auto* line = new QHBoxLayout(holder);
    line->setContentsMargins(left, 0, 12, 0);
    line->setSpacing(6);
    line->addWidget(content, 1, Qt::AlignVCenter);
    return holder;
}

QLabel* version_cell(const QString& text, bool up) {
    auto* label = new ui::ElidedLabel(text);
    label->setObjectName(QStringLiteral("PkTableVersion"));
    label->setToolTip(text);
    if (up) {
        Widgets::set_flag(label, "tone", QStringLiteral("amber"));
    }
    return label;
}

QString owner_note(const pkg::Installed& entry) {
    if (PackagesService::lsw_own(entry)) {
        return QStringLiteral("LSW keeps this one current");
    }
    return QStringLiteral("winget can't update it");
}

}  // namespace

bool show_unavailable(const PackagesService& service, bool running, StateBox* state,
                      QObject* receiver, const std::function<void()>& start,
                      const std::function<void()>& update, const std::function<void()>& bootstrap) {
    state->clear_buttons();
    const pkg::Status& status = service.status();
    if (!service.online()) {
        state->set_shape(LineIcon::Shape::Packages);
        state->set_text(running ? QStringLiteral("Windows is starting")
                                : QStringLiteral("Windows is off"),
                        QStringLiteral("Searching the catalog works now. Installing, and anything "
                                       "that asks winget, waits for Windows to start. The queue is "
                                       "kept."));
        if (!running) {
            QObject::connect(state->add_button(QStringLiteral("Start Windows"), Theme::Role::kGo),
                             &QPushButton::clicked, receiver, start);
        }
        return true;
    }
    if (status.too_old) {
        state->set_shape(LineIcon::Shape::Down);
        state->set_text(
            QStringLiteral("LSW in Windows is too old for Packages"),
            QStringLiteral("Its agent predates Packages. Update LSW in Windows and this "
                           "page fills in."));
        QObject::connect(
            state->add_button(QStringLiteral("Update LSW in Windows"), Theme::Role::kPrimary),
            &QPushButton::clicked, receiver, update);
        return true;
    }
    if (status.known && !status.available) {
        state->set_shape(LineIcon::Shape::Down);
        state->set_text(
            QStringLiteral("Windows has no winget yet"),
            QStringLiteral("winget comes with App Installer, which a trimmed image or a "
                           "Windows that has not reached the Store yet may lack. LSW "
                           "can install it from GitHub's release of "
                           "microsoft/winget-cli, with its VCLibs and UI.Xaml "
                           "dependencies.") +
                (status.reason.isEmpty() ? QString{} : QStringLiteral("\n\n") + status.reason));
        auto* what = state->add_button(QStringLiteral("What gets installed"), Theme::Role::kQuiet);
        what->setToolTip(QStringLiteral(
            "Microsoft.DesktopAppInstaller (App Installer, which carries winget), "
            "Microsoft.VCLibs.140.00.UWPDesktop and Microsoft.UI.Xaml.2.8, from the latest "
            "release of github.com/microsoft/winget-cli."));
        QObject::connect(what, &QPushButton::clicked, receiver, [what] {
            QMessageBox::information(what->window(), QStringLiteral("What gets installed"),
                                     what->toolTip());
        });
        QObject::connect(
            state->add_button(QStringLiteral("Install App Installer"), Theme::Role::kPrimary),
            &QPushButton::clicked, receiver, bootstrap);
        return true;
    }
    if (!status.known) {
        state->set_shape(LineIcon::Shape::Packages);
        state->set_text(QStringLiteral("Asking winget in Windows…"), QString{});
        return true;
    }
    return false;
}

PackagesInstalledView::PackagesInstalledView(PackagesService& service, Kind kind,
                                             QWidget* parent)
    : QWidget(parent), service_(service), kind_(kind),
      shown_(kind == Kind::Updates ? Shown::Updates : Shown::All) {
    const bool updates = kind_ == Kind::Updates;
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    stack_ = new QStackedWidget;
    root->addWidget(stack_);

    auto* content = new QWidget;
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    auto* tools = new QWidget;
    tools->setObjectName(QStringLiteral("PkTools"));
    tools->setAttribute(Qt::WA_StyledBackground);
    auto* tools_row = new QHBoxLayout(tools);
    tools_row->setContentsMargins(14, 10, 14, 10);
    tools_row->setSpacing(8);
    filter_ = new SearchField(updates ? QStringLiteral("Filter updates")
                                      : QStringLiteral("Filter installed"),
                              true);
    filter_->setFixedWidth(300);
    tools_row->addWidget(filter_, 0, Qt::AlignVCenter);
    connect(filter_->edit(), &QLineEdit::textChanged, this, &PackagesInstalledView::rebuild);
    if (updates) {
        tools_row->addStretch(1);
        update_all_ = Widgets::button(QStringLiteral("Update all"), Theme::Role::kPrimary);
        tools_row->addWidget(update_all_);
        connect(update_all_, &QPushButton::clicked, this, [this] {
            pkg::Request request;
            request.verb = Verb::Upgrade;
            request.all = true;
            service_.run(request, [this](const PackagesService::Reply<QString>& reply) {
                if (reply.ok()) {
                    Q_EMIT activity_requested();
                } else {
                    QMessageBox::warning(this, QStringLiteral("Update all"), reply.error);
                }
            });
        });
    } else {
        filters_ = new ui::SegmentedControl;
        filters_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        tools_row->addWidget(filters_, 0, Qt::AlignVCenter);
        tools_row->addStretch(1);
        connect(filters_, &ui::SegmentedControl::chosen, this,
                [this](const QVariant& value) { set_shown(static_cast<Shown>(value.toInt())); });
    }
    column->addWidget(tools);

    // Installed names the version Windows has; Updates puts it beside the one winget offers.
    table_ = new QTableWidget(0, 6);
    Theme::rows_table(table_,
                      {QString{}, QStringLiteral("NAME"),
                       updates ? QStringLiteral("INSTALLED") : QStringLiteral("VERSION"),
                       QStringLiteral("AVAILABLE"), QStringLiteral("SOURCE"), QString{}},
                      updates ? QStringLiteral("packages-updates")
                              : QStringLiteral("packages-installed"),
                      {34, 360, 140, 140, 90, 150}, {0, 5});
    table_->setColumnHidden(3, !updates);
    table_->setProperty("controls", true);
    table_->horizontalHeader()->setStretchLastSection(true);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* rows = new QWidget;
    auto* rows_column = new QVBoxLayout(rows);
    rows_column->setContentsMargins(0, 0, 0, 0);
    rows_column->setSpacing(0);
    rows_column->addWidget(table_);
    empty_ = pk_label({}, "PkNone");
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setVisible(false);
    rows_column->addWidget(empty_);
    rows_column->addStretch(1);
    scroll->setWidget(rows);
    column->addWidget(scroll, 1);

    foot_ = new QWidget;
    foot_->setObjectName(QString::fromLatin1(Theme::Role::kApplyBar));
    foot_->setAttribute(Qt::WA_StyledBackground);
    auto* foot_row = new QHBoxLayout(foot_);
    foot_row->setContentsMargins(14, 8, 14, 8);
    foot_row->setSpacing(10);
    foot_count_ = pk_label({}, "PkSelected");
    foot_row->addWidget(foot_count_);
    foot_diffs_ = pk_label({}, "PkDiffs");
    foot_diffs_->setTextFormat(Qt::RichText);
    foot_diffs_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    foot_row->addWidget(foot_diffs_, 1);
    foot_pin_ = Widgets::button(updates ? QStringLiteral("Skip these") : QStringLiteral("Pin"),
                                Theme::Role::kQuiet);
    foot_pin_->setToolTip(updates ? QStringLiteral("Pin them at the version they have")
                                  : QStringLiteral("Keep them at the version they have"));
    if (updates) {
        foot_update_ = Widgets::button(QStringLiteral("Update"), Theme::Role::kPrimary);
        foot_row->addWidget(foot_pin_);
        foot_row->addWidget(foot_update_);
        connect(foot_update_, &QPushButton::clicked, this, [this] {
            QStringList ids;
            for (const auto& id : selected_) {
                if (const auto* entry = service_.installed_entry(id);
                    entry != nullptr && entry->has_update()) {
                    ids << id;
                }
            }
            run(Verb::Upgrade, ids);
        });
    } else {
        auto* remove = Widgets::button(QStringLiteral("Uninstall"), Theme::Role::kQuiet);
        foot_row->addWidget(remove);
        foot_row->addWidget(foot_pin_);
        connect(remove, &QPushButton::clicked, this, [this] {
            const QStringList ids = selected_;
            if (QMessageBox::question(this, QStringLiteral("Uninstall"),
                                      QStringLiteral("Uninstall %1 package(s) from Windows?\n\n%2")
                                          .arg(ids.size())
                                          .arg(ids.join(QLatin1Char('\n')))) ==
                QMessageBox::Yes) {
                run(Verb::Uninstall, ids);
            }
        });
    }
    connect(foot_pin_, &QPushButton::clicked, this, [this] {
        for (const auto& id : selected_) {
            pin(id, true);
        }
    });
    foot_->setVisible(false);
    column->addWidget(foot_);
    stack_->addWidget(content);

    state_ = new StateBox(LineIcon::Shape::Packages);
    stack_->addWidget(state_);

    connect(&service_, &PackagesService::installed_changed, this, &PackagesInstalledView::rebuild);
    connect(&service_, &PackagesService::status_changed, this, &PackagesInstalledView::rebuild);
    connect(&service_, &PackagesService::online_changed, this, &PackagesInstalledView::rebuild);
    rebuild();
}

void PackagesInstalledView::set_shown(Shown shown) {
    if (kind_ == Kind::Updates || shown == Shown::Updates || shown_ == shown) {
        return;
    }
    shown_ = shown;
    rebuild();
}

void PackagesInstalledView::set_guest_running(bool running) {
    running_ = running;
    rebuild();
}

QStringList PackagesInstalledView::selected() const {
    return selected_;
}

void PackagesInstalledView::select(const QStringList& ids) {
    selected_ = ids;
    rebuild();
}

void PackagesInstalledView::run(Verb verb, const QStringList& ids) {
    if (ids.isEmpty()) {
        return;
    }
    pkg::Request request;
    request.verb = verb;
    for (const auto& id : ids) {
        request.refs.push_back({id, {}, {}});
    }
    service_.run(request, [this](const PackagesService::Reply<QString>& reply) {
        if (reply.ok()) {
            selected_.clear();
            Q_EMIT activity_requested();
        } else {
            QMessageBox::warning(this, QStringLiteral("Packages"), reply.error);
        }
    });
}

void PackagesInstalledView::pin(const QString& id, bool on) {
    pkg::Request request;
    request.verb = on ? Verb::Pin : Verb::Unpin;
    request.refs = {{id, {}, {}}};
    service_.run(request, [this](const PackagesService::Reply<QString>& reply) {
        if (!reply.ok()) {
            QMessageBox::warning(this, QStringLiteral("Pin"), reply.error);
        }
    });
}

void PackagesInstalledView::export_as_pack() {
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Export as pack"),
        QStringLiteral("Save what winget sees installed as the pack:"), QLineEdit::Normal,
        QStringLiteral("This Windows on %1")
            .arg(QDate::currentDate().toString(QStringLiteral("d MMM"))),
        &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    service_.save_installed_as_pack(
        name.trimmed(),
        QStringLiteral("Everything this Windows had on %1, saved from Installed.")
            .arg(QDate::currentDate().toString(QStringLiteral("d MMM yyyy"))),
        [this](const PackagesService::Reply<pkg::Pack>& reply) {
            if (reply.ok()) {
                QMessageBox::information(this, QStringLiteral("Export as pack"),
                                         QStringLiteral("Saved %1, %2 packages, with your packs.")
                                             .arg(reply.value.name)
                                             .arg(reply.value.packages.size()));
            } else {
                QMessageBox::warning(this, QStringLiteral("Export as pack"), reply.error);
            }
        });
}

void PackagesInstalledView::rebuild() {
    if (show_unavailable(
            service_, running_, state_, this, [this] { Q_EMIT start_requested(); },
            [this] { Q_EMIT update_requested(); },
            [this] {
                service_.bootstrap([this](const PackagesService::Reply<QString>& r) {
                    if (r.ok()) {
                        Q_EMIT activity_requested();
                    }
                });
            })) {
        stack_->setCurrentWidget(state_);
        return;
    }
    stack_->setCurrentIndex(0);
    const bool loaded = service_.installed_loaded();
    const bool updates_view = kind_ == Kind::Updates;
    const auto count = [loaded](int n) { return loaded ? QString::number(n) : QString{}; };
    if (filters_ != nullptr) {
        filters_->set_options({
            {QStringLiteral("All"), count(static_cast<int>(service_.installed().size())),
             static_cast<int>(Shown::All)},
            {QStringLiteral("Pinned"), count(service_.pinned_count()),
             static_cast<int>(Shown::Pinned)},
            {QStringLiteral("Not from winget"), count(service_.unmanaged_count()),
             static_cast<int>(Shown::NotFromWinget)},
        });
        filters_->set_current(static_cast<int>(shown_ == Shown::Managed ? Shown::All : shown_));
    }
    if (update_all_ != nullptr) {
        const int updates = service_.update_count();
        update_all_->setText(updates > 0 ? QStringLiteral("Update all %1").arg(updates)
                                         : QStringLiteral("Update all"));
        update_all_->setEnabled(updates > 0);
    }

    const QVector<pkg::Installed> rows = service_.installed_shown(
        updates_view ? Shown::Updates : shown_ == Shown::Managed ? Shown::All : shown_,
        filter_->edit()->text());
    QStringList still;
    for (const auto& id : selected_) {
        if (std::any_of(rows.begin(), rows.end(),
                        [&](const pkg::Installed& e) { return e.id == id; })) {
            still << id;
        }
    }
    selected_ = still;

    table_->setSortingEnabled(false);
    table_->clearContents();
    table_->setRowCount(static_cast<int>(rows.size()));
    for (int row = 0; row < rows.size(); ++row) {
        const pkg::Installed& entry = rows[row];
        const QString id = entry.id;
        const QString color = service_.catalog().color_of(entry.id);

        auto* check = new QCheckBox;
        check->setEnabled(entry.managed && !PackagesService::lsw_own(entry));
        check->setChecked(selected_.contains(id));
        connect(check, &QCheckBox::toggled, this, [this, id](bool on) {
            if (on && !selected_.contains(id)) {
                selected_ << id;
            } else if (!on) {
                selected_.removeAll(id);
            }
            refresh_selection();
        });
        auto* check_box = new QWidget;
        auto* check_row = new QHBoxLayout(check_box);
        check_row->setContentsMargins(0, 0, 0, 0);
        check_row->addWidget(check, 0, Qt::AlignCenter);
        table_->setCellWidget(row, 0, check_box);
        table_->setItem(row, 0, new ui::SortItem(QString{}, std::nullopt, row));

        auto* name_box = new QWidget;
        auto* name_row = new QHBoxLayout(name_box);
        name_row->setContentsMargins(12, 4, 12, 4);
        name_row->setSpacing(10);
        name_row->addWidget(new PackageTile(PackageTile::Size::Small, entry.name, color));
        auto* who = new QVBoxLayout;
        who->setSpacing(0);
        auto* name_line = new QHBoxLayout;
        name_line->setSpacing(6);
        auto* name = new ui::ElidedLabel(entry.name);
        name->setObjectName(QStringLiteral("PkTableName"));
        name->setToolTip(entry.name);
        name_line->addWidget(name, 1);
        if (entry.pin.pinned) {
            name_line->addWidget(pk_label(entry.pin.version.isEmpty()
                                              ? QStringLiteral("pinned")
                                              : QStringLiteral("pinned %1").arg(entry.pin.version),
                                          "PkPin"));
        }
        who->addLayout(name_line);
        auto* id_label =
            pk_label(entry.managed ? entry.id : QStringLiteral("not from winget"), "PkTableId");
        id_label->setToolTip(entry.id);
        who->addWidget(id_label);
        name_row->addLayout(who, 1);
        table_->setCellWidget(row, 1, name_box);
        table_->setItem(row, 1, new ui::SortItem(QString{}, std::nullopt, row, entry.name));

        table_->setCellWidget(row, 2, cell(version_cell(entry.installed, false)));
        table_->setItem(row, 2, new ui::SortItem(QString{}, std::nullopt, row, entry.installed));
        const QString available =
            entry.held() ? entry.available + QStringLiteral(" held") : entry.available;
        table_->setCellWidget(row, 3, cell(version_cell(available, entry.has_update())));
        table_->setItem(row, 3, new ui::SortItem(QString{}, std::nullopt, row, available));
        auto* source =
            pk_label(entry.managed ? entry.source : QStringLiteral("Windows"), "PkSource");
        Widgets::set_flag(source, "kind",
                          !entry.managed                             ? QStringLiteral("arp")
                          : entry.source == QLatin1String("msstore") ? QStringLiteral("ms")
                                                                     : QString{});
        table_->setCellWidget(row, 4, cell(source));
        table_->setItem(row, 4, new ui::SortItem(QString{}, std::nullopt, row, source->text()));

        auto* actions = new QWidget;
        auto* acts = new QHBoxLayout(actions);
        acts->setContentsMargins(8, 0, 12, 0);
        acts->setSpacing(4);
        acts->addStretch(1);
        if (!entry.managed || PackagesService::lsw_own(entry)) {
            acts->addWidget(Widgets::meta(owner_note(entry)));
        } else {
            if (updates_view && entry.has_update()) {
                auto* update = Widgets::button(QStringLiteral("Update"));
                Widgets::compact(update);
                connect(update, &QPushButton::clicked, this,
                        [this, id] { run(Verb::Upgrade, {id}); });
                acts->addWidget(update);
            } else if (entry.pin.pinned) {
                auto* unpin = Widgets::button(QStringLiteral("Unpin"), Theme::Role::kQuiet);
                Widgets::compact(unpin);
                connect(unpin, &QPushButton::clicked, this, [this, id] { pin(id, false); });
                acts->addWidget(unpin);
            }
            auto* more = Widgets::button(QStringLiteral("···"), Theme::Role::kQuiet);
            Widgets::compact(more);
            more->setToolTip(QStringLiteral("More for %1").arg(entry.name));
            auto* menu = new QMenu(more);
            menu->addAction(QStringLiteral("Details"), this,
                            [this, id] { Q_EMIT details_requested(id); });
            if (entry.pin.pinned) {
                menu->addAction(QStringLiteral("Unpin"), this, [this, id] { pin(id, false); });
            } else {
                menu->addAction(updates_view ? QStringLiteral("Skip this update")
                                             : QStringLiteral("Pin at %1").arg(entry.installed),
                                this, [this, id] { pin(id, true); });
            }
            if (!updates_view) {
                menu->addSeparator();
                menu->addAction(QStringLiteral("Uninstall…"), this, [this, id, name = entry.name] {
                    if (QMessageBox::question(
                            this, QStringLiteral("Uninstall"),
                            QStringLiteral("Uninstall %1 from Windows?").arg(name)) ==
                        QMessageBox::Yes) {
                        run(Verb::Uninstall, {id});
                    }
                });
            }
            connect(more, &QPushButton::clicked, more,
                    [more, menu] { menu->popup(more->mapToGlobal(QPoint(0, more->height()))); });
            acts->addWidget(more);
        }
        table_->setCellWidget(row, 5, actions);
        table_->setItem(row, 5, new ui::SortItem(QString{}, std::nullopt, row));
    }
    Theme::fit_rows(table_);
    ui::TableHeader::refresh(table_->horizontalHeader());
    table_->setVisible(!rows.isEmpty());
    empty_->setVisible(rows.isEmpty());
    empty_->setText(!loaded         ? QStringLiteral("Asking winget what is installed…")
                    : !filter_->edit()->text().trimmed().isEmpty() ? QStringLiteral("Nothing matches.")
                    : updates_view                                 ? QStringLiteral("Everything is up to date.")
                    : shown_ == Shown::Pinned                      ? QStringLiteral("Nothing is pinned.")
                                                                   : QStringLiteral("Nothing matches."));
    refresh_selection();
}

void PackagesInstalledView::refresh_selection() {
    QStringList diffs;
    int updatable = 0;
    for (const auto& id : selected_) {
        const pkg::Installed* entry = service_.installed_entry(id);
        if (entry == nullptr) {
            continue;
        }
        if (kind_ == Kind::Updates && entry->has_update()) {
            ++updatable;
            diffs << QStringLiteral(
                         "%1 <span style=\"color:#646d7e;text-decoration:line-through\">%2</span> "
                         "<span style=\"color:#ff9f45\">%3</span>")
                         .arg(entry->name.toHtmlEscaped(), entry->installed.toHtmlEscaped(),
                              entry->available.toHtmlEscaped());
        } else {
            diffs << entry->name.toHtmlEscaped();
        }
    }
    foot_->setVisible(!selected_.isEmpty());
    foot_count_->setText(QStringLiteral("%1 SELECTED").arg(selected_.size()));
    foot_diffs_->setText(diffs.join(QStringLiteral("&nbsp;&nbsp;&nbsp;")));
    if (foot_update_ != nullptr) {
        foot_update_->setText(updatable > 0 ? QStringLiteral("Update %1").arg(updatable)
                                            : QStringLiteral("Update"));
        foot_update_->setEnabled(updatable > 0);
    }
}

}  // namespace lsw::host::manager
