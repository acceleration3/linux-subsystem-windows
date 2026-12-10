#include "lsw/host/manager/guest_stop.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QList>
#include <chrono>
#include <cstdio>

using lsw::host::manager::GuestStop;
using std::chrono::milliseconds;

namespace {

int g_failures = 0;

void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
    if (!ok) {
        ++g_failures;
    }
}

struct Machine {
    bool running = true;
    bool obeys_button = false;
    bool obeys_power_off = true;
    int presses = 0;
    int power_offs = 0;
    qint64 withheld_kib = 0;
};

struct Case {
    Machine machine;
    QList<bool> stopping;
    QList<bool> stopped;
    GuestStop stop;

    explicit Case(Machine start = {}, milliseconds wait = milliseconds{5000},
                  milliseconds press_again = milliseconds{5000})
        : machine(start), stop(GuestStop::Host{[this] { return machine.running; },
                                               [this] {
                                                   ++machine.presses;
                                                   if (machine.obeys_button) {
                                                       machine.running = false;
                                                   }
                                               },
                                               [this] {
                                                   ++machine.power_offs;
                                                   if (machine.obeys_power_off) {
                                                       machine.running = false;
                                                   }
                                               },
                                               [this] { return machine.withheld_kib; }},
                               nullptr, wait, press_again, milliseconds{10}) {
        QObject::connect(&stop, &GuestStop::stopping_changed,
                         [this](bool now) { stopping << now; });
        QObject::connect(&stop, &GuestStop::stopped, [this](bool forced) { stopped << forced; });
    }
};

void spin(int ms) {
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    {
        Machine obedient;
        obedient.obeys_button = true;
        Case c{obedient};
        c.stop.request();
        check(c.stop.stopping() && c.stopping == QList<bool>{true},
              "a stop request is shown as stopping until the guest is off");
        spin(60);
        check(c.machine.presses == 1 && c.machine.power_offs == 0,
              "a guest that obeys the power button is asked once and never powered off");
        check(!c.stop.stopping() && c.stopping == (QList<bool>{true, false}) &&
                  c.stopped == QList<bool>{false},
              "and the stop ends, not forced, when the guest is off");
    }
    {
        Case c{Machine{}, milliseconds{150}};
        c.stop.request();
        spin(60);
        check(c.stop.stopping() && c.machine.power_offs == 0,
              "a guest that ignores the power button is waited for");
        spin(300);
        check(c.machine.power_offs == 1 && !c.machine.running,
              "the wait is bounded: the guest is powered off at the deadline");
        check(!c.stop.stopping() && c.stopped == QList<bool>{true},
              "and the stop ends as forced, so the manager is never left on a running guest");
    }
    {
        Case c{Machine{}, milliseconds{5000}, milliseconds{40}};
        c.stop.request();
        spin(200);
        check(c.machine.presses >= 3 && c.machine.power_offs == 0,
              "the power button is pressed again while Windows ignores it");
        c.stop.request();
        check(c.machine.power_offs == 1 && !c.stop.stopping() && c.stopped == QList<bool>{true},
              "asking again while it is stopping powers the guest off at once");
    }
    {
        Machine stubborn;
        stubborn.obeys_power_off = false;
        Case c{stubborn, milliseconds{50}};
        c.stop.request();
        spin(200);
        check(c.stop.stopping() && c.machine.power_offs >= 3 && c.stopped.isEmpty(),
              "a power-off that libvirt refuses is tried again, and the stop is not reported done");
        c.machine.obeys_power_off = true;
        spin(60);
        check(!c.stop.stopping() && c.stopped == QList<bool>{true},
              "until the guest is really off");
    }
    {
        Machine off;
        off.running = false;
        Case c{off};
        c.stop.request();
        check(!c.stop.stopping() && c.machine.presses == 0 && c.stopping.isEmpty() &&
                  c.stopped.isEmpty(),
              "with no guest running, a stop request does nothing");
    }
    {
        Machine obedient;
        obedient.obeys_button = true;
        Case c{obedient};
        c.stop.request();
        spin(40);
        c.machine.running = true;
        c.stop.request();
        spin(40);
        check(c.machine.presses == 2 && c.machine.power_offs == 0 &&
                  c.stopped == (QList<bool>{false, false}),
              "a guest started again can be stopped again, gently");
    }

    {
        Machine lent;
        lent.withheld_kib = 3 * 1024 * 1024 - 5;
        Case c{lent, milliseconds{100}};
        c.stop.request();
        check(c.stop.withheld_kib() == lent.withheld_kib &&
                  c.stop.deadline() == milliseconds{100} + 3 * GuestStop::kWaitPerWithheldGib,
              "a guest the host was lent memory from gets longer to shut down: it takes that "
              "memory back first");
        spin(300);
        check(c.stop.stopping() && c.machine.power_offs == 0,
              "and is not powered off at the plain deadline while it does");
        c.stop.request();
    }
    {
        Machine odd;
        odd.withheld_kib = -4096;
        Case c{odd, milliseconds{100}};
        c.stop.request();
        check(c.stop.deadline() == milliseconds{100}, "a nonsense reading adds no wait");
        c.stop.request();
    }

    std::printf("%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
