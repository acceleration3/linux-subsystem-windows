#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/ui/status_pill.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace lsw::host::manager {

namespace {

using services::PackagesService;
using ui::LineIcon;
using ui::StatusPill;
using ui::Theme;
using ui::Widgets;
namespace pkg = services::pkg;
using State = pkg::ItemState;

QString mb(qint64 bytes) {
    return QString::number(static_cast<double>(bytes) / 1e6, 'f', bytes < 10'000'000 ? 1 : 0);
}

QString verb_done(pkg::Action action) {
    switch (action) {
    case pkg::Action::Upgrade:
        return QStringLiteral("Updated");
    case pkg::Action::Uninstall:
        return QStringLiteral("Uninstalled");
    case pkg::Action::Install:
        break;
    }
    return QStringLiteral("Installed");
}

QString title_of(const pkg::Job& job) {
    int installs = 0;
    int upgrades = 0;
    int removals = 0;
    for (const auto& item : job.items) {
        installs += item.action == pkg::Action::Install ? 1 : 0;
        upgrades += item.action == pkg::Action::Upgrade ? 1 : 0;
        removals += item.action == pkg::Action::Uninstall ? 1 : 0;
    }
    const auto part = [](const char* verb, int n) {
        return QStringLiteral("%1 %2 %3")
            .arg(QString::fromLatin1(verb))
            .arg(n)
            .arg(n == 1 ? QStringLiteral("package") : QStringLiteral("packages"));
    };
    QStringList parts;
    if (installs > 0) {
        parts << part("Install", installs);
    }
    if (upgrades > 0) {
        parts << (parts.isEmpty() ? part("Update", upgrades) : part("update", upgrades));
    }
    if (removals > 0) {
        parts << (parts.isEmpty() ? part("Uninstall", removals) : part("uninstall", removals));
    }
    if (job.items.size() == 1 &&
        job.items.first().id.contains(QLatin1String("DesktopAppInstaller"))) {
        return QStringLiteral("Install App Installer");
    }
    return parts.isEmpty() ? QStringLiteral("Job %1").arg(job.id)
                           : parts.join(QStringLiteral(", "));
}

QString when(const QDateTime& at) {
    if (!at.isValid()) {
        return {};
    }
    const QDateTime local = at.toLocalTime();
    const QDate today = QDate::currentDate();
    if (local.date() == today) {
        return local.toString(QStringLiteral("HH:mm"));
    }
    if (local.date() == today.addDays(-1)) {
        return QStringLiteral("yesterday ") + local.toString(QStringLiteral("HH:mm"));
    }
    return local.toString(QStringLiteral("d MMM HH:mm"));
}

class ClickRow final : public QWidget {
public:
    explicit ClickRow(std::function<void()> clicked) : clicked_(std::move(clicked)) {
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            clicked_();
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    std::function<void()> clicked_;
};

}  // namespace

PackagesActivityView::PackagesActivityView(PackagesService& service, QWidget* parent)
    : QWidget(parent), service_(service) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    stack_ = new QStackedWidget;
    root->addWidget(stack_);

    auto* content = new QWidget;
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget;
    list_ = new QVBoxLayout(list);
    list_->setContentsMargins(0, 0, 0, 0);
    list_->setSpacing(0);
    scroll->setWidget(list);
    column->addWidget(scroll, 1);

    log_ = new QPlainTextEdit;
    log_->setObjectName(QStringLiteral("PkTerm"));
    log_->setReadOnly(true);
    log_->setMaximumHeight(160);
    log_->setMinimumHeight(110);
    log_->setLineWrapMode(QPlainTextEdit::NoWrap);
    column->addWidget(log_);
    stack_->addWidget(content);

    state_ = new StateBox(LineIcon::Shape::Packages);
    stack_->addWidget(state_);

    log_timer_ = new QTimer(this);
    log_timer_->setInterval(1000);
    connect(log_timer_, &QTimer::timeout, this, &PackagesActivityView::poll_log);

    connect(&service_, &PackagesService::jobs_changed, this, &PackagesActivityView::rebuild);
    connect(&service_, &PackagesService::status_changed, this, &PackagesActivityView::rebuild);
    connect(&service_, &PackagesService::online_changed, this, &PackagesActivityView::rebuild);
    rebuild();
}

void PackagesActivityView::set_guest_running(bool running) {
    running_ = running;
    rebuild();
}

void PackagesActivityView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (service_.online() && service_.status().available) {
        service_.refresh_jobs();
    }
    log_timer_->start();
}

void PackagesActivityView::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    log_timer_->stop();
}

