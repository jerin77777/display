#ifndef WHDMI_HID_TOUCH_H
#define WHDMI_HID_TOUCH_H

#include "../common/protocol.h"

typedef struct {
    int fd;
} hid_touch_t;

/**
 * Open USB HID gadget device (default /dev/hidg0).
 * If dev is "none", returns -1 quietly.
 * Non-fatal: server can continue streaming video without touch if unavailable.
 */
int hid_touch_open(hid_touch_t *h, const char *dev);

/**
 * Send a 5-byte USB HID touchscreen report (tip switch + 15-bit X/Y) to the host PC.
 */
void hid_touch_send(hid_touch_t *h, const whdmi_touch_evt_t *evt);

void hid_touch_close(hid_touch_t *h);

#endif /* WHDMI_HID_TOUCH_H */
