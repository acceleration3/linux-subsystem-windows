#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/ui/flow_layout.hpp"
#include "lsw/host/ui/key_values.hpp"
#include "lsw/host/ui/panel.hpp"
#include "lsw/host/ui/status_pill.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace lsw::host::manager {

namespace {

using services::PackagesService;
using ui::Theme;
using ui::Widgets;
namespace pkg = services::pkg;

QString manifest_url(const QString& id) {
    const QStringList parts = id.split(QLatin1Char('.'));
    if (parts.size() < 2 || id.isEmpty() || !id.at(0).isLetter()) {
        return {};
    }
    return QStringLiteral("https://github.com/microsoft/winget-pkgs/tree/master/manifests/%1/%2")
        .arg(id.at(0).toLower())
        .arg(parts.join(QLatin1Char('/')));
}

QPushButton* version_chip(const QString& text, bool on) {
    auto* chip = new QPushButton(text);
    chip->setObjectName(QStringLiteral("PkVersionChip"));
    chip->setCheckable(true);
    chip->setChecked(on);
    chip->setCursor(Qt::PointingHandCursor);
    return chip;
}

QLabel* link(const QString& text, const QString& url) {
    auto* label = new QLabel(QStringLiteral("<a href=\"%1\" style=\"color:#9aa3b4\">%2</a>")
                                 .arg(url.toHtmlEscaped(), text.toHtmlEscaped()));
    label->setTextFormat(Qt::RichText);
    label->setOpenExternalLinks(true);
    label->setToolTip(url);
    return label;
}

}  // namespace

PackageDetailsView::PackageDetailsView(PackagesService& service, QWidget* parent)
    : QWidget(parent), service_(service) {
    root_ = new QVBoxLayout(this);
    root_->setContentsMargins(0, 0, 0, 0);
    root_->setSpacing(0);
    connect(&service_, &PackagesService::installed_changed, this, [this] {
        if (!id_.isEmpty() && isVisible()) {
            render();
        }
    });
    // Windows coming up adds what it has installed, or answers what the index could not.
    connect(&service_, &PackagesService::online_changed, this, [this](bool online) {
        if (online && !id_.isEmpty() && (!details_ || !service_.installed_loaded())) {
            load(details_.has_value() && !details_->versions.isEmpty());
        }
    });
}

void PackageDetailsView::show_package(const QString& id, const QString& source) {
    id_ = id;
    source_ = source;
    details_.reset();
    error_.clear();
    chosen_version_.clear();
    all_versions_ = false;
    render();
    load(true);
}

QString PackageDetailsView::terminal_command() const {
    pkg::Request request;
    request.refs = {
        {id_, chosen_version_, source_ == QLatin1String("winget") ? QString{} : source_}};
    return request.command_line();
}

void PackageDetailsView::load(bool versions) {
    if (id_.isEmpty() || (!service_.online() && source_ == QLatin1String("msstore"))) {
        return;
    }
    loading_ = true;
    const QString id = id_;
    service_.show(id, source_, versions,
                  [this, id](const PackagesService::Reply<pkg::Details>& reply) {
                      if (id != id_) {
                          return;
                      }
                      loading_ = false;
                      if (reply.ok()) {
                          details_ = reply.value;
                          error_.clear();
                      } else {
                          error_ = reply.error;
                      }
                      render();
                  });
}

void PackageDetailsView::install() {
    pkg::Request request;
    request.refs = {
        {id_, chosen_version_, source_ == QLatin1String("winget") ? QString{} : source_}};
    service_.run(request, [this](const PackagesService::Reply<QString>& reply) {
        if (reply.ok()) {
            Q_EMIT activity_requested();
        } else if (reply.failure == PackagesService::Failure::Offline) {
            service_.add_to_queue({id_, chosen_version_, {}});
            service_.run_queue();
        } else {
            QMessageBox::warning(this, QStringLiteral("Install"), reply.error);
        }
    });
}

