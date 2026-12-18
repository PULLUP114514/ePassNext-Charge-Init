#ifndef CHARGE_INIT_DISPLAY_H
#define CHARGE_INIT_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#define CHARGE_DEFAULT_BRIGHTNESS 5

typedef struct ChargeDisplay ChargeDisplay;

ChargeDisplay *OpenDisplay(void);
/* On failure close and reopen the display before rendering another frame. */
int PresentChargeFrame(ChargeDisplay *display, uint64_t elapsed_ms, int percent, bool charging);
/* Stop VI0 and wait one vblank while the CRTC and DSI panel stay active. */
int DisableChargePlane(ChargeDisplay *display);
int SetDisplayBrightness(unsigned level);
void CloseDisplay(ChargeDisplay *display);

#endif
