#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/ui/flow_layout.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QDialog>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace lsw::host::manager {

namespace {

using services::PackagesService;
using ui::LineIcon;
using ui::Theme;
using ui::Widgets;
namespace pkg = services::pkg;

constexpr int kPackWidth = 250;
constexpr int kStackShown = 5;

class DropCard final : public QPushButton {
public:
    DropCard() {
        setObjectName(QStringLiteral("PkDrop"));
        setCursor(Qt::PointingHandCursor);
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(16, 22, 16, 22);
        column->setSpacing(6);
        column->addStretch(1);
        column->addSpacing(28);
        auto* title = pk_label(QStringLiteral("Import a pack"), "PkDropTitle");
        title->setAlignment(Qt::AlignCenter);
        title->setAttribute(Qt::WA_TransparentForMouseEvents);
        column->addWidget(title);
        auto* text = pk_label(QStringLiteral("Drop a <span style=\"font-family:'JetBrains Mono',"
                                             "monospace\">winget export</span> JSON, an LSW pack, "
                                             "or a text file of package ids"),
                              "PkDropText");
        text->setTextFormat(Qt::RichText);
        text->setWordWrap(true);
        text->setAlignment(Qt::AlignCenter);
        text->setAttribute(Qt::WA_TransparentForMouseEvents);
        column->addWidget(text);
        column->addStretch(1);
        setMinimumHeight(150);
    }

    [[nodiscard]] QSize sizeHint() const override { return {kPackWidth, 150}; }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPushButton::paintEvent(event);
        QPainter painter(this);
        const int top = layout()->itemAt(1)->geometry().top();
        LineIcon::paint(painter, LineIcon::Shape::Down, QRectF((width() - 22) / 2.0, top, 22, 22),
                        Theme::color(Theme::Color::kFgFaint));
    }
};

class PackDialog final : public QDialog {
public:
    PackDialog(const pkg::Pack& pack, bool read_only, const QString& title, QWidget* parent)
        : QDialog(parent) {
        setWindowTitle(title);
        resize(520, 460);
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(16, 16, 16, 12);
        column->setSpacing(10);
        auto* form = new QFormLayout;
        form->setSpacing(8);
        name_ = new QLineEdit(pack.name);
        name_->setReadOnly(read_only);
        description_ = new QLineEdit(pack.description);
        description_->setReadOnly(read_only);
        form->addRow(QStringLiteral("Name"), name_);
        form->addRow(QStringLiteral("Description"), description_);
        column->addLayout(form);
        column->addWidget(Widgets::meta(read_only ? QStringLiteral("Its packages:")
                                                  : QStringLiteral("One package id per line, "
                                                                   "id@version to pin a version:"),
                                        true));
        ids_ = new QPlainTextEdit;
        ids_->setReadOnly(read_only);
        QStringList lines;
        for (const auto& ref : pack.packages) {
            lines << ref.word() +
                         (ref.source.isEmpty() ? QString{} : QStringLiteral("  # ") + ref.source);
        }
        ids_->setPlainText(lines.join(QLatin1Char('\n')));
        column->addWidget(ids_, 1);
        auto* buttons = new QHBoxLayout;
        if (!read_only && !pack.name.isEmpty()) {
            auto* remove = Widgets::button(QStringLiteral("Delete the pack"), Theme::Role::kQuiet);
            Widgets::set_flag(remove, "tone", QStringLiteral("bad"));
            connect(remove, &QPushButton::clicked, this, [this] {
                deleted_ = true;
                accept();
            });
            buttons->addWidget(remove);
        }
        buttons->addStretch(1);
        auto* cancel = Widgets::button(
            read_only ? QStringLiteral("Close") : QStringLiteral("Cancel"), Theme::Role::kQuiet);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        buttons->addWidget(cancel);
        auto* ok =
            Widgets::button(read_only ? QStringLiteral("Add to the queue") : QStringLiteral("Save"),
                            Theme::Role::kPrimary);
        connect(ok, &QPushButton::clicked, this, &QDialog::accept);
        buttons->addWidget(ok);
        column->addLayout(buttons);
        source_ = pack;
    }

    [[nodiscard]] bool deleted() const noexcept { return deleted_; }

    [[nodiscard]] std::optional<pkg::Pack> pack(QString* error) const {
        pkg::Pack out;
        out.name = name_->text().trimmed();
        out.description = description_->text().trimmed();
        for (QString line : ids_->toPlainText().split(QLatin1Char('\n'))) {
            QString source;
            if (const qsizetype hash = line.indexOf(QLatin1Char('#')); hash >= 0) {
                source = line.mid(hash + 1).trimmed();
                line.truncate(hash);
            }
            line = line.trimmed();
            if (line.isEmpty()) {
                continue;
            }
            auto ref = pkg::PackRef::parse(line);
            if (!ref) {
                *error = QStringLiteral("%1 is not a package id").arg(line);
                return std::nullopt;
            }
            ref->source = source == QLatin1String("msstore") ? source : QString{};
            if (!out.contains(ref->id)) {
                out.packages.push_back(*ref);
            }
        }
        return out;
    }

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* description_ = nullptr;
    QPlainTextEdit* ids_ = nullptr;
    pkg::Pack source_;
    bool deleted_ = false;
};

}  // namespace