void PackagesActivityView::follow(const QString& job, int item) {
    if (job == log_job_ && item == log_item_) {
        return;
    }
    log_job_ = job;
    log_item_ = item;
    log_offset_ = 0;
    log_done_ = false;
    log_->clear();
    const pkg::Job* known = service_.job(job);
    const QString name = known != nullptr && item >= 0 && item < known->items.size()
                             ? known->items[item].name
                             : QString{};
    log_->setPlainText(QStringLiteral("winget · %1 · %2\n")
                           .arg(name.isEmpty() ? job : name, QStringLiteral("live")));
    poll_log();
}

void PackagesActivityView::poll_log() {
    if (log_job_.isEmpty() || log_done_ || log_busy_ || !service_.online() || !isVisible()) {
        return;
    }
    log_busy_ = true;
    const QString job = log_job_;
    const int item = log_item_;
    service_.job_log(job, item, log_offset_,
                     [this, job, item](const PackagesService::Reply<pkg::LogChunk>& reply) {
                         log_busy_ = false;
                         if (job != log_job_ || item != log_item_ || !reply.ok()) {
                             return;
                         }
                         if (!reply.value.text.isEmpty()) {
                             QScrollBar* bar = log_->verticalScrollBar();
                             const bool at_end = bar->value() >= bar->maximum() - 4;
                             log_->moveCursor(QTextCursor::End);
                             log_->insertPlainText(reply.value.text);
                             if (at_end) {
                                 bar->setValue(bar->maximum());
                             }
                         }
                         log_offset_ = reply.value.next_offset;
                         log_done_ = reply.value.done;
                     });
}

QWidget* PackagesActivityView::job_header(const pkg::Job& job) {
    auto* header = new QWidget;
    header->setObjectName(QStringLiteral("PkBatch"));
    header->setAttribute(Qt::WA_StyledBackground);
    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(14, 9, 14, 9);
    row->setSpacing(10);
    QLabel* pill = nullptr;
    if (job.running()) {
        pill = StatusPill::make(StatusPill::State::Running, QStringLiteral("Running"));
    } else if (job.failed() > 0) {
        pill = StatusPill::make(StatusPill::State::Failed,
                                QStringLiteral("%1 failed").arg(job.failed()));
    } else if (job.restart_needed()) {
        pill = StatusPill::make(StatusPill::State::Warning, QStringLiteral("Restart needed"));
    } else if (job.count(State::Cancelled) == job.items.size() && !job.items.isEmpty()) {
        pill = StatusPill::make(StatusPill::State::Pending, QStringLiteral("Cancelled"));
    } else {
        pill = StatusPill::make(StatusPill::State::Done, QStringLiteral("Done"));
    }
    row->addWidget(pill);
    row->addWidget(pk_label(title_of(job), "PkBatchTitle"));
    QStringList meta;
    if (job.started_at.isValid()) {
        meta << (job.running() ? QStringLiteral("started %1") : QStringLiteral("%1"))
                    .arg(when(job.started_at));
    }
    meta << (job.scope == pkg::Scope::Machine ? QStringLiteral("for all users")
                                              : QStringLiteral("for %1").arg(service_.user_name()));
    meta << (job.origin == QLatin1String("cli") ? QStringLiteral("from lsw pkg")
                                                : QStringLiteral("from the manager"));
    auto* meta_label = Widgets::meta(meta.join(QStringLiteral(" · ")));
    meta_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(meta_label, 1);
    const QString id = job.id;
    if (job.running()) {
        auto* cancel = Widgets::button(QStringLiteral("Cancel the rest"), Theme::Role::kQuiet);
        Widgets::compact(cancel);
        connect(cancel, &QPushButton::clicked, this,
                [this, id] { service_.cancel(id, std::nullopt); });
        row->addWidget(cancel);
    } else {
        if (job.failed() > 0) {
            auto* retry = Widgets::button(QStringLiteral("Retry failed"), Theme::Role::kQuiet);
            Widgets::compact(retry);
            connect(retry, &QPushButton::clicked, this,
                    [this, id] { service_.retry(id, {}, std::nullopt); });
            row->addWidget(retry);
        }
        auto* clear = Widgets::button(QStringLiteral("Clear"), Theme::Role::kQuiet);
        Widgets::compact(clear);
        connect(clear, &QPushButton::clicked, this, [this, id] {
            hidden_ << id;
            QMetaObject::invokeMethod(this, &PackagesActivityView::rebuild, Qt::QueuedConnection);
        });
        row->addWidget(clear);
    }
    return header;
}

