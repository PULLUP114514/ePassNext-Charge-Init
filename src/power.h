#ifndef CHARGE_INIT_POWER_H
#define CHARGE_INIT_POWER_H

#include <stdbool.h>

enum SupplyState {
    SUPPLY_UNKNOWN, SUPPLY_CHARGING, SUPPLY_FULL, SUPPLY_IDLE, SUPPLY_DISCHARGING
};

struct Battery {
    int percent;
    enum SupplyState state;
};

struct Battery ReadBattery(void);
bool ConfirmBootReady(void);
int OpenPowerKey(void);
int PowerKeyDown(int fd);

#endif