void PackageDetailsView::render() {
    if (body_ != nullptr) {
        // Hidden at once: until the event loop deletes it, it would still paint under the new one.
        body_->hide();
        root_->removeWidget(body_);
        body_->deleteLater();
    }
    body_ = new QWidget;
    auto* column = new QVBoxLayout(body_);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    root_->addWidget(body_);

    const pkg::CatalogEntry* entry = service_.catalog().find(id_);
    const pkg::Installed* have = service_.installed_entry(id_);
    const QString name = details_ && !details_->name.isEmpty() ? details_->name
                         : entry != nullptr                    ? entry->name
                         : have != nullptr                     ? have->name
                                                               : id_;
    const QString publisher = details_ && !details_->publisher.isEmpty() ? details_->publisher
                              : entry != nullptr                         ? entry->publisher
                                                                         : QString{};
    const QString color = service_.catalog().color_of(id_);

    auto* bar = new QWidget;
    bar->setObjectName(QStringLiteral("PkCrumbBar"));
    bar->setAttribute(Qt::WA_StyledBackground);
    auto* bar_row = new QHBoxLayout(bar);
    bar_row->setContentsMargins(10, 8, 14, 8);
    bar_row->setSpacing(2);
    // Each step a button of its own, big enough to hit; the last one is where you are.
    const auto step = [bar_row](const QString& text) {
        auto* button = new QPushButton(text);
        button->setObjectName(QStringLiteral("PkCrumbStep"));
        button->setCursor(Qt::PointingHandCursor);
        button->setFlat(true);
        bar_row->addWidget(button);
        return button;
    };
    const auto separator = [bar_row] {
        auto* mark = new QLabel(QStringLiteral("›"));
        mark->setObjectName(QStringLiteral("PkCrumbSep"));
        bar_row->addWidget(mark);
    };
    auto* back = step(QStringLiteral("‹  Back"));
    back->setObjectName(QStringLiteral("PkCrumbBack"));
    back->setToolTip(QStringLiteral("Back to where you were"));
    connect(back, &QPushButton::clicked, this, &PackageDetailsView::back_requested);
    auto* rule = new QFrame;
    rule->setObjectName(QStringLiteral("PkCrumbRule"));
    rule->setFrameShape(QFrame::VLine);
    bar_row->addSpacing(6);
    bar_row->addWidget(rule);
    bar_row->addSpacing(6);
    auto* discover = step(QStringLiteral("Discover"));
    connect(discover, &QPushButton::clicked, this,
            [this] { Q_EMIT category_requested(QString{}); });
    if (entry != nullptr) {
        separator();
        const QString category = entry->category;
        auto* in = step(category);
        connect(in, &QPushButton::clicked, this,
                [this, category] { Q_EMIT category_requested(category); });
    }
    separator();
    crumb_ = new QLabel(name);
    crumb_->setObjectName(QStringLiteral("PkCrumb"));
    crumb_->setTextFormat(Qt::PlainText);
    bar_row->addWidget(crumb_);
    bar_row->addStretch(1);
    column->addWidget(bar);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* page = new QVBoxLayout(content);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);

    auto* hero = new QWidget;
    hero->setObjectName(QStringLiteral("PkHero"));
    hero->setAttribute(Qt::WA_StyledBackground);
    auto* hero_row = new QHBoxLayout(hero);
    hero_row->setContentsMargins(16, 16, 16, 15);
    hero_row->setSpacing(16);
    auto* tile = new PackageTile(PackageTile::Size::Large, name, color);
    if (logos_ != nullptr) {
        logos_->apply(tile, id_, source_ == QLatin1String("winget") ? QString{} : source_);
    }
    hero_row->addWidget(tile);
    auto* who = new QVBoxLayout;
    who->setSpacing(3);
    auto* hero_name = pk_label(name, "PkHeroName");
    hero_name->setWordWrap(true);
    who->addWidget(hero_name);
    QStringList facts;
    if (!publisher.isEmpty()) {
        facts << publisher.toHtmlEscaped();
    }
    facts << QStringLiteral(
                 "<span style=\"font-family:'JetBrains Mono','DejaVu Sans Mono',monospace;"
                 "font-size:11px;color:#646d7e\">%1</span>")
                 .arg(id_.toHtmlEscaped());
    if (entry != nullptr && !entry->why.isEmpty()) {
        facts << entry->why.toHtmlEscaped();
    } else if (details_ && !details_->short_description.isEmpty() &&
               details_->short_description != details_->description) {
        facts << details_->short_description.toHtmlEscaped();
    }
    auto* sub = pk_label(facts.join(QStringLiteral(" · ")), "PkHeroSub");
    sub->setTextFormat(Qt::RichText);
    // A long short description wraps instead of widening the page past the window.
    sub->setWordWrap(true);
    sub->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    who->addWidget(sub);
    QStringList tags = details_ && !details_->tags.isEmpty() ? details_->tags
                       : entry != nullptr                    ? entry->tags
                                                             : QStringList{};
    if (std::any_of(tags.begin(), tags.end(), &PackagesService::readable_tag)) {
        auto* tag_box = new QWidget;
        auto* tag_row = new ui::FlowLayout(tag_box, ui::FlowLayout::Mode::Wrap, 5, 5);
        tag_row->setContentsMargins(0, 4, 0, 0);
        int shown = 0;
        for (const auto& tag : tags) {
            if (shown == 10) {
                break;
            }
            if (PackagesService::readable_tag(tag)) {
                tag_row->addWidget(pk_label(tag, "PkTag"));
                ++shown;
            }
        }
        who->addWidget(tag_box);
    }
    hero_row->addLayout(who, 1);

    const bool installed = have != nullptr || (details_ && details_->installed);
    const QString installed_version = have != nullptr ? have->installed
                                      : details_ && details_->installed
                                          ? details_->installed->version
                                          : QString{};
    const QString latest = details_ ? details_->version : QString{};
    const bool update = have != nullptr && have->has_update();
    auto* acts = new QHBoxLayout;
    acts->setSpacing(7);
    const bool queued = service_.queued(id_);
    if (!installed || update) {
        auto* queue = Widgets::button(queued ? QStringLiteral("Remove from the queue")
                                             : QStringLiteral("Add to queue"));
        connect(queue, &QPushButton::clicked, this, [this] {
            service_.toggle_queued(
                {id_, chosen_version_, source_ == QLatin1String("winget") ? QString{} : source_});
            render();
        });
        acts->addWidget(queue);
    }
    if (installed) {
        auto* remove = Widgets::button(QStringLiteral("Uninstall"), Theme::Role::kQuiet);
        connect(remove, &QPushButton::clicked, this, [this, name] {
            if (QMessageBox::question(this, QStringLiteral("Uninstall"),
                                      QStringLiteral("Uninstall %1 from Windows?").arg(name)) !=
                QMessageBox::Yes) {
                return;
            }
            pkg::Request request;
            request.verb = pkg::Request::Verb::Uninstall;
            request.refs = {{id_, {}, {}}};
            service_.run(request, [this](const PackagesService::Reply<QString>& reply) {
                if (reply.ok()) {
                    Q_EMIT activity_requested();
                } else {
                    QMessageBox::warning(this, QStringLiteral("Uninstall"), reply.error);
                }
            });
        });
        acts->addWidget(remove);
    }
    if (!installed || update || !chosen_version_.isEmpty()) {
        const QString target = !chosen_version_.isEmpty() ? chosen_version_
                               : update                   ? have->available
                                                          : latest;
        const QString verb = installed && chosen_version_.isEmpty() ? QStringLiteral("Update to")
                                                                    : QStringLiteral("Install");
        auto* go = Widgets::button(target.isEmpty() ? verb.section(QLatin1Char(' '), 0, 0)
                                                    : QStringLiteral("%1 %2").arg(verb, target),
                                   Theme::Role::kPrimary);
        go->setEnabled(!service_.status().too_old);
        connect(go, &QPushButton::clicked, this, &PackageDetailsView::install);
        acts->addWidget(go);
    } else {
        acts->addWidget(ui::StatusPill::make(
            ui::StatusPill::State::Done, QStringLiteral("Installed %1").arg(installed_version)));
    }
    hero_row->addLayout(acts);
    page->addWidget(hero);

    auto* split = new QHBoxLayout;
    split->setContentsMargins(14, 14, 14, 14);
    split->setSpacing(12);
    auto* left = new QVBoxLayout;
    left->setSpacing(12);
    auto* right = new QVBoxLayout;
    right->setSpacing(12);

    auto about = ui::Panel::area(QStringLiteral("About"));
    QString description = details_ ? details_->description : QString{};
    if (description.isEmpty() && entry != nullptr) {
        description =
            QStringLiteral("%1 from %2, for %3: %4.")
                .arg(entry->name, entry->publisher, entry->category.toLower(), entry->why);
    }
    if (description.isEmpty()) {
        description = loading_            ? QStringLiteral("Reading its manifest…")
                      : !error_.isEmpty() ? error_
                                          : QStringLiteral("winget has no description for it.");
    }
    auto* text = pk_label(description, "PkBodyText");
    text->setWordWrap(true);
    about.body->addWidget(text);
    if (entry != nullptr && entry->category == QLatin1String("Hardware")) {
        auto* note = new QLabel(QStringLiteral(
            "It talks to its device over USB: pass the device to Windows on the USB page first."));
        note->setObjectName(QString::fromLatin1(Theme::Role::kCallout));
        note->setWordWrap(true);
        about.body->addWidget(note);
    } else if (entry != nullptr && entry->category == QLatin1String("Gaming")) {
        auto* note = new QLabel(QStringLiteral(
            "Games run on this computer's GPU through accel-virt, each in a window of its own on "
            "your Linux desktop."));
        note->setObjectName(QString::fromLatin1(Theme::Role::kCallout));
        note->setWordWrap(true);
        about.body->addWidget(note);
    }
    left->addWidget(about.frame);

    auto versions = ui::Panel::area(QStringLiteral("Versions"));
    versions.show_caption(QStringLiteral("from the %1 source")
                              .arg(source_.isEmpty() ? QStringLiteral("winget") : source_));
    auto* chips_box = new QWidget;
    auto* chips = new ui::FlowLayout(chips_box, ui::FlowLayout::Mode::Wrap, 6, 6);
    chips->setContentsMargins(0, 0, 0, 0);
    QStringList list = details_ ? details_->versions : QStringList{};
    if (list.isEmpty() && !latest.isEmpty()) {
        list << latest;
    }
    const int limit = all_versions_ ? static_cast<int>(list.size()) : 4;
    for (int i = 0; i < list.size() && i < limit; ++i) {
        const QString& version = list[i];
        const bool on = chosen_version_.isEmpty() ? i == 0 : version == chosen_version_;
        auto* chip =
            version_chip(i == 0 ? QStringLiteral("%1 · latest").arg(version) : version, on);
        connect(chip, &QPushButton::clicked, this, [this, version, i] {
            chosen_version_ = i == 0 ? QString{} : version;
            render();
        });
        chips->addWidget(chip);
    }
    if (list.size() > limit) {
        auto* all = version_chip(QStringLiteral("Show all %1").arg(list.size()), false);
        connect(all, &QPushButton::clicked, this, [this] {
            all_versions_ = true;
            render();
        });
        chips->addWidget(all);
    }
    if (list.isEmpty()) {
        chips->addWidget(Widgets::meta(loading_ ? QStringLiteral("reading its manifest…")
                                       : !error_.isEmpty()
                                           ? error_
                                           : QStringLiteral("winget lists no version for it")));
    }
    versions.body->addWidget(chips_box);
    if (details_ && details_->builds.size() > 1) {
        // Languages and installer kinds are packages of their own in winget: picking one
        // shows it, and the queue and Install take its id.
        auto* build_row = new QHBoxLayout;
        build_row->setSpacing(8);
        build_row->addWidget(pk_label(QStringLiteral("Build"), "PkOption"));
        build_box_ = new QComboBox;
        build_box_->setObjectName(QStringLiteral("PkBuild"));
        for (const auto& build : details_->builds) {
            const QString label = build.build.isEmpty()
                                      ? QStringLiteral("Standard")
                                      : PackagesService::build_label(build.build);
            build_box_->addItem(label, build.id);
            build_box_->setItemData(build_box_->count() - 1, build.id, Qt::ToolTipRole);
            if (build.id.compare(id_, Qt::CaseInsensitive) == 0) {
                build_box_->setCurrentIndex(build_box_->count() - 1);
            }
        }
        build_box_->setMaxVisibleItems(16);
        build_box_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        build_box_->setToolTip(
            QStringLiteral("winget keeps each language and installer of %1 as a package of its "
                           "own; the one picked here is what installs.")
                .arg(name));
        connect(build_box_, &QComboBox::activated, this, [this](int index) {
            const QString id = build_box_->itemData(index).toString();
            if (!id.isEmpty() && id.compare(id_, Qt::CaseInsensitive) != 0) {
                QMetaObject::invokeMethod(
                    this, [this, id] { show_package(id, source_); }, Qt::QueuedConnection);
            }
        });
        build_row->addWidget(build_box_);
        build_row->addWidget(
            Widgets::meta(QStringLiteral("%1 builds").arg(details_->builds.size())));
        build_row->addStretch(1);
        versions.body->addLayout(build_row);
    } else {
        build_box_ = nullptr;
    }
    if (installed) {
        auto* keep =
            new QCheckBox(QStringLiteral("Keep this version: pin it so Update all skips it"));
        keep->setChecked(have != nullptr ? have->pin.pinned : details_ && details_->pin.pinned);
        connect(keep, &QCheckBox::toggled, this, [this](bool on) {
            pkg::Request request;
            request.verb = on ? pkg::Request::Verb::Pin : pkg::Request::Verb::Unpin;
            request.refs = {{id_, on ? chosen_version_ : QString{}, {}}};
            service_.run(request, [this](const PackagesService::Reply<QString>& reply) {
                if (!reply.ok()) {
                    QMessageBox::warning(this, QStringLiteral("Pin"), reply.error);
                }
            });
        });
        versions.body->addWidget(keep);
    }
    left->addWidget(versions.frame);

    auto terminal = ui::Panel::area(QStringLiteral("Same from a terminal"));
    auto* command = new CommandBox;
    command->set_command(terminal_command());
    terminal.body->addWidget(command);
    left->addWidget(terminal.frame);
    left->addStretch(1);

    auto facts_panel = ui::Panel::area(QStringLiteral("Facts"));
    ui::KeyValues kv(facts_panel.body);
    if (!installed && !service_.online()) {
        kv.add(QStringLiteral("Installed"), QStringLiteral("Unknown: Windows is off"));
    } else {
        kv.add(QStringLiteral("Installed"),
               installed ? (installed_version.isEmpty() ? QStringLiteral("Yes") : installed_version)
                         : QStringLiteral("No"),
               installed ? Theme::Tone::kOk : nullptr);
    }
    if (details_ && !details_->release_date.isEmpty()) {
        kv.add(QStringLiteral("Released"),
               QStringLiteral("%1 (%2)").arg(details_->release_date, details_->version));
    }
    if (!publisher.isEmpty()) {
        kv.add(QStringLiteral("Publisher"), publisher);
    }
    if (details_) {
        if (!details_->license.isEmpty()) {
            kv.add(QStringLiteral("License"), details_->license);
        }
        QStringList installer;
        if (!details_->installer_type.isEmpty()) {
            installer << details_->installer_type;
        }
        if (!details_->architectures.isEmpty()) {
            installer << details_->architectures.join(QLatin1Char('/'));
        }
        if (!installer.isEmpty()) {
            kv.add(QStringLiteral("Installer"), installer.join(QStringLiteral(", ")));
        }
        QString scopes;
        if (details_->scopes.contains(QLatin1String("user")) &&
            details_->scopes.contains(QLatin1String("machine"))) {
            scopes = QStringLiteral("One user or all users");
        } else if (details_->scopes.contains(QLatin1String("machine"))) {
            scopes = QStringLiteral("All users");
        } else if (details_->scopes.contains(QLatin1String("user"))) {
            scopes = QStringLiteral("One user");
        }
        if (details_->requires_elevation.value_or(false)) {
            scopes += (scopes.isEmpty() ? QString{} : QStringLiteral(": ")) +
                      QStringLiteral("needs administrator");
        }
        if (!scopes.isEmpty()) {
            kv.add(QStringLiteral("Installs for"), scopes);
        }
    }
    if (entry != nullptr) {
        kv.add(QStringLiteral("Linux"), entry->why.left(1).toUpper() + entry->why.mid(1));
    }
    kv.add(QStringLiteral("Source"), (source_.isEmpty() ? QStringLiteral("winget") : source_) +
                                         (details_ && details_->origin == QLatin1String("index")
                                              ? QStringLiteral(" · manifest read on this computer")
                                              : QString{}));
    if (details_ && !details_->dependencies.isEmpty()) {
        QStringList deps;
        for (const auto& dep : details_->dependencies) {
            deps << dep.id + (dep.installed ? QStringLiteral(" (installed)") : QString{});
        }
        kv.add(QStringLiteral("Depends on"), deps.join(QStringLiteral(", ")));
    }
    // Values wrap: a long dependency list or installer line must not widen the column.
    for (auto* value : facts_panel.frame->findChildren<QLabel*>()) {
        value->setWordWrap(true);
    }
    right->addWidget(facts_panel.frame);

    auto links = ui::Panel::area(QStringLiteral("Links"));
    links.body->setSpacing(7);
    if (details_ && !details_->homepage.isEmpty()) {
        links.body->addWidget(
            link(QUrl(details_->homepage).host().isEmpty()
                     ? details_->homepage
                     : QUrl(details_->homepage).host() + QUrl(details_->homepage).path(),
                 details_->homepage));
    }
    if (details_ && !details_->publisher_url.isEmpty() &&
        details_->publisher_url != details_->homepage) {
        links.body->addWidget(link(QStringLiteral("Publisher's site"), details_->publisher_url));
    }
    if (details_ && !details_->release_notes_url.isEmpty()) {
        links.body->addWidget(link(QStringLiteral("Release notes"), details_->release_notes_url));
    }
    if (details_ && !details_->license_url.isEmpty()) {
        links.body->addWidget(link(QStringLiteral("License"), details_->license_url));
    }
    if (const QString manifest = manifest_url(id_);
        !manifest.isEmpty() && source_ != QLatin1String("msstore")) {
        links.body->addWidget(link(QStringLiteral("Manifest in microsoft/winget-pkgs"), manifest));
    }
    right->addWidget(links.frame);
    right->addStretch(1);

    split->addLayout(left, 135);
    split->addLayout(right, 100);
    page->addLayout(split);
    page->addStretch(1);
    scroll->setWidget(content);
    column->addWidget(scroll, 1);
}

}  // namespace lsw::host::manager