QWidget* PackagesActivityView::item_row(const pkg::Job& job, int index) {
    const pkg::Item& item = job.items[index];
    const QString job_id = job.id;
    auto* row = new ClickRow([this, job_id, index] {
        log_pinned_ = true;
        follow(job_id, index);
        QMetaObject::invokeMethod(this, &PackagesActivityView::rebuild, Qt::QueuedConnection);
    });
    row->setObjectName(QStringLiteral("PkJob"));
    row->setAttribute(Qt::WA_StyledBackground);
    const bool selected = job_id == log_job_ && index == log_item_;
    Widgets::set_flag(row, "selected", selected);
    Widgets::set_flag(row, "fail",
                      item.state == State::Failed || item.state == State::RestartNeeded);
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(14, 10, 14, 10);
    line->setSpacing(12);
    const QString name = item.name.isEmpty() ? item.id : item.name;
    line->addWidget(
        new PackageTile(PackageTile::Size::Medium, name, service_.catalog().color_of(item.id)));

    auto* who = new QVBoxLayout;
    who->setSpacing(2);
    who->addWidget(pk_label(name, "PkJobName"));
    QString status;
    const char* tone = nullptr;
    switch (item.state) {
    case State::Queued: {
        status = QStringLiteral("Queued");
        if (index > 0 && !job.items[index - 1].finished()) {
            const auto& before = job.items[index - 1];
            status =
                QStringLiteral("Waits for %1").arg(before.name.isEmpty() ? before.id : before.name);
        }
        break;
    }
    case State::Downloading:
        status = QStringLiteral("Downloading %1").arg(item.version).trimmed();
        break;
    case State::Installing:
        status = !item.message.isEmpty() ? item.message
                 : item.action == pkg::Action::Uninstall
                     ? QStringLiteral("Uninstalling")
                     : QStringLiteral("Installing %1").arg(item.version).trimmed();
        break;
    case State::Done:
        status = QStringLiteral("%1 %2").arg(verb_done(item.action), item.version).trimmed();
        break;
    case State::Failed:
        status = pkg::exit_note(item);
        tone = Theme::Tone::kBad;
        break;
    case State::Cancelled:
        status = QStringLiteral("Cancelled");
        break;
    case State::RestartNeeded:
        status = item.message.isEmpty()
                     ? QStringLiteral("%1. %2").arg(verb_done(item.action), pkg::exit_note(item))
                     : item.message;
        tone = Theme::Tone::kAmber;
        break;
    }
    auto* status_label = pk_label(status, "PkJobStatus");
    status_label->setWordWrap(true);
    if (tone != nullptr) {
        Widgets::set_flag(status_label, Theme::Tone::kProperty, QString::fromLatin1(tone));
    }
    who->addWidget(status_label);
    line->addLayout(who, 1);

    auto* progress = new QVBoxLayout;
    progress->setSpacing(4);
    auto* progress_box = new QWidget;
    progress_box->setLayout(progress);
    progress_box->setFixedWidth(230);
    auto* bar = new JobBar;
    QString meta;
    if (item.state == State::Downloading && item.bytes && item.total_bytes &&
        *item.total_bytes > 0) {
        bar->set(static_cast<double>(*item.bytes) / static_cast<double>(*item.total_bytes), false,
                 false);
        meta = QStringLiteral("%1 of %2 MB").arg(mb(*item.bytes), mb(*item.total_bytes));
    } else if (item.state == State::Downloading || item.state == State::Installing) {
        bar->set(1.0, false, true);
        meta = item.state == State::Installing
                   ? QStringLiteral("the installer has no progress to report")
                   : QStringLiteral("downloading");
    } else if (item.state == State::Done) {
        bar->set(1.0, true, false);
    }
    if (item.state == State::RestartNeeded) {
        const pkg::CatalogEntry* entry = service_.catalog().find(item.id);
        auto* note = pk_label(entry != nullptr && entry->category == QLatin1String("Hardware")
                                  ? QStringLiteral("Its driver loads at the next start. Pass the "
                                                   "device to Windows on the "
                                                   "<a href=\"usb\" style=\"color:#9aa3b4\">USB "
                                                   "page</a>.")
                                  : QStringLiteral("It finishes the next time Windows starts."),
                              "PkJobNote");
        note->setTextFormat(Qt::RichText);
        note->setWordWrap(true);
        connect(note, &QLabel::linkActivated, this, &PackagesActivityView::usb_requested);
        progress->addWidget(note);
        bar->hide();
    } else if (item.state != State::Failed && item.state != State::Cancelled) {
        progress->addWidget(bar);
    } else {
        bar->hide();
    }
    if (!meta.isEmpty()) {
        auto* meta_label = pk_label(meta, "PkJobMeta");
        meta_label->setWordWrap(true);
        progress->addWidget(meta_label);
    }
    line->addWidget(progress_box);

    auto* end = new QHBoxLayout;
    end->setSpacing(6);
    auto* end_box = new QWidget;
    end_box->setLayout(end);
    end_box->setFixedWidth(220);
    end->addStretch(1);
    switch (item.state) {
    case State::Queued: {
        end->addWidget(StatusPill::make(StatusPill::State::Pending, QStringLiteral("Queued")));
        auto* remove = Widgets::button(QStringLiteral("×"), Theme::Role::kQuiet);
        Widgets::compact(remove);
        remove->setToolTip(QStringLiteral("Remove %1 from the queue").arg(name));
        connect(remove, &QPushButton::clicked, this,
                [this, job_id, index] { service_.cancel(job_id, index); });
        end->addWidget(remove);
        break;
    }
    case State::Downloading:
        end->addWidget(
            StatusPill::make(StatusPill::State::Running,
                             item.bytes && item.total_bytes && *item.total_bytes > 0
                                 ? QStringLiteral("%1%").arg(*item.bytes * 100 / *item.total_bytes)
                                 : QStringLiteral("Downloading")));
        break;
    case State::Installing:
        end->addWidget(
            StatusPill::make(StatusPill::State::Running, item.action == pkg::Action::Uninstall
                                                             ? QStringLiteral("Uninstalling")
                                                             : QStringLiteral("Installing")));
        break;
    case State::Done:
        end->addWidget(StatusPill::make(StatusPill::State::Done, QStringLiteral("Done")));
        break;
    case State::Cancelled:
        end->addWidget(StatusPill::make(StatusPill::State::Pending, QStringLiteral("Cancelled")));
        break;
    case State::Failed: {
        if (item.refused_elevation()) {
            auto* retry = Widgets::button(QStringLiteral("Retry as %1").arg(service_.user_name()),
                                          Theme::Role::kPrimary);
            connect(retry, &QPushButton::clicked, this,
                    [this, job_id, index] { service_.retry(job_id, {index}, pkg::Scope::User); });
            end->addWidget(retry);
        } else {
            auto* retry = Widgets::button(QStringLiteral("Retry"));
            Widgets::compact(retry);
            connect(retry, &QPushButton::clicked, this,
                    [this, job_id, index] { service_.retry(job_id, {index}, std::nullopt); });
            end->addWidget(retry);
        }
        break;
    }
    case State::RestartNeeded: {
        auto* later = Widgets::button(QStringLiteral("Later"), Theme::Role::kQuiet);
        connect(later, &QPushButton::clicked, this, [this, job_id] {
            hidden_ << job_id;
            QMetaObject::invokeMethod(this, &PackagesActivityView::rebuild, Qt::QueuedConnection);
        });
        auto* restart = Widgets::button(QStringLiteral("Restart Windows"), Theme::Role::kPrimary);
        connect(restart, &QPushButton::clicked, this, &PackagesActivityView::restart_requested);
        end->addWidget(later);
        end->addWidget(restart);
        break;
    }
    }
    line->addWidget(end_box);
    return row;
}

