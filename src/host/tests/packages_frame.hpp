#pragma once

// The Packages page in a window like the manager's (the rail, the bar with the page's summary
// and actions, the status strip), and what the page tests and the live run use to drive it.

#include "lsw/host/manager/nav_rail.hpp"
#include "lsw/host/manager/packages_page.hpp"
#include "lsw/host/services/packages_service.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QThread>
#include <QVBoxLayout>
#include <functional>

namespace pkg_frame {

using lsw::host::manager::NavRail;
using lsw::host::manager::PackagesPage;
using lsw::host::services::PackagesService;
using lsw::host::ui::Theme;
using lsw::host::ui::Widgets;

inline bool wait_for(const std::function<bool()>& done, int timeout_ms = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeout_ms) {
            return false;
        }
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return true;
}

inline void settle(int ms = 150) {
    wait_for([] { return false; }, ms);
}


struct Frame {
    QWidget window;
    NavRail* rail = nullptr;
    QLabel* title = nullptr;
    QLabel* detail = nullptr;
    QLabel* status = nullptr;
    PackagesPage* page = nullptr;
};

inline void frame_page(Frame& frame, PackagesService& service) {
    auto* columns = new QHBoxLayout(&frame.window);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);
    frame.rail = new NavRail;
    frame.rail->set_identity(
        QStringLiteral("lsw"),
        QStringLiteral(
            "Windows 11 Pro 26200\n8 cores · 8 GiB · 60 GiB\nAMD Radeon RX 9070 XT +1 render"));
    frame.rail->set_agent_online(true);
    frame.rail->set_running(true);
    frame.rail->set_guest_provisioned(true);
    frame.rail->set_current(NavRail::Page::Packages);
    columns->addWidget(frame.rail);
    auto* right = new QWidget;
    auto* column = new QVBoxLayout(right);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto* bar = new QWidget;
    Theme::surface(bar, Theme::Role::kContentBar);
    auto* bar_row = new QHBoxLayout(bar);
    bar_row->setContentsMargins(14, 9, 14, 9);
    bar_row->setSpacing(10);
    frame.title = new QLabel(QStringLiteral("Packages"));
    QFont font = frame.title->font();
    font.setPixelSize(14);
    font.setWeight(QFont::DemiBold);
    frame.title->setFont(font);
    frame.detail = Widgets::meta({});
    bar_row->addWidget(frame.title);
    bar_row->addWidget(frame.detail);
    bar_row->addStretch(1);
    frame.page = new PackagesPage(service);
    bar_row->addWidget(frame.page->bar_actions());
    column->addWidget(bar);
    column->addWidget(frame.page, 1);
    auto* strip = new QWidget;
    Theme::surface(strip, Theme::Role::kStatusStrip);
    auto* strip_row = new QHBoxLayout(strip);
    strip_row->setContentsMargins(14, 5, 14, 5);
    frame.status = Widgets::meta({});
    strip_row->addWidget(frame.status, 1);
    column->addWidget(strip);
    columns->addWidget(right, 1);
    const auto refresh = [&frame] {
        frame.detail->setText(frame.page->summary());
        frame.status->setText(frame.page->status_facts().join(QStringLiteral("   │   ")));
    };
    QObject::connect(frame.page, &PackagesPage::summary_changed, frame.page, refresh);
    QObject::connect(&service, &PackagesService::installed_changed, frame.rail, [&frame, &service] {
        frame.rail->set_package_updates(service.update_count());
    });
    refresh();
    frame.window.resize(1180, 760);
    frame.window.show();
}

inline void shoot(Frame& frame, const QString& dir, const QString& name) {
    if (dir.isEmpty()) {
        return;
    }
    settle(250);
    frame.window.grab().save(QDir(dir).filePath(name + QStringLiteral(".png")));
}

template<typename T>
T* find(QWidget* root, const std::function<bool(T*)>& pick) {
    for (T* widget : root->findChildren<T*>()) {
        if (pick(widget)) {
            return widget;
        }
    }
    return nullptr;
}

inline QPushButton* button(QWidget* root, const QString& text) {
    return find<QPushButton>(root,
                             [&](QPushButton* b) { return b->isVisible() && b->text() == text; });
}


}  // namespace pkg_frame
