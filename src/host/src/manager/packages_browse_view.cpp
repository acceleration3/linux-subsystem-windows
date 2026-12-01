#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/services/package_catalog.hpp"
#include "lsw/host/ui/flow_layout.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/toggle_switch.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace lsw::host::manager {

namespace {

using services::PackagesService;
using ui::Theme;
using ui::Widgets;
namespace pkg = services::pkg;

constexpr int kCardWidth = 232;
constexpr int kPageSize = 60;
constexpr int kTagChips = 14;
constexpr int kPublishersShown = 120;

// A card's line of tags: three of those written in the UI's script.
QString card_tags(const QStringList& tags) {
    QStringList shown;
    for (const auto& tag : tags) {
        if (PackagesService::readable_tag(tag)) {
            shown << tag;
        }
        if (shown.size() == 3) {
            break;
        }
    }
    return shown.join(QStringLiteral(", "));
}

struct Lines {
    QString publisher;
    QString why;
    QString version;
};

// A card's lines: its manifest's publisher and description once this session has read them,
// else the publisher from the id and its tags.
Lines lines_of(const PackagesService::BrowseRow& row) {
    Lines out;
    out.publisher = row.publisher;
    out.why = !row.short_description.isEmpty() ? row.short_description : card_tags(row.tags);
    out.version = row.release_date.isEmpty()
                      ? row.version
                      : QStringLiteral("%1 · %2").arg(row.version, row.release_date);
    return out;
}

void clear(QLayout* layout) {
    while (QLayoutItem* item = layout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

}  // namespace

PackagesBrowseView::PackagesBrowseView(PackagesService& service, LogoBook& logos, QWidget* parent)
    : QWidget(parent), service_(service), logos_(logos) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(14, 12, 14, 14);
    column->setSpacing(10);

    auto* head = new QHBoxLayout;
    head->setSpacing(9);
    title_ = pk_label({}, "PkSectionName");
    count_ = Widgets::meta({});
    count_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    count_->setMinimumWidth(60);
    head->addWidget(title_);
    head->addWidget(count_, 1);
    auto* logos_label = pk_label(QStringLiteral("Site icons"), "PkSortLabel");
    logos_switch_ = new ui::ToggleSwitch;
    const QString why =
        QStringLiteral("Logos come from a manifest's own icon, else from the package's site "
                       "through Google's favicon service, which tells Google the sites of the "
                       "packages you look at. Off, packages without their own icon keep their "
                       "initials.");
    logos_label->setToolTip(why);
    logos_switch_->setToolTip(why);
    logos_switch_->setChecked(service_.third_party_logos());
    connect(logos_switch_, &QAbstractButton::toggled, this, [this](bool on) {
        service_.set_third_party_logos(on);
        render();
    });
    head->addWidget(logos_label);
    head->addWidget(logos_switch_);
    head->addSpacing(8);
    head->addWidget(pk_label(QStringLiteral("Sort"), "PkSortLabel"));
    sort_box_ = new QComboBox;
    sort_box_->addItem(QStringLiteral("Name"), static_cast<int>(PackagesService::Sort::Name));
    sort_box_->addItem(QStringLiteral("Publisher"),
                       static_cast<int>(PackagesService::Sort::Publisher));
    sort_box_->addItem(QStringLiteral("Recently released"),
                       static_cast<int>(PackagesService::Sort::Released));
    sort_box_->setItemData(
        2,
        QStringLiteral("Reads each package's manifest for its release date, so it takes a list of "
                       "at most %1: pick a tag, a letter or a publisher first.")
            .arg(PackagesService::kReleasedLimit),
        Qt::ToolTipRole);
    Widgets::compact(sort_box_);
    connect(sort_box_, &QComboBox::currentIndexChanged, this, [this] {
        sort_ = static_cast<PackagesService::Sort>(sort_box_->currentData().toInt());
        page_number_ = 1;
        request();
    });
    head->addWidget(sort_box_);
    column->addLayout(head);

    tags_box_ = new QWidget;
    tags_ = new ui::FlowLayout(tags_box_, ui::FlowLayout::Mode::Wrap, 5, 5);
    tags_->setContentsMargins(0, 0, 0, 0);
    column->addWidget(tags_box_);

    letters_box_ = new QWidget;
    auto* letters = new ui::FlowLayout(letters_box_, ui::FlowLayout::Mode::Wrap, 3, 3);
    letters->setContentsMargins(0, 0, 0, 0);
    QStringList all_letters{QStringLiteral("#")};
    for (char c = 'A'; c <= 'Z'; ++c) {
        all_letters << QString(QLatin1Char(c));
    }
    for (const QString& letter : all_letters) {
        auto* chip = new CategoryChip(letter, -1);
        chip->setProperty("letter", letter);
        connect(chip, &QAbstractButton::clicked, this, [this, letter] { show_letters(letter); });
        letters->addWidget(chip);
    }
    column->addWidget(letters_box_);

    publishers_box_ = new QWidget;
    auto* publishers_column = new QVBoxLayout(publishers_box_);
    publishers_column->setContentsMargins(0, 0, 0, 0);
    publishers_column->setSpacing(8);
    publisher_filter_ = new SearchField(QStringLiteral("Filter publishers"), true);
    publisher_filter_->setMaximumWidth(320);
    publishers_column->addWidget(publisher_filter_);
    auto* list_box = new QWidget;
    publisher_list_ = new ui::FlowLayout(list_box, ui::FlowLayout::Mode::Wrap, 6, 6);
    publisher_list_->setContentsMargins(0, 0, 0, 0);
    list_box->setVisible(false);
    connect(publisher_filter_->edit(), &QLineEdit::textChanged, this, [this] {
        const QString filter = publisher_filter_->edit()->text();
        const int generation = ++generation_;
        service_.publishers(
            filter, kPublishersShown,
            [this,
             generation](const PackagesService::Reply<QVector<PackagesService::Count>>& reply) {
                if (generation != generation_) {
                    return;
                }
                publishers_ = reply.value;
                error_ = reply.ok() ? QString{} : reply.error;
                render_publishers();
            });
    });
    column->addWidget(publishers_box_);
    column->addWidget(list_box);

    state_ = pk_label({}, "PkNone");
    state_->setAlignment(Qt::AlignCenter);
    state_->setWordWrap(true);
    column->addWidget(state_);

    grid_box_ = new QWidget;
    grid_ = new CardGrid(grid_box_, kCardWidth, 8);
    column->addWidget(grid_box_);

    pager_ = new QWidget;
    auto* pager = new QHBoxLayout(pager_);
    pager->setContentsMargins(0, 4, 0, 0);
    pager->setSpacing(12);
    pager->addStretch(1);
    previous_ = Widgets::button(QStringLiteral("‹ Previous"), Theme::Role::kQuiet);
    Widgets::compact(previous_);
    pager_text_ = Widgets::meta({});
    next_ = Widgets::button(QStringLiteral("Next ›"), Theme::Role::kQuiet);
    Widgets::compact(next_);
    pager->addWidget(previous_);
    pager->addWidget(pager_text_);
    pager->addWidget(next_);
    pager->addStretch(1);
    connect(previous_, &QPushButton::clicked, this, [this] { go_to_page(page_number_ - 1); });
    connect(next_, &QPushButton::clicked, this, [this] { go_to_page(page_number_ + 1); });
    column->addWidget(pager_);
    column->addStretch(1);
    scroll->setWidget(content);
    root->addWidget(scroll);

    search_timer_ = new QTimer(this);
    search_timer_->setSingleShot(true);
    search_timer_->setInterval(180);
    connect(search_timer_, &QTimer::timeout, this, [this] {
        page_number_ = 1;
        request();
    });

    connect(&service_, &PackagesService::installed_changed, this, &PackagesBrowseView::render);
    connect(&service_, &PackagesService::queue_changed, this, &PackagesBrowseView::render);
    connect(&service_, &PackagesService::catalog_changed, this, [this] {
        if (isVisible() && page_.rows.isEmpty() && !busy_) {
            request();
        }
    });
    // A manifest read for a logo or details brings the card its description and release date.
    connect(&service_, &PackagesService::manifest_read, this, [this](const QString& id) {
        for (auto& row : page_.rows) {
            if (row.id.compare(id, Qt::CaseInsensitive) != 0) {
                continue;
            }
            row = service_.browse_row(row.id).value_or(row);
            for (auto* card : grid_box_->findChildren<PackageCard*>()) {
                if (card->id() == row.id) {
                    const Lines lines = lines_of(row);
                    card->set_lines(lines.publisher, lines.why, lines.version);
                }
            }
        }
    });
    connect(&service_, &PackagesService::logos_changed, this, [this] {
        const QSignalBlocker block(logos_switch_);
        logos_switch_->setChecked(service_.third_party_logos());
    });
    render();
}

PackagesService::BrowseQuery PackagesBrowseView::query() const {
    PackagesService::BrowseQuery out;
    out.category = mode_ == Mode::Category ? category_ : QString{};
    out.tag = mode_ == Mode::Category ? tag_ : QString{};
    out.letter = mode_ == Mode::Letters ? letter_ : QString{};
    out.publisher = mode_ == Mode::Publishers ? publisher_ : QString{};
    out.query = search_;
    out.sort = sort_;
    out.page = page_number_;
    out.page_size = kPageSize;
    return out;
}

void PackagesBrowseView::show_category(const QString& key) {
    mode_ = Mode::Category;
    category_ = key;
    tag_.clear();
    page_number_ = 1;
    request();
}

void PackagesBrowseView::show_letters(const QString& letter) {
    mode_ = Mode::Letters;
    letter_ = letter.isEmpty() ? (letter_.isEmpty() ? QStringLiteral("A") : letter_) : letter;
    page_number_ = 1;
    request();
}

void PackagesBrowseView::show_publishers(const QString& publisher) {
    mode_ = Mode::Publishers;
    publisher_ = publisher;
    page_number_ = 1;
    if (publisher.isEmpty()) {
        // The list of publishers, then one publisher's packages once one is picked.
        page_ = {};
        busy_ = true;
        const int generation = ++generation_;
        service_.publishers(
            publisher_filter_->edit()->text(), kPublishersShown,
            [this,
             generation](const PackagesService::Reply<QVector<PackagesService::Count>>& reply) {
                if (generation != generation_) {
                    return;
                }
                busy_ = false;
                publishers_ = reply.value;
                error_ = reply.ok() ? QString{} : reply.error;
                render();
                Q_EMIT loaded();
            });
        render();
        return;
    }
    request();
}

void PackagesBrowseView::set_search(const QString& text) {
    if (search_ == text.trimmed()) {
        return;
    }
    search_ = text.trimmed();
    search_timer_->start();
}

void PackagesBrowseView::set_sort(PackagesService::Sort sort) {
    sort_box_->setCurrentIndex(sort_box_->findData(static_cast<int>(sort)));
}

void PackagesBrowseView::set_tag(const QString& tag) {
    tag_ = tag_ == tag ? QString{} : tag;
    page_number_ = 1;
    request();
}

void PackagesBrowseView::go_to_page(int page) {
    if (page < 1 || page > std::max(1, page_.pages) || page == page_number_) {
        return;
    }
    page_number_ = page;
    request();
}

void PackagesBrowseView::reload() {
    request();
}

void PackagesBrowseView::request() {
    if (mode_ == Mode::Publishers && publisher_.isEmpty()) {
        show_publishers();
        return;
    }
    busy_ = true;
    error_.clear();
    const int generation = ++generation_;
    render();
    service_.browse(query(), [this, generation](
                                 const PackagesService::Reply<PackagesService::BrowsePage>& reply) {
        if (generation != generation_) {
            return;
        }
        busy_ = false;
        page_ = reply.value;
        page_number_ = std::max(1, page_.page);
        error_ = reply.ok() || reply.failure == PackagesService::Failure::NoMatch ? QString{}
                                                                                  : reply.error;
        render();
        Q_EMIT loaded();
    });
    if (mode_ == Mode::Category) {
        service_.tags(category_, kTagChips,
                      [this, generation](
                          const PackagesService::Reply<QVector<PackagesService::Count>>& reply) {
                          if (generation != generation_) {
                              return;
                          }
                          clear(tags_);
                          tags_->addWidget(pk_label(QStringLiteral("tags"), "PkSortLabel"));
                          QVector<PackagesService::Count> shown = reply.value;
                          if (!tag_.isEmpty() &&
                              std::none_of(shown.begin(), shown.end(),
                                           [this](const auto& c) { return c.name == tag_; })) {
                              shown.prepend({tag_, tag_, -1});
                          }
                          for (const auto& tag : shown) {
                              auto* chip = new CategoryChip(tag.name, tag.count);
                              chip->setChecked(tag.name == tag_);
                              const QString name = tag.name;
                              connect(chip, &QAbstractButton::clicked, this,
                                      [this, name] { set_tag(name); });
                              tags_->addWidget(chip);
                          }
                      });
    }
}

void PackagesBrowseView::render_publishers() {
    clear(publisher_list_);
    for (const auto& publisher : publishers_) {
        auto* chip = new CategoryChip(publisher.name, publisher.count);
        const QString name = publisher.name;
        connect(chip, &QAbstractButton::clicked, this, [this, name] { show_publishers(name); });
        publisher_list_->addWidget(chip);
    }
}

void PackagesBrowseView::render() {
    const bool listing_publishers = mode_ == Mode::Publishers && publisher_.isEmpty();
    tags_box_->setVisible(mode_ == Mode::Category);
    letters_box_->setVisible(mode_ == Mode::Letters);
    publishers_box_->setVisible(listing_publishers);
    publisher_list_->parentWidget()->setVisible(listing_publishers);
    sort_box_->setEnabled(!listing_publishers);
    for (auto* chip : letters_box_->findChildren<QAbstractButton*>()) {
        chip->setChecked(chip->property("letter").toString() == letter_);
    }
    if (listing_publishers) {
        title_->setText(QStringLiteral("Publishers"));
        count_->setText(QStringLiteral("most packages first"));
        count_->setToolTip(
            QStringLiteral("A publisher is the part of a package id before its first "
                           "dot."));
        render_publishers();
    } else {
        title_->setText(page_.title.isEmpty() ? QStringLiteral("All of winget") : page_.title);
        count_->setText(busy_              ? QStringLiteral("reading winget's index…")
                        : page_.total == 1 ? QStringLiteral("1 package")
                                           : QStringLiteral("%1 packages").arg(page_.total));
    }

    grid_->clear();
    if (!listing_publishers && !busy_) {
        for (const auto& row : page_.rows) {
            PackageCard::Data card_data;
            card_data.id = row.id;
            card_data.name = row.name;
            const Lines lines = lines_of(row);
            card_data.publisher = lines.publisher;
            card_data.why = lines.why;
            card_data.version = lines.version;
            card_data.color = pkg::PackageCatalog::color_for(row.id);
            if (const pkg::Installed* have = service_.installed_entry(row.id)) {
                card_data.installed = have->installed;
                card_data.available = have->has_update() ? have->available : QString{};
            }
            card_data.queued = service_.queued(row.id);
            auto* card = new PackageCard(card_data);
            if (row.builds > 0) {
                card->setToolTip(QStringLiteral("%1 comes in %2 builds (languages, installers): "
                                                "its details pick one.")
                                     .arg(row.name)
                                     .arg(row.builds + 1));
            }
            logos_.apply(card->tile(), row.id);
            connect(card, &PackageCard::toggled, this, [this](const QString& id) {
                QMetaObject::invokeMethod(
                    this, [this, id] { service_.toggle_queued({id, {}, {}}); },
                    Qt::QueuedConnection);
            });
            connect(card, &PackageCard::opened, this, [this](const QString& id) {
                QMetaObject::invokeMethod(
                    this, [this, id] { Q_EMIT details_requested(id, {}); }, Qt::QueuedConnection);
            });
            grid_->addWidget(card);
        }
    }
    grid_box_->setVisible(!listing_publishers && !page_.rows.isEmpty() && !busy_);

    QString state;
    if (!error_.isEmpty()) {
        state = error_;
    } else if (busy_) {
        state = QStringLiteral("Reading winget's index on this computer…");
    } else if (!listing_publishers && page_.rows.isEmpty()) {
        state = QStringLiteral("Nothing in winget matches.");
    }
    state_->setText(state);
    state_->setVisible(!state.isEmpty());

    const bool paged = !listing_publishers && !busy_ && page_.pages > 1;
    pager_->setVisible(paged);
    previous_->setEnabled(page_.page > 1);
    next_->setEnabled(page_.page < page_.pages);
    pager_text_->setText(QStringLiteral("Page %1 of %2 · %3 packages")
                             .arg(page_.page)
                             .arg(page_.pages)
                             .arg(page_.total));
}

}  // namespace lsw::host::manager
