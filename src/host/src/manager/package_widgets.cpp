#include "lsw/host/manager/package_widgets.hpp"

#include "lsw/host/services/package_catalog.hpp"
#include "lsw/host/services/packages_service.hpp"
#include "lsw/host/ui/elided_label.hpp"
#include "lsw/host/ui/status_pill.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace lsw::host::manager {

namespace {

using ui::LineIcon;
using ui::Theme;
using ui::Widgets;

QFont mono(int px, QFont::Weight weight = QFont::Normal) {
    QFont font = Theme::mono_font(px);
    font.setWeight(weight);
    return font;
}

}  // namespace

QLabel* pk_label(const QString& text, const char* role) {
    auto* label = new QLabel(text);
    label->setObjectName(QString::fromLatin1(role));
    return label;
}

CardGrid::CardGrid(QWidget* parent, int min_width, int gap)
    : QLayout(parent), min_width_(min_width), gap_(gap) {
    setContentsMargins(0, 0, 0, 0);
}

CardGrid::~CardGrid() {
    clear();
}

void CardGrid::clear() {
    while (QLayoutItem* item = takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

void CardGrid::addItem(QLayoutItem* item) {
    items_.append(item);
}

QLayoutItem* CardGrid::itemAt(int index) const {
    return index >= 0 && index < items_.size() ? items_.at(index) : nullptr;
}

QLayoutItem* CardGrid::takeAt(int index) {
    return index >= 0 && index < items_.size() ? items_.takeAt(index) : nullptr;
}

int CardGrid::heightForWidth(int width) const {
    return arrange(QRect(0, 0, width, 0), false);
}

void CardGrid::setGeometry(const QRect& rect) {
    QLayout::setGeometry(rect);
    (void)arrange(rect, true);
}

QSize CardGrid::sizeHint() const {
    return {min_width_, heightForWidth(min_width_)};
}

QSize CardGrid::minimumSize() const {
    return {min_width_, 0};
}

int CardGrid::arrange(const QRect& rect, bool apply) const {
    if (items_.isEmpty()) {
        return 0;
    }
    const int width = std::max(rect.width(), min_width_);
    const int columns = std::max(1, (width + gap_) / (min_width_ + gap_));
    const int cell = (width - (columns - 1) * gap_) / columns;
    int y = rect.y();
    for (int start = 0; start < items_.size(); start += columns) {
        int row = 0;
        for (int i = start; i < items_.size() && i < start + columns; ++i) {
            QLayoutItem* item = items_.at(i);
            row = std::max(row, item->hasHeightForWidth() ? item->heightForWidth(cell)
                                                          : item->sizeHint().height());
        }
        if (apply) {
            for (int i = start; i < items_.size() && i < start + columns; ++i) {
                const int column = i - start;
                items_.at(i)->setGeometry(QRect(rect.x() + column * (cell + gap_), y, cell, row));
            }
        }
        y += row + gap_;
    }
    return y - gap_ - rect.y();
}

int PackageTile::side(Size size) {
    switch (size) {
    case Size::Small:
        return 26;
    case Size::Large:
        return 60;
    case Size::Medium:
        break;
    }
    return 34;
}

PackageTile::PackageTile(Size size, const QString& name, const QString& color, QWidget* parent)
    : QWidget(parent), size_(size) {
    set_package(name, color);
    setFixedSize(sizeHint());
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void PackageTile::set_package(const QString& name, const QString& color) {
    text_ = services::pkg::PackageCatalog::monogram(name);
    color_ = Theme::color(color.toLatin1().constData());
    if (!color_.isValid()) {
        color_ = Theme::color(Theme::Color::kFgDim);
    }
    update();
}

void PackageTile::set_icon(const QPixmap& icon) {
    icon_ = icon;
    update();
}

void PackageTile::when_shown(std::function<void()> shown) {
    shown_ = std::move(shown);
    update();
}

void PackageTile::set_ring(const QColor& ring) {
    ring_ = ring;
    setFixedSize(sizeHint());
    update();
}

QSize PackageTile::sizeHint() const {
    const int ring = ring_.isValid() ? 4 : 0;
    return {side(size_) + ring, side(size_) + ring};
}

void PackageTile::paintEvent(QPaintEvent*) {
    if (shown_) {
        // Painted means on screen: a tile scrolled out of view never asks for its logo.
        QMetaObject::invokeMethod(this, std::exchange(shown_, nullptr), Qt::QueuedConnection);
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal radius = size_ == Size::Small ? 6 : size_ == Size::Large ? 14 : 8;
    QRectF box(0, 0, side(size_), side(size_));
    if (ring_.isValid()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(ring_);
        painter.drawRoundedRect(QRectF(rect()), radius + 2, radius + 2);
        box.translate(2, 2);
    }
    painter.setPen(Qt::NoPen);
    if (!icon_.isNull()) {
        painter.setBrush(QColor(0xe9, 0xed, 0xf4));
        painter.drawRoundedRect(box, radius, radius);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF inner = box.adjusted(box.width() * 0.14, box.height() * 0.14,
                                          -box.width() * 0.14, -box.height() * 0.14);
        painter.drawPixmap(inner, icon_, QRectF(icon_.rect()));
        return;
    }
    painter.setBrush(color_);
    painter.drawRoundedRect(box, radius, radius);
    const int px = size_ == Size::Small ? 10 : size_ == Size::Large ? 21 : 12;
    painter.setFont(mono(px, QFont::Bold));
    painter.setPen(Theme::color(Theme::Color::kInk));
    painter.drawText(box, Qt::AlignCenter, text_);
}

AddMark::AddMark(QWidget* parent) : QWidget(parent) {
    setFixedSize(26, 26);
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void AddMark::set_state(State state) {
    state_ = state;
    update();
}

void AddMark::set_hovered(bool hovered) {
    hovered_ = hovered;
    update();
}

void AddMark::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QColor fill = Theme::color(Theme::Color::kBase);
    QColor border = Theme::color(hovered_ ? "#39415a" : Theme::Color::kLine);
    QColor glyph = Theme::color(hovered_ ? Theme::Color::kFg : Theme::Color::kFgDim);
    if (state_ == State::Queued) {
        fill = Theme::color(Theme::Color::kAmber);
        border = Theme::color("#c97a2d");
        glyph = Theme::color("#17120b");
    } else if (state_ == State::Installed) {
        fill = QColor(78, 201, 138, 0x1f);
        border = Theme::color("#2c5c44");
        glyph = Theme::color(Theme::Color::kOk);
    }
    painter.setPen(QPen(border, 1));
    painter.setBrush(fill);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    LineIcon::paint(painter, state_ == State::Add ? LineIcon::Shape::Plus : LineIcon::Shape::Check,
                    QRectF(6, 6, 14, 14), glyph);
}

PackageCard::PackageCard(const Data& data, QWidget* parent) : QFrame(parent), id_(data.id) {
    setObjectName(QStringLiteral("PkCard"));
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
    setToolTip(QStringLiteral("Open %1's details").arg(data.name));
    const bool installed = !data.installed.isEmpty();
    const bool update = installed && !data.available.isEmpty();
    installed_only_ = installed && !update;
    Widgets::set_flag(this, "selected", data.queued);

    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(10, 10, 10, 9);
    column->setSpacing(9);

    auto* top = new QHBoxLayout;
    top->setSpacing(10);
    tile_ = new PackageTile(PackageTile::Size::Medium, data.name, data.color);
    top->addWidget(tile_);
    auto* who = new QVBoxLayout;
    who->setSpacing(1);
    auto* name = new ui::ElidedLabel(data.name);
    name->setObjectName(QStringLiteral("PkCardName"));
    QString sub = data.publisher;
    if (!data.why.isEmpty()) {
        sub += (sub.isEmpty() ? QString{} : QStringLiteral(" · ")) + data.why;
    }
    sub_ = new ui::ElidedLabel(sub);
    sub_->setObjectName(QStringLiteral("PkCardSub"));
    who->addWidget(name);
    who->addWidget(sub_);
    top->addLayout(who, 1);
    mark_ = new AddMark;
    mark_->set_state(installed_only_ ? AddMark::State::Installed
                     : data.queued   ? AddMark::State::Queued
                                     : AddMark::State::Add);
    mark_->setToolTip(installed_only_ ? QStringLiteral("Installed")
                      : data.queued   ? QStringLiteral("Remove %1 from the queue").arg(data.name)
                      : update        ? QStringLiteral("Queue the update of %1").arg(data.name)
                                      : QStringLiteral("Add %1 to the queue").arg(data.name));
    top->addWidget(mark_, 0, Qt::AlignTop);
    column->addLayout(top);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(8);
    auto* id = new ui::ElidedLabel(data.id);
    id->setObjectName(QStringLiteral("PkId"));
    bottom->addWidget(id, 1);
    if (update) {
        bottom->addWidget(
            ui::StatusPill::make(ui::StatusPill::State::Warning,
                                 QStringLiteral("%1 → %2").arg(data.installed, data.available)));
    } else if (installed) {
        bottom->addWidget(
            ui::StatusPill::make(ui::StatusPill::State::Done, QStringLiteral("Installed")));
    } else {
        QString right = data.version;
        if (!data.source.isEmpty() && data.source != QLatin1String("winget")) {
            right = (right.isEmpty() ? QString{} : right + QStringLiteral(" · ")) + data.source;
        }
        version_ = pk_label(right, "PkVersion");
        bottom->addWidget(version_);
    }
    column->addLayout(bottom);
    for (auto* pill : findChildren<QLabel*>()) {
        if (pill->objectName().startsWith(QLatin1String("Pill"))) {
            pill->setStyleSheet(
                QStringLiteral("font-size: 10px; padding: 1px 7px; border-radius: 8px;"));
        }
    }
}

void PackageCard::set_lines(const QString& publisher, const QString& why,
                            const QString& version) {
    QString sub = publisher;
    if (!why.isEmpty()) {
        sub += (sub.isEmpty() ? QString{} : QStringLiteral(" · ")) + why;
    }
    sub_->set_full_text(sub);
    if (version_ != nullptr) {
        version_->setText(version);
    }
}

QSize PackageCard::sizeHint() const {
    return {250, QFrame::sizeHint().height()};
}

QSize PackageCard::minimumSizeHint() const {
    return {232, QFrame::minimumSizeHint().height()};
}

void PackageCard::mouseReleaseEvent(QMouseEvent* event) {
    const QPoint at = event->position().toPoint();
    if (event->button() == Qt::LeftButton && rect().contains(at)) {
        // The + mark queues it; anywhere else on the card opens its details.
        if (!installed_only_ && on_mark(at)) {
            Q_EMIT toggled(id_);
        } else {
            Q_EMIT opened(id_);
        }
    }
    QFrame::mouseReleaseEvent(event);
}

QWidget* PackageCard::mark() const noexcept {
    return mark_;
}

bool PackageCard::on_mark(const QPoint& at) const {
    // A little more than the mark itself, so it is easy to hit.
    const QRect mark(mark_->mapTo(this, QPoint(0, 0)), mark_->size());
    return mark.adjusted(-6, -6, 6, 6).contains(at);
}

void PackageCard::mouseDoubleClickEvent(QMouseEvent* event) {
    // The second press of a double click is a click of its own: nothing more to do.
    QFrame::mouseDoubleClickEvent(event);
}

void PackageCard::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !installed_only_) {
        Q_EMIT toggled(id_);
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        Q_EMIT opened(id_);
        return;
    }
    QFrame::keyPressEvent(event);
}

void PackageCard::enterEvent(QEnterEvent* event) {
    QFrame::enterEvent(event);
}

void PackageCard::leaveEvent(QEvent* event) {
    mark_->set_hovered(false);
    QFrame::leaveEvent(event);
}

void PackageCard::mouseMoveEvent(QMouseEvent* event) {
    // The mark lights up only under the pointer, since a click elsewhere opens the details.
    mark_->set_hovered(!installed_only_ && on_mark(event->position().toPoint()));
    QFrame::mouseMoveEvent(event);
}

CategoryChip::CategoryChip(const QString& label, int count, QWidget* parent)
    : QAbstractButton(parent), count_(count) {
    setText(label);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
}

void CategoryChip::set_count(int count) {
    count_ = count;
    updateGeometry();
    update();
}

QSize CategoryChip::sizeHint() const {
    const QFontMetrics label(font());
    const QFontMetrics note(mono(10));
    const int counted = count_ < 0 ? 0 : 5 + note.horizontalAdvance(QString::number(count_));
    return {label.horizontalAdvance(text()) + counted + 22, label.height() + 8};
}

void CategoryChip::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool on = isChecked();
    const bool hover = underMouse();
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor fill = Qt::transparent;
    if (on) {
        fill = QColor(255, 159, 69, 0x1f);
    } else if (hover) {
        fill = Theme::color(Theme::Color::kRaised);
    }
    painter.setBrush(fill);
    painter.setPen(QPen(Theme::color(on ? "#a8672a" : Theme::Color::kLine), 1));
    painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);
    const QFontMetrics label(font());
    int x = 11;
    painter.setPen(Theme::color(on      ? Theme::Color::kAmber
                                : hover ? Theme::Color::kFg
                                        : Theme::Color::kFgDim));
    painter.drawText(QRect(x, 0, label.horizontalAdvance(text()), height()), Qt::AlignVCenter,
                     text());
    if (count_ < 0) {
        return;
    }
    x += label.horizontalAdvance(text()) + 5;
    painter.setFont(mono(10));
    painter.setPen(Theme::color(on ? "#d08a46" : Theme::Color::kFgFaint));
    painter.drawText(QRect(x, 0, width() - x, height()), Qt::AlignVCenter, QString::number(count_));
}