PackagesPacksView::PackagesPacksView(PackagesService& service, QWidget* parent)
    : QWidget(parent), service_(service) {
    setAcceptDrops(true);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(14, 14, 14, 14);
    column->setSpacing(12);

    auto* yours_head = new QHBoxLayout;
    yours_head->setSpacing(9);
    yours_head->addWidget(pk_label(QStringLiteral("Your packs"), "PkSectionName"));
    yours_count_ = Widgets::meta({});
    yours_head->addWidget(yours_count_);
    yours_head->addStretch(1);
    column->addLayout(yours_head);
    auto* yours_box = new QWidget;
    yours_ = new CardGrid(yours_box, kPackWidth, 10);
    column->addWidget(yours_box);

    auto* starter_head = new QHBoxLayout;
    starter_head->setSpacing(9);
    starter_head->setContentsMargins(0, 8, 0, 0);
    starter_head->addWidget(pk_label(QStringLiteral("Starter packs"), "PkSectionName"));
    starter_head->addWidget(Widgets::meta(QStringLiteral("come with LSW · all Windows-only")));
    starter_head->addStretch(1);
    column->addLayout(starter_head);
    auto* starters_box = new QWidget;
    starters_ = new CardGrid(starters_box, kPackWidth, 10);
    column->addWidget(starters_box);
    column->addStretch(1);
    scroll->setWidget(content);
    root->addWidget(scroll);

    connect(&service_, &PackagesService::packs_changed, this, &PackagesPacksView::rebuild);
    connect(&service_, &PackagesService::installed_changed, this, &PackagesPacksView::rebuild);
    connect(&service_, &PackagesService::online_changed, this, &PackagesPacksView::rebuild);
    rebuild();
}

QWidget* PackagesPacksView::card(const pkg::Pack& pack) {
    auto* frame = new QFrame;
    frame->setObjectName(QStringLiteral("PkPack"));
    auto* column = new QVBoxLayout(frame);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    auto* head = new QVBoxLayout;
    head->setContentsMargins(12, 12, 12, 0);
    head->setSpacing(3);
    head->addWidget(pk_label(pack.name, "PkPackName"));
    auto* description = pk_label(pack.description, "PkPackText");
    description->setWordWrap(true);
    head->addWidget(description);
    column->addLayout(head);

    auto* stack = new QHBoxLayout;
    stack->setContentsMargins(12, 10, 12, 12);
    stack->setSpacing(6);
    auto* tiles = new QWidget;
    const QColor ring = Theme::color(Theme::Color::kSurface);
    const int shown = static_cast<int>(std::min<qsizetype>(pack.packages.size(), kStackShown));
    const int step = PackageTile::side(PackageTile::Size::Small) - 2;
    for (int i = 0; i < shown; ++i) {
        const QString& id = pack.packages[i].id;
        const pkg::CatalogEntry* entry = service_.catalog().find(id);
        const pkg::Installed* have = service_.installed_entry(id);
        const QString name = entry != nullptr ? entry->name : have != nullptr ? have->name : id;
        auto* tile =
            new PackageTile(PackageTile::Size::Small, name, service_.catalog().color_of(id), tiles);
        tile->set_ring(ring);
        tile->move(i * step, 0);
        tile->setToolTip(name);
    }
    tiles->setFixedSize(
        shown == 0 ? 0 : (shown - 1) * step + PackageTile::side(PackageTile::Size::Small) + 4,
        PackageTile::side(PackageTile::Size::Small) + 4);
    stack->addWidget(tiles);
    if (pack.packages.size() > kStackShown) {
        stack->addWidget(
            pk_label(QStringLiteral("+%1").arg(pack.packages.size() - kStackShown), "PkStackMore"));
    }
    stack->addStretch(1);
    column->addLayout(stack);
    column->addStretch(1);

    auto* foot = new QWidget;
    foot->setObjectName(QStringLiteral("PkPackFoot"));
    foot->setAttribute(Qt::WA_StyledBackground);
    auto* foot_column = new QVBoxLayout(foot);
    foot_column->setContentsMargins(10, 8, 10, 8);
    foot_column->setSpacing(6);
    const auto state = service_.pack_state(pack);
    const bool known = service_.installed_loaded();
    QString meta = state.total == 1 ? QStringLiteral("1 package")
                                    : QStringLiteral("%1 packages").arg(state.total);
    if (known && state.installed > 0) {
        meta += QStringLiteral(" · %1 installed").arg(state.installed);
    }
    foot_column->addWidget(Widgets::meta(meta));
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(6);
    buttons->addStretch(1);
    const QString name = pack.name;
    if (!pack.starter) {
        auto* exporter = Widgets::button(QStringLiteral("Export"), Theme::Role::kQuiet);
        Widgets::compact(exporter);
        connect(exporter, &QPushButton::clicked, this, [this, name] { export_pack(name); });
        buttons->addWidget(exporter);
        auto* edit = Widgets::button(QStringLiteral("Edit"));
        Widgets::compact(edit);
        connect(edit, &QPushButton::clicked, this, [this, name] { edit_pack(name); });
        buttons->addWidget(edit);
    } else {
        auto* view = Widgets::button(QStringLiteral("View"));
        Widgets::compact(view);
        connect(view, &QPushButton::clicked, this, [this, name] { edit_pack(name); });
        buttons->addWidget(view);
    }
    const int missing = known ? static_cast<int>(state.missing.size()) : state.total;
    auto* install = Widgets::button(missing == 0 ? QStringLiteral("All installed")
                                                 : QStringLiteral("Install %1").arg(missing),
                                    Theme::Role::kPrimary);
    Widgets::compact(install);
    install->setEnabled(missing > 0 && !service_.status().too_old);
    connect(install, &QPushButton::clicked, this, [this, pack] { this->install(pack); });
    buttons->addWidget(install);
    foot_column->addLayout(buttons);
    column->addWidget(foot);
    return frame;
}