void PackagesActivityView::rebuild() {
    if (show_unavailable(
            service_, running_, state_, this, [this] { Q_EMIT start_requested(); },
            [this] { Q_EMIT update_requested(); }, [this] { service_.bootstrap(); })) {
        if (service_.jobs().isEmpty() || !service_.online()) {
            stack_->setCurrentWidget(state_);
            return;
        }
    }
    stack_->setCurrentIndex(0);
    while (QLayoutItem* item = list_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    bool any = false;
    QString first_job;
    int first_item = -1;
    for (const auto& job : service_.jobs()) {
        if (hidden_.contains(job.id)) {
            continue;
        }
        if (any) {
            auto* rule = new QFrame;
            rule->setObjectName(QStringLiteral("PkRule"));
            rule->setFixedHeight(1);
            list_->addWidget(rule);
        }
        any = true;
        list_->addWidget(job_header(job));
        for (int i = 0; i < job.items.size(); ++i) {
            list_->addWidget(item_row(job, i));
            if (first_job.isEmpty() && (job.items[i].active() || !job.running())) {
                first_job = job.id;
                first_item = i;
            }
        }
    }
    if (!any) {
        auto* none = pk_label(QStringLiteral("Nothing has run yet. Jobs from the manager and from "
                                             "lsw pkg show here while they run, and the last ones "
                                             "after."),
                              "PkNone");
        none->setWordWrap(true);
        none->setAlignment(Qt::AlignCenter);
        list_->addWidget(none);
    }
    list_->addStretch(1);
    log_->setVisible(any);
    const pkg::Job* followed = service_.job(log_job_);
    const bool keep =
        followed != nullptr && !hidden_.contains(log_job_) && (followed->running() || log_pinned_);
    if (!keep && !first_job.isEmpty()) {
        follow(first_job, first_item);
    } else if (followed != nullptr && log_done_ && followed->running()) {
        log_done_ = false;
    }
}

}  // namespace lsw::host::manager
