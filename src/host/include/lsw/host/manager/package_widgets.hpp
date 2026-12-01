#pragma once

#include "lsw/host/ui/line_icon.hpp"

#include <QAbstractButton>
#include <QColor>
#include <QFrame>
#include <QHash>
#include <QLayout>
#include <QList>
#include <QObject>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>
#include <cstdint>
#include <functional>

class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace lsw::host::ui {
class ElidedLabel;
}

namespace lsw::host::services {
class PackagesService;
}

namespace lsw::host::manager {

// A package's tile: its icon when one is known, else its initials on its catalog colour.
class PackageTile final : public QWidget {
public:
    enum class Size : std::uint8_t { Small, Medium, Large };

    PackageTile(Size size, const QString& name, const QString& color, QWidget* parent = nullptr);

    void set_package(const QString& name, const QString& color);
    // A logo, drawn on a light plate so dark logos stay visible; a null pixmap brings the
    // initials back.
    void set_icon(const QPixmap& icon);
    void set_ring(const QColor& ring);

    [[nodiscard]] bool has_icon() const noexcept { return !icon_.isNull(); }

    // Runs shown once, the first time the tile paints: when it is on screen.
    void when_shown(std::function<void()> shown);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] static int side(Size size);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    Size size_;
    QString text_;
    QColor color_;
    QColor ring_;
    QPixmap icon_;
    std::function<void()> shown_;
};

// The add mark on a catalog card: + when not queued, a filled check when queued, a green check
// when installed.
class AddMark final : public QWidget {
public:
    enum class State : std::uint8_t { Add, Queued, Installed };

    explicit AddMark(QWidget* parent = nullptr);
    void set_state(State state);
    void set_hovered(bool hovered);

    [[nodiscard]] QSize sizeHint() const override { return {26, 26}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    State state_ = State::Add;
    bool hovered_ = false;
};

class PackageCard final : public QFrame {
    Q_OBJECT
public:
    struct Data {
        QString id;
        QString name;
        QString publisher;
        QString why;
        QString color;
        QString version;
        QString installed;
        QString available;
        QString source;
        bool queued = false;
    };

    explicit PackageCard(const Data& data, QWidget* parent = nullptr);

    [[nodiscard]] const QString& id() const noexcept { return id_; }

    [[nodiscard]] PackageTile* tile() const noexcept { return tile_; }
    // The + that queues it (a click elsewhere on the card opens its details).
    [[nodiscard]] QWidget* mark() const noexcept;

    // New text for the line under the name and the version, once more is known of the package.
    void set_lines(const QString& publisher, const QString& why, const QString& version);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

Q_SIGNALS:
    void toggled(const QString& id);
    void opened(const QString& id);

protected:
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    [[nodiscard]] bool on_mark(const QPoint& at) const;

    QString id_;
    PackageTile* tile_ = nullptr;
    ui::ElidedLabel* sub_ = nullptr;
    QLabel* version_ = nullptr;
    AddMark* mark_ = nullptr;
    bool installed_only_ = false;
};

// The logos the Packages page shows, asked of PackagesService once per package and kept for
// the session. Every tile given asks for its logo at once, so a page's cards scrolled out of
// view have theirs when they come into view; the tiles painted go first, the newest first. At
// most kMaxInFlight logos are asked at once (they share one HTTP/2 connection per host), and one
// whose tiles are all gone by its turn is not asked. A tile keeps its initials until its logo
// comes, and for good when there is none.
class LogoBook final : public QObject {
public:
    static constexpr int kMaxInFlight = 32;

    explicit LogoBook(services::PackagesService& service, QObject* parent = nullptr);

    void apply(PackageTile* tile, const QString& id, const QString& source = {});

    // The largest image in data (an .ico holds several), empty for none.
    [[nodiscard]] static QPixmap pixmap_of(const QByteArray& data);

    // Logos asked and not answered yet, and those waiting for their turn.
    [[nodiscard]] int in_flight() const noexcept { return in_flight_; }

