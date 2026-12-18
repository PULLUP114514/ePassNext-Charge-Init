#include "session.h"
#include "display.h"
#include "power.h"

#include <stdio.h>
#include <unistd.h>

enum {
    HOLD_MS = 1500, VISIBLE_MS = 10000, DISPLAY_WAIT_MS = 4000,
    SAMPLE_MS = 250, KEY_RETRY_MS = 500, DISPLAY_RETRY_MS = 200, BATTERY_WAIT_MS = 2250,
    // epass_bmc caches a sample for two seconds. Do not count repeated reads
    // of a single discharging sample as unplug confirmation.
    UNPLUG_MS = 2500, FRAME_MS = 33
};

enum ChargeAction RunChargeSession(void)
{
    const uint64_t start = NowMs();
    uint64_t deadline = start + DISPLAY_WAIT_MS;
    uint64_t nextKey = 0, nextDisplay = 0, nextSample = 0, firstFrame = 0;
    uint64_t keySince = 0, unplugSince = 0;
    bool visible = false, held = false, unplugged = false;
    bool stop = false, drawn = false, wasCharging = false;
    int lastPercent = -1;
    struct Battery battery = { .percent = -1, .state = SUPPLY_UNKNOWN };
    ChargeDisplay *display = NULL;
    int key = -1;
    enum ChargeAction action;

    for (;;) {
        uint64_t now = NowMs();
        if (key < 0 && now >= nextKey) {
            key = OpenPowerKey();
            nextKey = now + KEY_RETRY_MS;
        }
        int down = key >= 0 ? PowerKeyDown(key) : -1;
        if (down < 0 && key >= 0) {
            close(key);
            key = -1;
        }
        if (down > 0) {
            if (!held)
                keySince = now;
            held = true;
            if (now - keySince >= HOLD_MS) {
                action = START_SYSTEM;
                break;
            }
        } else {
            if (held && down == 0 && visible)
                deadline = now + VISIBLE_MS;
            held = false;
        }

        bool sample = now >= nextSample;
        if (sample) {
            nextSample = now + SAMPLE_MS;
            battery = ReadBattery();
            if (battery.state == SUPPLY_DISCHARGING) {
                if (!unplugged)
                    unplugSince = now;
                unplugged = true;
            } else {
                unplugged = false;
            }
        }

        if (!stop && !held && (now >= deadline ||
            (unplugged && now - unplugSince >= UNPLUG_MS))) {
            stop = true;
            SetDisplayBrightness(0);
        }
        if (!stop && !display && now >= nextDisplay) {
            display = OpenDisplay();
            nextDisplay = now + DISPLAY_RETRY_MS;
        }
        // Allow one BMC sample before lighting the panel with an unknown reading.
        bool dataReady = (battery.state != SUPPLY_UNKNOWN && battery.percent >= 0) ||
                         now - start >= BATTERY_WAIT_MS || (held && now - keySince >= 1000);
        bool charging = battery.state == SUPPLY_CHARGING;
        if (!stop && display && (visible || dataReady) &&
            (!drawn || charging || wasCharging || battery.percent != lastPercent)) {
            if (!drawn || !wasCharging)
                firstFrame = now;
            if (PresentChargeFrame(display, now - firstFrame, battery.percent, charging) < 0) {
                CloseDisplay(display);
                display = NULL;
                drawn = false;
                nextDisplay = now + DISPLAY_RETRY_MS;
            } else {
                drawn = true;
                wasCharging = charging;
                lastPercent = battery.percent;
                if (!visible) {
                    visible = true;
                    firstFrame = NowMs();
                    deadline = firstFrame + VISIBLE_MS;
                    sample = true;
                }
            }
        }

        // Even headless shutdown needs READY: an unarmed C3 rejects POWEROFF.
        if ((visible || stop) && sample) {
            bool ready = ConfirmBootReady();
            if (stop && ready && !held) {
                action = POWER_OFF;
                break;
            }
        }
        // Keep PID 1 alive and the key responsive through missing / late devices.
        WaitUntil(now + FRAME_MS);
    }
    if (key >= 0)
        close(key);
    if (display) {
        if (action == START_SYSTEM && DisableChargePlane(display) < 0)
            perror("charge-init: VI0 handoff");
        CloseDisplay(display);
    }
    // With no confirmed scanout, let the normal UI light its own first frame.
    if (action == START_SYSTEM && visible && stop)
        SetDisplayBrightness(CHARGE_DEFAULT_BRIGHTNESS);
    return action;
}
