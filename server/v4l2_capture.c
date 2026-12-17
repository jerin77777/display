#include "v4l2_capture.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

static uint32_t get_device_caps(const struct v4l2_capability *vcap)
{
    return (vcap->capabilities & V4L2_CAP_DEVICE_CAPS)
               ? vcap->device_caps
               : vcap->capabilities;
}

static int supports_yuyv_capture(int fd)
{
    struct v4l2_capability vcap;
    if (xioctl(fd, VIDIOC_QUERYCAP, &vcap) < 0) {
        return 0;
    }
    uint32_t caps = get_device_caps(&vcap);
    if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING)) {
        return 0;
    }

    struct v4l2_fmtdesc fmtdesc;
    memset(&fmtdesc, 0, sizeof(fmtdesc));
    fmtdesc.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    while (xioctl(fd, VIDIOC_ENUM_FMT, &fmtdesc) == 0) {
        if (fmtdesc.pixelformat == V4L2_PIX_FMT_YUYV) {
            return 1;
        }
        fmtdesc.index++;
    }
    return 0;
}

static int find_capture_device(char *out_dev, size_t out_size)
{
    for (int i = 0; i < 64; i++) {
        snprintf(out_dev, out_size, "/dev/video%d", i);
        int fd = open(out_dev, O_RDWR | O_NONBLOCK);
        if (fd < 0) {
            continue;
        }
        int ok = supports_yuyv_capture(fd);
        close(fd);
        if (ok) {
            return 0;
        }
    }
    return -1;
}

int v4l2_cap_open(v4l2_cap_t *cap, const char *dev, int width, int height, int fps)
{
    memset(cap, 0, sizeof(*cap));

    char detected_dev[32];
    if (!dev || strcmp(dev, "auto") == 0) {
        if (find_capture_device(detected_dev, sizeof(detected_dev)) < 0) {
            fprintf(stderr, "v4l2: no YUYV capture device found in /dev/video0..63\n");
            return -1;
        }
        dev = detected_dev;
    }

    cap->fd = open(dev, O_RDWR | O_NONBLOCK);
    if (cap->fd < 0) {
        perror("v4l2: open");
        return -1;
    }

    struct v4l2_capability vcap;
    if (xioctl(cap->fd, VIDIOC_QUERYCAP, &vcap) < 0) {
        perror("v4l2: VIDIOC_QUERYCAP");
        goto err;
    }
    uint32_t caps = get_device_caps(&vcap);
    if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING)) {
        fprintf(stderr, "v4l2: device %s lacks capture/streaming support\n", dev);
        goto err;
    }

    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type                = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width       = (uint32_t)width;
    fmt.fmt.pix.height      = (uint32_t)height;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    fmt.fmt.pix.field       = V4L2_FIELD_NONE;

    if (xioctl(cap->fd, VIDIOC_S_FMT, &fmt) < 0) {
        perror("v4l2: VIDIOC_S_FMT (YUYV)");
        goto err;
    }
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV) {
        fprintf(stderr, "v4l2: device did not accept YUYV pixel format\n");
        goto err;
    }

    cap->width  = (int)fmt.fmt.pix.width;
    cap->height = (int)fmt.fmt.pix.height;
    cap->stride = (int)fmt.fmt.pix.bytesperline;
    if (cap->stride < cap->width * 2) {
        cap->stride = cap->width * 2;
    }

    /* Request target FPS (best-effort; some HDMI capture cards ignore S_PARM) */
    struct v4l2_streamparm parm;
    memset(&parm, 0, sizeof(parm));
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(cap->fd, VIDIOC_G_PARM, &parm) == 0 &&
        (parm.parm.capture.capability & V4L2_CAP_TIMEPERFRAME)) {
        parm.parm.capture.timeperframe.numerator   = 1;
        parm.parm.capture.timeperframe.denominator = (uint32_t)fps;
        xioctl(cap->fd, VIDIOC_S_PARM, &parm);
        if (parm.parm.capture.timeperframe.numerator > 0) {
            cap->fps = (int)(parm.parm.capture.timeperframe.denominator /
                             parm.parm.capture.timeperframe.numerator);
        }
    }
    if (cap->fps <= 0) {
        cap->fps = fps;
    }

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count  = 3; /* Triple buffering: low latency without frame drops */
    req.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(cap->fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        perror("v4l2: VIDIOC_REQBUFS");
        goto err;
    }

    cap->num_bufs = req.count;
    cap->bufs     = calloc(req.count, sizeof(v4l2_buf_t));
    if (!cap->bufs) {
        goto err;
    }

    for (unsigned i = 0; i < cap->num_bufs; i++) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        if (xioctl(cap->fd, VIDIOC_QUERYBUF, &buf) < 0) {
            perror("v4l2: VIDIOC_QUERYBUF");
            goto err;
        }
        cap->bufs[i].length = buf.length;
        cap->bufs[i].start  = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                                   MAP_SHARED, cap->fd, buf.m.offset);
        if (cap->bufs[i].start == MAP_FAILED) {
            cap->bufs[i].start = NULL;
            perror("v4l2: mmap");
            goto err;
        }
        if (xioctl(cap->fd, VIDIOC_QBUF, &buf) < 0) {
            perror("v4l2: VIDIOC_QBUF");
            goto err;
        }
    }

    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(cap->fd, VIDIOC_STREAMON, &type) < 0) {
        perror("v4l2: VIDIOC_STREAMON");
        goto err;
    }

    fprintf(stderr, "v4l2: opened %s (%dx%d @ %dfps, stride=%d, bufs=%u)\n",
            dev, cap->width, cap->height, cap->fps, cap->stride, cap->num_bufs);
    return 0;

err:
    v4l2_cap_close(cap);
    return -1;
}

int v4l2_cap_dequeue(v4l2_cap_t *cap, const uint8_t **data, size_t *len,
                     uint32_t *buf_idx, int timeout_ms)
{
    struct pollfd pfd = { .fd = cap->fd, .events = POLLIN };
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr < 0) {
        if (errno == EINTR) return 0;
        perror("v4l2: poll");
        return -1;
    }
    if (pr == 0) {
        return 0;
    }

    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (xioctl(cap->fd, VIDIOC_DQBUF, &buf) < 0) {
        if (errno == EAGAIN) return 0;
        perror("v4l2: VIDIOC_DQBUF");
        return -1;
    }

    *data    = (const uint8_t *)cap->bufs[buf.index].start;
    *len     = buf.bytesused;
    *buf_idx = buf.index;
    return 1;
}

int v4l2_cap_requeue(v4l2_cap_t *cap, uint32_t buf_idx)
{
    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index  = buf_idx;
    if (xioctl(cap->fd, VIDIOC_QBUF, &buf) < 0) {
        perror("v4l2: VIDIOC_QBUF");
        return -1;
    }
    return 0;
}

void v4l2_cap_close(v4l2_cap_t *cap)
{
    if (cap->fd >= 0) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(cap->fd, VIDIOC_STREAMOFF, &type);
    }
    if (cap->bufs) {
        for (unsigned i = 0; i < cap->num_bufs; i++) {
            if (cap->bufs[i].start) {
                munmap(cap->bufs[i].start, cap->bufs[i].length);
            }
        }
        free(cap->bufs);
        cap->bufs = NULL;
    }
    if (cap->fd >= 0) {
        close(cap->fd);
        cap->fd = -1;
    }
}
