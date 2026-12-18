#include "hid_touch.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int hid_touch_open(hid_touch_t *h, const char *dev)
{
    memset(h, 0, sizeof(*h));
    h->fd = -1;

    if (dev && strcmp(dev, "none") == 0) {
        return -1;
    }

    const char *path = (dev && strcmp(dev, "auto") != 0) ? dev : "/dev/hidg0";
    int fd = open(path, O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "hid_touch: %s unavailable (%s); touch injection disabled\n",
                path, strerror(errno));
        return -1;
    }

    h->fd = fd;
    fprintf(stderr, "hid_touch: opened %s for USB HID touch injection\n", path);
    return 0;
}

void hid_touch_send(hid_touch_t *h, const whdmi_touch_evt_t *evt)
{
    if (h->fd < 0) return;

    uint16_t x = (uint16_t)(evt->x >> 1); /* Map 0..65535 -> 0..32767 */
    uint16_t y = (uint16_t)(evt->y >> 1);
    uint8_t tip = (evt->action != WHDMI_TOUCH_UP) ? 1u : 0u;

    uint8_t report[5];
    report[0] = tip;
    report[1] = (uint8_t)(x & 0xFFu);
    report[2] = (uint8_t)((x >> 8) & 0xFFu);
    report[3] = (uint8_t)(y & 0xFFu);
    report[4] = (uint8_t)((y >> 8) & 0xFFu);

    ssize_t n = write(h->fd, report, sizeof(report));
    (void)n;
}

void hid_touch_close(hid_touch_t *h)
{
    if (h->fd >= 0) {
        close(h->fd);
        h->fd = -1;
    }
}