SearchField::SearchField(const QString& placeholder, bool small, QWidget* parent)
    : QFrame(parent), small_(small) {
    setObjectName(QStringLiteral("PkSearch"));
    Widgets::set_flag(this, "small", small);
    setFixedHeight(small ? 30 : 38);
    setCursor(Qt::IBeamCursor);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(small ? 32 : 37, 0, 11, 0);
    row->setSpacing(9);
    edit_ = new QLineEdit;
    edit_->setObjectName(QStringLiteral("PkSearchEdit"));
    edit_->setPlaceholderText(placeholder);
    edit_->setClearButtonEnabled(false);
    edit_->setFrame(false);
    // The whole height of the field, so a click above or below the text still lands in it.
    edit_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    edit_->installEventFilter(this);
    row->addWidget(edit_, 1);
    if (!small) {
        auto* key = pk_label(QStringLiteral("/"), "PkKbd");
        key->setAttribute(Qt::WA_TransparentForMouseEvents);
        key->setToolTip(QStringLiteral("Press / to search"));
        key->setFixedHeight(19);
        key->setAlignment(Qt::AlignCenter);
        row->addWidget(key, 0, Qt::AlignVCenter);
    }
    setFocusProxy(edit_);
}

void SearchField::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        edit_->setFocus(Qt::MouseFocusReason);
        // Left of the text puts the caret at its start, anywhere else at its end.
        edit_->setCursorPosition(event->position().x() < edit_->x() ? 0 : edit_->text().size());
        event->accept();
        return;
    }
    QFrame::mousePressEvent(event);
}

