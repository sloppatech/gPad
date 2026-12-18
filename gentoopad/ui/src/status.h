#ifndef UI_STATUS_H
#define UI_STATUS_H

#include "draw.h"

/* Fill s from the system.  full: also the slow parts (the Wi-Fi link's
 * name and signal, which fork `iw`); otherwise they keep their last value. */
void ui_status_read(struct ui_status *s, int full);

#endif
