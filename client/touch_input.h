#ifndef WHDMI_TOUCH_INPUT_H
#define WHDMI_TOUCH_INPUT_H

#include "../common/protocol.h"
#include <stdint.h>

typedef struct {
    int     fd;
    int     is_mt;
    int32_t min_x;
    int32_t max_x;
    int32_t min_y;
    int32_t max_y;

    int32_t cur_slot;
    int32_t cur_x;
    int32_t cur_y;
    int     down;
    int     was_down;
    int     dirty;
} touch_input_t;

/**
 * Open a USB touchscreen evdev device.
 * If dev is NULL or "auto", scans /dev/input/event0..31.
 * If dev is "none", returns -1 without printing an error.
 * Returns 0 on success (t->fd >= 0), -1 if unavailable.
 */
int touch_input_open(touch_input_t *t, const char *dev);

/**
 * Drain pending input events and invoke cb(evt, user) on SYN_REPORT.
 */
typedef void (*touch_event_cb)(const whdmi_touch_evt_t *evt, void *user);
void touch_input_poll(touch_input_t *t, touch_event_cb cb, void *user);

void touch_input_close(touch_input_t *t);

#endif /* WHDMI_TOUCH_INPUT_H */