bool SearchField::eventFilter(QObject* watched, QEvent* event) {
    if (watched == edit_ &&
        (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
        Widgets::set_flag(this, "focused", event->type() == QEvent::FocusIn);
        update();
    }
    if (watched == edit_ && event->type() == QEvent::KeyPress &&
        dynamic_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape && !edit_->text().isEmpty()) {
        edit_->clear();
        return true;
    }
    return QFrame::eventFilter(watched, event);
}

void SearchField::paintEvent(QPaintEvent* event) {
    QFrame::paintEvent(event);
    QPainter painter(this);
    const bool focused = property("focused").toBool();
    const int glyph = small_ ? 15 : 17;
    LineIcon::paint(painter, LineIcon::Shape::Search,
                    QRectF(11, (height() - glyph) / 2.0, glyph, glyph),
                    Theme::color(focused ? Theme::Color::kAmber : Theme::Color::kFgFaint));
}

CommandBox::CommandBox(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("PkCmd"));
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(8, 7, 8, 7);
    row->setSpacing(6);
    auto* prompt = pk_label(QStringLiteral("$"), "PkCmdPrompt");
    row->addWidget(prompt, 0, Qt::AlignTop);
    text_ = pk_label({}, "PkCmdText");
    text_->setWordWrap(true);
    text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(text_, 1);
    copy_ = new QPushButton(QStringLiteral("Copy"));
    copy_->setObjectName(QStringLiteral("PkCmdCopy"));
    copy_->setCursor(Qt::PointingHandCursor);
    copy_->setToolTip(QStringLiteral("Copy the command"));
    row->addWidget(copy_, 0, Qt::AlignTop);
    connect(copy_, &QPushButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(command());
        copy_->setText(QStringLiteral("Copied"));
        QTimer::singleShot(1500, copy_,
                           [button = copy_] { button->setText(QStringLiteral("Copy")); });
    });
}

