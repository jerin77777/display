#ifndef WHDMI_V4L2_CAPTURE_H
#define WHDMI_V4L2_CAPTURE_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    void  *start;
    size_t length;
} v4l2_buf_t;

typedef struct {
    int        fd;
    uint32_t   pixfmt;
    int        is_mjpeg;
    int        width;
    int        height;
    int        stride;
    int        fps;
    unsigned   num_bufs;
    v4l2_buf_t *bufs;
} v4l2_cap_t;

/**
 * Open V4L2 capture device, configure YUYV (with MJPG fallback if YUYV is unavailable
 * or capped below target fps), and start MMAP streaming.
 * If dev is NULL or "auto", probes /dev/video0..63 for the first capture device.
 * Returns 0 on success, -1 on error.
 */
int v4l2_cap_open(v4l2_cap_t *cap, const char *dev, int width, int height, int fps);

/**
 * Dequeue the latest filled frame (waits up to timeout_ms, draining older ready buffers).
 * Returns 1 if frame ready, 0 on timeout, -1 on error.
 */
int v4l2_cap_dequeue(v4l2_cap_t *cap, const uint8_t **data, size_t *len,
                     uint32_t *buf_idx, int timeout_ms);

/**
 * Requeue buffer back to V4L2 driver.
 */
int v4l2_cap_requeue(v4l2_cap_t *cap, uint32_t buf_idx);

/**
 * Stop streaming and close device.
 */
void v4l2_cap_close(v4l2_cap_t *cap);

#endif /* WHDMI_V4L2_CAPTURE_H */