    [[nodiscard]] int queued() const noexcept { return static_cast<int>(queue_.size()); }

private:
    struct Wanted {
        QString key;
        QString id;
        QString source;
        // A painted tile wants it: before the ones not on screen.
        bool shown = false;
    };

    struct Shown {
        QPointer<PackageTile> tile;
        QString id;
        QString source;
    };

    [[nodiscard]] static QString key_of(const QString& id, const QString& source);
    void want(PackageTile* tile, const QString& id, const QString& source, bool shown);
    void pump();

    services::PackagesService& service_;
    QHash<QString, QPixmap> known_;
    QSet<QString> none_;
    QHash<QString, QVector<QPointer<PackageTile>>> waiting_;
    QVector<Wanted> queue_;
    QVector<Shown> shown_;
    QSet<QString> in_progress_;
    int in_flight_ = 0;
};

// A chip with its count; a negative count shows none.
class CategoryChip final : public QAbstractButton {
public:
    CategoryChip(const QString& label, int count, QWidget* parent = nullptr);
    void set_count(int count);
    [[nodiscard]] QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    int count_ = 0;
};

// The search box: a glyph, a frameless line edit and the "/" hint, amber while focused.
class SearchField final : public QFrame {
    Q_OBJECT
public:
    SearchField(const QString& placeholder, bool small, QWidget* parent = nullptr);

    [[nodiscard]] QLineEdit* edit() const noexcept { return edit_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    // A press anywhere on the field, its icon, padding or the / key, types into it.
    void mousePressEvent(QMouseEvent* event) override;

private:
    QLineEdit* edit_ = nullptr;
    bool small_ = false;
};

// "$ lsw pkg …" with a Copy button.
class CommandBox final : public QFrame {
public:
    explicit CommandBox(QWidget* parent = nullptr);
    void set_command(const QString& command);
    [[nodiscard]] QString command() const;

private:
    QLabel* text_ = nullptr;
    QPushButton* copy_ = nullptr;
};

// A centred state: a glyph, a title, a sentence or two and its buttons.
class StateBox final : public QWidget {
public:
    explicit StateBox(ui::LineIcon::Shape shape, QWidget* parent = nullptr);

    void set_text(const QString& title, const QString& text);
    QPushButton* add_button(const QString& text, const char* role = nullptr);
    void clear_buttons();
    void set_shape(ui::LineIcon::Shape shape);

private:
    class Glyph;
    Glyph* glyph_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* text_ = nullptr;
    QHBoxLayout* buttons_ = nullptr;
};

// A thin progress bar like the design's: amber while running, green when done, striped when
// the installer reports no progress.
class JobBar final : public QWidget {
public:
    explicit JobBar(QWidget* parent = nullptr);
    void set(double fraction, bool done, bool indeterminate);

    [[nodiscard]] QSize sizeHint() const override { return {150, 5}; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void timerEvent(QTimerEvent* event) override;

private:
    double fraction_ = 0;
    bool done_ = false;
    bool indeterminate_ = false;
    int phase_ = 0;
    int timer_ = 0;
};

// Cards in as many equal columns as fit at least min_width each, like CSS's
// repeat(auto-fill, minmax(min_width, 1fr)); rows take their tallest card's height.
class CardGrid final : public QLayout {
public:
    CardGrid(QWidget* parent, int min_width, int gap);
    ~CardGrid() override;

    void addItem(QLayoutItem* item) override;

    [[nodiscard]] int count() const override { return static_cast<int>(items_.size()); }

    [[nodiscard]] QLayoutItem* itemAt(int index) const override;
    QLayoutItem* takeAt(int index) override;

    [[nodiscard]] Qt::Orientations expandingDirections() const override { return Qt::Horizontal; }

    [[nodiscard]] bool hasHeightForWidth() const override { return true; }

    [[nodiscard]] int heightForWidth(int width) const override;
    void setGeometry(const QRect& rect) override;
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSize() const override;
    void clear();

private:
    [[nodiscard]] int arrange(const QRect& rect, bool apply) const;

    QList<QLayoutItem*> items_;
    int min_width_;
    int gap_;
};

[[nodiscard]] QLabel* pk_label(const QString& text, const char* role);

}  // namespace lsw::host::manager
