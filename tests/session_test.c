#include "session.h"
#include "display.h"
#include "power.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

struct ChargeDisplay { bool open; };
static struct ChargeDisplay panel;
static struct Scenario {
    uint64_t now, press, release, loss, reconnect;
    uint64_t keyAt, panelAt, batteryAt, readyAt;
    enum SupplyState state;
    unsigned failures, frames, opens, readyChecks, lit, dark, handoffs;
    uint64_t firstMs, offMs;
    int firstPercent;
    bool moving, failHandoff;
} test;

static void Reset(void)
{
    assert(!panel.open);
    test = (struct Scenario){ .state = SUPPLY_CHARGING, .firstPercent = -2 };
}

uint64_t NowMs(void) { return test.now; }
void WaitUntil(uint64_t deadline)
{
    assert(deadline > test.now && deadline < 20000);
    test.now = deadline;
}

int OpenPowerKey(void)
{
    return test.now >= test.keyAt ? open("/dev/null", O_RDONLY) : -1;
}

int PowerKeyDown(int fd)
{
    assert(fd >= 0);
    return test.now >= test.press && test.now < test.release;
}

struct Battery ReadBattery(void)
{
    if (test.now < test.batteryAt)
        return (struct Battery){ -1, SUPPLY_UNKNOWN };
    if (test.now >= test.loss && test.now < test.reconnect)
        return (struct Battery){ 68, SUPPLY_DISCHARGING };
    return (struct Battery){ 68, test.state };
}

bool ConfirmBootReady(void)
{
    assert(test.frames || test.dark);
    test.readyChecks++;
    return test.now >= test.readyAt;
}

ChargeDisplay *OpenDisplay(void)
{
    assert(!panel.open);
    if (test.now < test.panelAt)
        return NULL;
    test.opens++;
    panel.open = true;
    return &panel;
}

int PresentChargeFrame(ChargeDisplay *display, uint64_t elapsed, int percent, bool charging)
{
    assert(display == &panel && panel.open && !test.dark);
    if (test.failures) {
        test.failures--;
        return -1;
    }
    if (test.frames++ == 0) {
        assert(elapsed == 0);
        test.firstPercent = percent;
        test.firstMs = test.now;
    }
    test.moving = charging;
    return 0;
}

int SetDisplayBrightness(unsigned level)
{
    if (level == 0) {
        test.offMs = test.now;
        test.dark++;
    } else {
        assert(level == CHARGE_DEFAULT_BRIGHTNESS && test.frames);
        test.lit++;
    }
    return 0;
}

int DisableChargePlane(ChargeDisplay *display)
{
    assert(display == &panel && panel.open && !test.handoffs);
    assert(test.now >= test.press + 1500 && test.now < test.release);
    test.handoffs++;
    if (test.failHandoff) {
        errno = ETIMEDOUT;
        return -1;
    }
    return 0;
}

void CloseDisplay(ChargeDisplay *display)
{
    assert(display == &panel && panel.open);
    panel.open = false;
}

static void Expect(enum ChargeAction action, uint64_t earliest, uint64_t latest)
{
    assert(RunChargeSession() == action);
    assert(!panel.open && test.now >= earliest && test.now <= latest);
    assert(test.handoffs == (action == START_SYSTEM && test.frames != 0));
    if (action == POWER_OFF)
        assert(test.dark == 1 && test.readyChecks && test.now >= test.readyAt);
}

int main(void)
{
    Reset();
    Expect(POWER_OFF, 10000, 10300);
    assert(test.firstMs == 0 && test.frames > 290 && test.moving);
    assert(test.offMs >= 10000 && test.offMs < 10034);

    Reset();
    test.release = 2000; // already pressed before the first evdev sample
    Expect(START_SYSTEM, 1500, 1533);
    assert(!test.dark && !test.lit);

    Reset();
    test.failHandoff = true;
    test.release = 2000;
    Expect(START_SYSTEM, 1500, 1533);

    Reset();
    test.press = 9700;
    test.release = 12000;
    Expect(START_SYSTEM, 11200, 11266);
    assert(!test.dark);

    Reset();
    test.press = 3000;
    test.release = 3300;
    Expect(POWER_OFF, 13300, 13600);

    Reset();
    test.loss = 500;
    test.reconnect = 2500; // one incorrect BMC sample
    Expect(POWER_OFF, 10000, 10300);

    Reset();
    test.loss = 500;
    test.reconnect = 20000;
    Expect(POWER_OFF, 3000, 3350);
    assert(!test.moving);

    Reset();
    test.state = SUPPLY_FULL;
    Expect(POWER_OFF, 10000, 10300);
    assert(test.frames == 1 && !test.moving);

    Reset();
    test.state = SUPPLY_IDLE;
    test.failures = 2;
    test.panelAt = 500;
    Expect(POWER_OFF, 11000, 11600);
    assert(test.opens == 3 && test.frames == 1);

    Reset();
    test.batteryAt = 1800;
    Expect(POWER_OFF, 11800, 12200);
    assert(test.firstMs >= test.batteryAt && test.firstPercent == 68);

    Reset();
    test.batteryAt = 20000;
    test.readyAt = 13000;
    Expect(POWER_OFF, 13000, 13300);
    assert(test.firstPercent == -1 && test.frames == 1);

    Reset();
    test.panelAt = test.keyAt = 20000;
    Expect(POWER_OFF, 4000, 4300);
    assert(!test.frames);

    Reset();
    test.panelAt = test.readyAt = 20000;
    test.keyAt = 4800;
    test.release = 8000;
    Expect(START_SYSTEM, 6300, 6900);
    assert(test.dark && !test.lit && !test.frames);

    Reset();
    test.readyAt = 20000;
    test.press = 11000;
    test.release = 14000;
    Expect(START_SYSTEM, 12500, 12600);
    assert(test.dark && test.lit && test.frames);

    Reset();
    test.batteryAt = 20000;
    test.release = 2000;
    Expect(START_SYSTEM, 1500, 1533);
    assert(test.firstPercent == -1 && test.frames == 1);
    puts("session OK");
    return 0;
}
