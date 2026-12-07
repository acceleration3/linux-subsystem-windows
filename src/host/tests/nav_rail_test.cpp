#include "lsw/host/manager/nav_rail.hpp"
#include "lsw/host/ui/theme.hpp"

#include <QApplication>
#include <QList>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QWidget>
#include <algorithm>
#include <cstdio>

using lsw::host::manager::NavRail;

namespace {

int g_failures = 0;

void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
    if (!ok) {
        ++g_failures;
    }
}

QList<QPushButton*> items_of(const NavRail& rail) {
    QList<QPushButton*> items =
        rail.findChildren<QPushButton*>(QString::fromLatin1(lsw::host::ui::Theme::Role::kNavItem));
    std::sort(items.begin(), items.end(),
              [](const QPushButton* a, const QPushButton* b) { return a->y() < b->y(); });
    return items;
}

bool every_item_whole(const QList<QPushButton*>& items) {
    for (const QPushButton* item : items) {
        if (item->height() < item->sizeHint().height()) {
            std::printf("     the item at y %d is %d px high and needs %d\n", item->y(),
                        item->height(), item->sizeHint().height());
            return false;
        }
    }
    return true;
}

bool none_overlap(const QList<QPushButton*>& items) {
    for (qsizetype i = 1; i < items.size(); ++i) {
        if (items[i]->y() < items[i - 1]->y() + items[i - 1]->height())
            return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    QTemporaryDir home;
    qputenv("HOME", home.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    lsw::host::ui::Theme::apply();

    // The main window holds the rail as a child, which a layout never clamps to its minimum.
    QWidget window;
    window.resize(400, 900);
    NavRail rail(&window);
    rail.setGeometry(0, 0, rail.width(), 900);
    window.show();
    QApplication::processEvents();
    const QList<QPushButton*> tall = items_of(rail);
    check(tall.size() == static_cast<qsizetype>(NavRail::Page::Count),
          "the rail holds one item per page");
    check(every_item_whole(tall) && none_overlap(tall), "a tall rail shows every item whole");

    // A tiling compositor gives a window the height it chooses, below its minimum.
    window.resize(400, 360);
    rail.setGeometry(0, 0, rail.width(), 360);
    QApplication::processEvents();
    const QList<QPushButton*> short_items = items_of(rail);
    check(every_item_whole(short_items), "a short rail keeps every item at its own height");
    check(none_overlap(short_items), "and lays no item over another");

    auto* scroll = rail.findChild<QScrollArea*>();
    check(scroll != nullptr && scroll->verticalScrollBar()->maximum() > 0,
          "the items scroll instead");
    if (scroll != nullptr && !short_items.isEmpty()) {
        QPushButton* last = short_items.back();
        scroll->ensureWidgetVisible(last);
        QApplication::processEvents();
        const QRect seen{last->mapTo(scroll->viewport(), QPoint{}), last->size()};
        check(scroll->viewport()->rect().contains(seen), "and the last item scrolls into view");
    }

    std::printf("%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