void CommandBox::set_command(const QString& command) {
    text_->setText(command);
    text_->setToolTip(command);
}

QString CommandBox::command() const {
    return text_->text();
}

class StateBox::Glyph final : public QWidget {
public:
    explicit Glyph(LineIcon::Shape shape) : shape_(shape) { setFixedSize(30, 30); }

    void set_shape(LineIcon::Shape shape) {
        shape_ = shape;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        LineIcon::paint(painter, shape_, QRectF(rect()), Theme::color(Theme::Color::kFgFaint));
    }

private:
    LineIcon::Shape shape_;
};

StateBox::StateBox(LineIcon::Shape shape, QWidget* parent) : QWidget(parent) {
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(30, 40, 30, 40);
    column->setSpacing(10);
    column->addStretch(1);
    glyph_ = new Glyph(shape);
    column->addWidget(glyph_, 0, Qt::AlignHCenter);
    title_ = pk_label({}, "PkStateTitle");
    title_->setAlignment(Qt::AlignCenter);
    column->addWidget(title_, 0, Qt::AlignHCenter);
    text_ = pk_label({}, "PkStateText");
    text_->setAlignment(Qt::AlignCenter);
    text_->setWordWrap(true);
    text_->setFixedWidth(420);
    auto* text_row = new QHBoxLayout;
    text_row->addStretch(1);
    text_row->addWidget(text_);
    text_row->addStretch(1);
    column->addLayout(text_row);
    buttons_ = new QHBoxLayout;
    buttons_->setSpacing(8);
    column->addLayout(buttons_);
    buttons_->setAlignment(Qt::AlignHCenter);
    column->addStretch(2);
}

