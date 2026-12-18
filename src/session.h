#ifndef CHARGE_INIT_SESSION_H
#define CHARGE_INIT_SESSION_H

#include <stdint.h>

enum ChargeAction { START_SYSTEM, POWER_OFF };

uint64_t NowMs(void);
void WaitUntil(uint64_t deadline);
enum ChargeAction RunChargeSession(void);

#endif