void PackagesPacksView::rebuild() {
    yours_->clear();
    starters_->clear();
    const auto user = service_.packs().user();
    yours_count_->setText(QString::number(user.size()));
    for (const auto& pack : user) {
        yours_->addWidget(card(pack));
    }
    auto* drop = new DropCard;
    connect(drop, &QPushButton::clicked, this, [this] { import_pack(); });
    yours_->addWidget(drop);
    for (const auto& pack : service_.packs().starters()) {
        starters_->addWidget(card(pack));
    }
}

void PackagesPacksView::install(const pkg::Pack& pack) {
    if (!service_.online()) {
        for (const auto& ref : pack.packages) {
            service_.add_to_queue(ref);
        }
        Q_EMIT discover_requested();
        return;
    }
    service_.apply_pack(pack.name, service_.queue_scope(), service_.queue_interactive(),
                        [this](const PackagesService::Reply<QString>& reply) {
                            if (reply.ok() && !reply.value.isEmpty()) {
                                Q_EMIT activity_requested();
                            } else if (!reply.ok()) {
                                QMessageBox::warning(this, QStringLiteral("Install"), reply.error);
                            }
                        });
}

void PackagesPacksView::import_pack(const QString& path) {
    QString file = path;
    if (file.isEmpty()) {
        file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Import a pack"),
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
            QStringLiteral("Packs and lists (*.json *.txt);;All files (*)"));
    }
    if (file.isEmpty()) {
        return;
    }
    const auto reply = service_.import_pack(file);
    if (!reply.ok()) {
        QMessageBox::warning(this, QStringLiteral("Import a pack"), reply.error);
    }
}

void PackagesPacksView::export_pack(const QString& name) {
    const QString file = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export %1").arg(name),
        QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
            .filePath(pkg::PackStore::file_stem(name) + QStringLiteral(".json")),
        QStringLiteral("LSW pack (*.json)"));
    if (file.isEmpty()) {
        return;
    }
    const auto reply = service_.export_pack(name, file);
    if (!reply.ok()) {
        QMessageBox::warning(this, QStringLiteral("Export"), reply.error);
    }
}

void PackagesPacksView::new_pack(const QVector<pkg::PackRef>& refs) {
    PackDialog dialog({{}, {}, refs, false}, false, QStringLiteral("New pack"), this);
    for (;;) {
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        QString error;
        const auto pack = dialog.pack(&error);
        const auto reply =
            pack ? service_.create_pack(*pack)
                 : PackagesService::Reply<pkg::Pack>{PackagesService::Failure::Invalid, error, {}};
        if (reply.ok()) {
            return;
        }
        QMessageBox::warning(this, QStringLiteral("New pack"), reply.error);
    }
}

void PackagesPacksView::edit_pack(const QString& name) {
    const auto pack = service_.packs().find(name);
    if (!pack) {
        return;
    }
    PackDialog dialog(*pack, pack->starter,
                      pack->starter ? pack->name : QStringLiteral("Edit %1").arg(name), this);
    for (;;) {
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        if (pack->starter) {
            for (const auto& ref : pack->packages) {
                if (service_.installed_entry(ref.id) == nullptr) {
                    service_.add_to_queue(ref);
                }
            }
            Q_EMIT discover_requested();
            return;
        }
        if (dialog.deleted()) {
            if (QMessageBox::question(
                    this, QStringLiteral("Delete the pack"),
                    QStringLiteral("Delete the pack %1? Nothing is uninstalled.").arg(name)) ==
                QMessageBox::Yes) {
                (void)service_.delete_pack(name);
            }
            return;
        }
        QString error;
        const auto edited = dialog.pack(&error);
        const auto reply =
            edited
                ? service_.update_pack(name, *edited)
                : PackagesService::Reply<pkg::Pack>{PackagesService::Failure::Invalid, error, {}};
        if (reply.ok()) {
            return;
        }
        QMessageBox::warning(this, QStringLiteral("Edit"), reply.error);
    }
}

void PackagesPacksView::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void PackagesPacksView::dropEvent(QDropEvent* event) {
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            import_pack(url.toLocalFile());
        }
    }
    event->acceptProposedAction();
}

}  // namespace lsw::host::manager