void StateBox::set_text(const QString& title, const QString& text) {
    title_->setText(title);
    text_->setText(text);
}

void StateBox::set_shape(LineIcon::Shape shape) {
    glyph_->set_shape(shape);
}

QPushButton* StateBox::add_button(const QString& text, const char* role) {
    auto* button = Widgets::button(text, role);
    buttons_->addWidget(button);
    return button;
}

void StateBox::clear_buttons() {
    while (QLayoutItem* item = buttons_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

JobBar::JobBar(QWidget* parent) : QWidget(parent) {
    setFixedHeight(5);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void JobBar::set(double fraction, bool done, bool indeterminate) {
    fraction_ = std::clamp(fraction, 0.0, 1.0);
    done_ = done;
    if (indeterminate != indeterminate_) {
        indeterminate_ = indeterminate;
        if (indeterminate_ && timer_ == 0) {
            timer_ = startTimer(60);
        } else if (!indeterminate_ && timer_ != 0) {
            killTimer(timer_);
            timer_ = 0;
        }
    }
    update();
}

void JobBar::timerEvent(QTimerEvent*) {
    phase_ = (phase_ + 1) % 16;
    update();
}

void JobBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF box(rect());
    QPainterPath clip;
    clip.addRoundedRect(box, 2.5, 2.5);
    painter.setClipPath(clip);
    painter.fillRect(box, Theme::color("#20252f"));
    const QColor fill = Theme::color(done_ ? Theme::Color::kOk : Theme::Color::kAmber);
    if (indeterminate_) {
        painter.fillRect(box, QColor(255, 159, 69, 0x55));
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        for (int x = -16 + phase_; x < width() + 16; x += 16) {
            QPainterPath stripe;
            stripe.moveTo(x, box.bottom());
            stripe.lineTo(x + 6, box.bottom());
            stripe.lineTo(x + 11, box.top());
            stripe.lineTo(x + 5, box.top());
            stripe.closeSubpath();
            painter.drawPath(stripe);
        }
        return;
    }
    painter.fillRect(QRectF(box.left(), box.top(), box.width() * fraction_, box.height()), fill);
}

LogoBook::LogoBook(services::PackagesService& service, QObject* parent)
    : QObject(parent), service_(service) {
    // Turning site icons on or off changes which logos exist: ask again, for the tiles on screen
    // too.
    connect(&service_, &services::PackagesService::logos_changed, this, [this] {
        known_.clear();
        none_.clear();
        const auto shown = std::exchange(shown_, {});
        for (const auto& tile : shown) {
            if (!tile.tile.isNull()) {
                tile.tile->set_icon({});
                apply(tile.tile, tile.id, tile.source);
            }
        }
    });
}

QPixmap LogoBook::pixmap_of(const QByteArray& data) {
    QBuffer buffer;
    buffer.setData(data);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return {};
    }
    QImageReader reader(&buffer);
    QImage best;
    const int count = std::max(1, reader.imageCount());
    for (int i = 0; i < count; ++i) {
        if (i > 0 && !reader.jumpToImage(i)) {
            break;
        }
        const QImage image = reader.read();
        if (!image.isNull() && image.width() * image.height() > best.width() * best.height()) {
            best = image;
        }
    }
    return best.isNull() ? QPixmap{} : QPixmap::fromImage(best);
}

QString LogoBook::key_of(const QString& id, const QString& source) {
    return source + QLatin1Char('/') + id.toLower();
}

void LogoBook::apply(PackageTile* tile, const QString& id, const QString& source) {
    if (tile == nullptr || id.isEmpty()) {
        return;
    }
    const QString key = key_of(id, source);
    if (shown_.size() > 512) {
        shown_.erase(std::remove_if(shown_.begin(), shown_.end(),
                                    [](const Shown& s) { return s.tile.isNull(); }),
                     shown_.end());
    }
    shown_.push_back({tile, id, source});
    if (const auto it = known_.constFind(key); it != known_.constEnd()) {
        tile->set_icon(*it);
        return;
    }
    if (none_.contains(key)) {
        return;
    }
    QPointer<LogoBook> self(this);
    QPointer<PackageTile> guard(tile);
    tile->when_shown([self, guard, id, source] {
        if (!self.isNull() && !guard.isNull()) {
            self->want(guard, id, source, true);
        }
    });
    // Asked now, behind the painted ones: by the time it is scrolled to, it is there.
    QMetaObject::invokeMethod(
        this,
        [self, guard, id, source] {
            if (!self.isNull() && !guard.isNull()) {
                self->want(guard, id, source, false);
            }
        },
        Qt::QueuedConnection);
}

void LogoBook::want(PackageTile* tile, const QString& id, const QString& source, bool shown) {
    const QString key = key_of(id, source);
    if (const auto it = known_.constFind(key); it != known_.constEnd()) {
        tile->set_icon(*it);
        return;
    }
    if (none_.contains(key)) {
        return;
    }
    auto& waiting = waiting_[key];
    if (!waiting.contains(tile)) {
        waiting.push_back(tile);
    }
    if (in_progress_.contains(key)) {
        // Asked already: its answer reaches this tile too.
        return;
    }
    const auto queued = std::find_if(queue_.begin(), queue_.end(),
                                     [&key](const Wanted& w) { return w.key == key; });
    if (queued == queue_.end()) {
        queue_.push_back({key, id, source, shown});
    } else if (shown && !queued->shown) {
        // Queued for a tile off screen: on screen now, it goes first.
        Wanted promoted = *queued;
        promoted.shown = true;
        queue_.erase(queued);
        queue_.push_back(promoted);
    }
    pump();
}

void LogoBook::pump() {
    while (in_flight_ < kMaxInFlight && !queue_.empty()) {
        // What is on screen first, the newest first: the page on screen now, not the one
        // scrolled or paged past.
        auto pick =
            std::find_if(queue_.rbegin(), queue_.rend(), [](const Wanted& w) { return w.shown; });
        if (pick == queue_.rend()) {
            pick = queue_.rbegin();
        }
        const Wanted next = *pick;
        queue_.erase(std::next(pick).base());
        auto& waiting = waiting_[next.key];
        waiting.erase(std::remove_if(waiting.begin(), waiting.end(),
                                     [](const QPointer<PackageTile>& t) { return t.isNull(); }),
                      waiting.end());
        if (waiting.isEmpty()) {
            // Every tile that wanted it is gone: not worth a request.
            waiting_.remove(next.key);
            continue;
        }
        ++in_flight_;
        in_progress_.insert(next.key);
        QPointer<LogoBook> self(this);
        const QString key = next.key;
        service_.logo(
            next.id, next.source,
            [self, key](const services::PackagesService::Reply<QByteArray>& reply) {
                if (self.isNull()) {
                    return;
                }
                --self->in_flight_;
                self->in_progress_.remove(key);
                const QPixmap pixmap = reply.value.isEmpty() ? QPixmap{} : pixmap_of(reply.value);
                if (pixmap.isNull()) {
                    self->none_.insert(key);
                } else {
                    self->known_.insert(key, pixmap);
                }
                for (const auto& waiter : self->waiting_.take(key)) {
                    if (!waiter.isNull() && !pixmap.isNull()) {
                        waiter->set_icon(pixmap);
                    }
                }
                self->pump();
            });
    }
}

}  // namespace lsw::host::manager
