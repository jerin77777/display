#include "touch_input.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BITS_PER_LONG (sizeof(unsigned long) * 8)
#define NBITS(x)      ((((x) - 1) / BITS_PER_LONG) + 1)
#define TEST_BIT(bit, arr) ((arr[(bit) / BITS_PER_LONG] >> ((bit) % BITS_PER_LONG)) & 1UL)

static int probe_touch_device(int fd, int *is_mt,
                              int32_t *min_x, int32_t *max_x,
                              int32_t *min_y, int32_t *max_y)
{
    unsigned long ev_bits[NBITS(EV_MAX + 1)];
    unsigned long abs_bits[NBITS(ABS_MAX + 1)];
    unsigned long key_bits[NBITS(KEY_MAX + 1)];

    memset(ev_bits, 0, sizeof(ev_bits));
    memset(abs_bits, 0, sizeof(abs_bits));
    memset(key_bits, 0, sizeof(key_bits));

    if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0) {
        return 0;
    }
    if (!TEST_BIT(EV_ABS, ev_bits)) {
        return 0;
    }
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) < 0) {
        return 0;
    }

    int has_mt = TEST_BIT(ABS_MT_POSITION_X, abs_bits) &&
                 TEST_BIT(ABS_MT_POSITION_Y, abs_bits);
    int has_st = TEST_BIT(ABS_X, abs_bits) &&
                 TEST_BIT(ABS_Y, abs_bits);

    if (!has_mt && !has_st) {
        return 0;
    }

    if (!has_mt) {
        /* Require BTN_TOUCH for single-touch to avoid picking joysticks/accelerometers */
        if (!TEST_BIT(EV_KEY, ev_bits) ||
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0 ||
            !TEST_BIT(BTN_TOUCH, key_bits)) {
            return 0;
        }
    }

    struct input_absinfo ax, ay;
    unsigned int code_x = has_mt ? ABS_MT_POSITION_X : ABS_X;
    unsigned int code_y = has_mt ? ABS_MT_POSITION_Y : ABS_Y;
    if (ioctl(fd, EVIOCGABS(code_x), &ax) < 0 ||
        ioctl(fd, EVIOCGABS(code_y), &ay) < 0) {
        return 0;
    }
    if (ax.maximum <= ax.minimum || ay.maximum <= ay.minimum) {
        return 0;
    }

    *is_mt = has_mt;
    *min_x = ax.minimum;
    *max_x = ax.maximum;
    *min_y = ay.minimum;
    *max_y = ay.maximum;
    return 1;
}

static uint16_t normalize_coord(int32_t val, int32_t min_v, int32_t max_v)
{
    if (val <= min_v) return 0;
    if (val >= max_v) return 65535;
    int64_t span = (int64_t)max_v - (int64_t)min_v;
    return (uint16_t)(((int64_t)(val - min_v) * 65535) / span);
}

int touch_input_open(touch_input_t *t, const char *dev)
{
    memset(t, 0, sizeof(*t));
    t->fd = -1;

    if (dev && strcmp(dev, "none") == 0) {
        return -1;
    }

    char path_buf[64];
    if (!dev || strcmp(dev, "auto") == 0) {
        for (int i = 0; i < 32; i++) {
            snprintf(path_buf, sizeof(path_buf), "/dev/input/event%d", i);
            int fd = open(path_buf, O_RDONLY | O_NONBLOCK);
            if (fd < 0) {
                continue;
            }
            if (probe_touch_device(fd, &t->is_mt, &t->min_x, &t->max_x,
                                   &t->min_y, &t->max_y)) {
                t->fd = fd;
                dev   = path_buf;
                break;
            }
            close(fd);
        }
        if (t->fd < 0) {
            fprintf(stderr, "touch: no USB/evdev touchscreen found (continuing without touch)\n");
            return -1;
        }
    } else {
        int fd = open(dev, O_RDONLY | O_NONBLOCK);
        if (fd < 0) {
            perror("touch: open");
            return -1;
        }
        if (!probe_touch_device(fd, &t->is_mt, &t->min_x, &t->max_x,
                                &t->min_y, &t->max_y)) {
            fprintf(stderr, "touch: %s is not a supported touchscreen device\n", dev);
            close(fd);
            return -1;
        }
        t->fd = fd;
    }

    char name[128] = "unknown";
    ioctl(t->fd, EVIOCGNAME(sizeof(name)), name);
    fprintf(stderr, "touch: opened %s (%s, %s, X:%d..%d Y:%d..%d)\n",
            dev, name, t->is_mt ? "MT" : "ST",
            t->min_x, t->max_x, t->min_y, t->max_y);
    return 0;
}

void touch_input_poll(touch_input_t *t, touch_event_cb cb, void *user)
{
    if (t->fd < 0) return;

    struct input_event ev;
    while (1) {
        ssize_t n = read(t->fd, &ev, sizeof(ev));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            break;
        }
        if ((size_t)n < sizeof(ev)) break;

        if (ev.type == EV_ABS) {
            if (ev.code == ABS_MT_SLOT) {
                t->cur_slot = ev.value;
            } else if (ev.code == ABS_MT_TRACKING_ID && t->cur_slot == 0) {
                t->down  = (ev.value >= 0) ? 1 : 0;
                t->dirty = 1;
            } else if (ev.code == ABS_MT_POSITION_X && t->cur_slot == 0) {
                t->cur_x = ev.value;
                t->dirty = 1;
            } else if (ev.code == ABS_MT_POSITION_Y && t->cur_slot == 0) {
                t->cur_y = ev.value;
                t->dirty = 1;
            } else if (!t->is_mt && ev.code == ABS_X) {
                t->cur_x = ev.value;
                t->dirty = 1;
            } else if (!t->is_mt && ev.code == ABS_Y) {
                t->cur_y = ev.value;
                t->dirty = 1;
            }
        } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
            t->down  = (ev.value != 0) ? 1 : 0;
            t->dirty = 1;
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            if (t->dirty && (t->down || t->was_down)) {
                whdmi_touch_evt_t out;
                out.slot = 0;
                if (t->down && !t->was_down) {
                    out.action = WHDMI_TOUCH_DOWN;
                } else if (!t->down && t->was_down) {
                    out.action = WHDMI_TOUCH_UP;
                } else {
                    out.action = WHDMI_TOUCH_MOVE;
                }
                out.x = normalize_coord(t->cur_x, t->min_x, t->max_x);
                out.y = normalize_coord(t->cur_y, t->min_y, t->max_y);
                cb(&out, user);
                t->was_down = t->down;
            }
            t->dirty = 0;
        }
    }
}

void touch_input_close(touch_input_t *t)
{
    if (t->fd >= 0) {
        close(t->fd);
        t->fd = -1;
    }
}
