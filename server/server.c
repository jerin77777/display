#include "../common/protocol.h"
#include "../common/yuv_convert.h"
#include "hid_touch.h"
#include "v4l2_capture.h"

#include <arpa/inet.h>
#include <errno.h>
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static int open_udp_socket(const char *ip, uint16_t port,
                           struct sockaddr_in *client_addr, int *has_client)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    int sndbuf = 2 * 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    int tos = IPTOS_LOWDELAY;
    setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family      = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_addr.sin_port        = htons(port);
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }

    memset(client_addr, 0, sizeof(*client_addr));
    if (ip) {
        client_addr->sin_family = AF_INET;
        client_addr->sin_port   = htons(port);
        if (inet_pton(AF_INET, ip, &client_addr->sin_addr) != 1) {
            fprintf(stderr, "Invalid client IP: %s\n", ip);
            close(fd);
            return -1;
        }
        *has_client = 1;
    } else {
        *has_client = 0;
    }

    return fd;
}

static void poll_client_packets(int sock, int fixed_client,
                                struct sockaddr_in *client_addr,
                                int *has_client, uint64_t *last_hello_ms,
                                int *force_idr, hid_touch_t *hid)
{
    uint8_t buf[sizeof(whdmi_pkt_hdr_t) + sizeof(whdmi_touch_evt_t)];
    struct sockaddr_in src;
    socklen_t srclen = sizeof(src);

    while (1) {
        ssize_t n = recvfrom(sock, buf, sizeof(buf), MSG_DONTWAIT,
                             (struct sockaddr *)&src, &srclen);
        if (n < 0) {
            break;
        }
        if ((size_t)n < sizeof(whdmi_pkt_hdr_t)) {
            srclen = sizeof(src);
            continue;
        }

        uint32_t fid;
        uint16_t cidx, total, plen, flags;
        if (whdmi_hdr_unpack((const whdmi_pkt_hdr_t *)buf,
                             &fid, &cidx, &total, &plen, &flags) == 0) {
            if (!fixed_client && (flags & WHDMI_FLAG_HELLO)) {
                int changed = (!*has_client ||
                               src.sin_addr.s_addr != client_addr->sin_addr.s_addr ||
                               src.sin_port != client_addr->sin_port);
                *client_addr   = src;
                *has_client    = 1;
                *last_hello_ms = now_ms();
                if (changed) {
                    char ipbuf[INET_ADDRSTRLEN];
                    inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
                    fprintf(stderr, "server: client registered %s:%u\n",
                            ipbuf, ntohs(src.sin_port));
                    *force_idr = 1;
                }
            } else if ((flags & WHDMI_FLAG_TOUCH) &&
                       (size_t)n >= sizeof(whdmi_pkt_hdr_t) + sizeof(whdmi_touch_evt_t) &&
                       plen == sizeof(whdmi_touch_evt_t)) {
                whdmi_touch_evt_t evt;
                memcpy(&evt, buf + sizeof(whdmi_pkt_hdr_t), sizeof(evt));
                evt.x = ntohs(evt.x);
                evt.y = ntohs(evt.y);
                hid_touch_send(hid, &evt);
            }
        }
        srclen = sizeof(src);
    }
}

static AVCodecContext *open_h264_encoder(const char *mode, int width, int height,
                                         int fps, int bitrate_kbps)
{
    const char *candidates[2] = { NULL, NULL };
    if (strcmp(mode, "v4l2") == 0) {
        candidates[0] = "h264_v4l2m2m";
    } else if (strcmp(mode, "x264") == 0) {
        candidates[0] = "libx264";
    } else {
        candidates[0] = "h264_v4l2m2m";
        candidates[1] = "libx264";
    }

    for (int i = 0; i < 2 && candidates[i]; i++) {
        const AVCodec *codec = avcodec_find_encoder_by_name(candidates[i]);
        if (!codec) {
            continue;
        }

        AVCodecContext *ctx = avcodec_alloc_context3(codec);
        if (!ctx) {
            continue;
        }

        int is_v4l2 = (strcmp(candidates[i], "h264_v4l2m2m") == 0);
        ctx->width        = width;
        ctx->height       = height;
        ctx->time_base    = (AVRational){ 1, fps };
        ctx->framerate    = (AVRational){ fps, 1 };
        ctx->bit_rate     = (int64_t)bitrate_kbps * 1000;
        ctx->gop_size     = fps; /* Keyframe every 1s for fast Wi-Fi recovery */
        ctx->max_b_frames = 0;   /* Zero B-frames = minimal latency */
        ctx->pix_fmt      = is_v4l2 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
        ctx->flags       |= AV_CODEC_FLAG_LOW_DELAY;

        if (!is_v4l2) {
            ctx->thread_count = 4;
            av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
            av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
            av_opt_set(ctx->priv_data, "x264-params", "repeat-headers=1", 0);
        }

        if (avcodec_open2(ctx, codec, NULL) == 0) {
            fprintf(stderr, "encoder: using %s (%s, %dx%d @ %dfps, %d kbps)\n",
                    candidates[i], is_v4l2 ? "NV12" : "I420",
                    width, height, fps, bitrate_kbps);
            return ctx;
        }

        fprintf(stderr, "encoder: %s failed to open, trying fallback...\n",
                candidates[i]);
        avcodec_free_context(&ctx);
    }

    fprintf(stderr, "encoder: no working H.264 encoder found\n");
    return NULL;
}

static int send_frame_udp(int sock, const struct sockaddr_in *dst,
                          uint32_t frame_id, const uint8_t *data,
                          size_t len, int is_key)
{
    if (len == 0) return 0;

    uint16_t total_chunks = (uint16_t)((len + WHDMI_MAX_PAYLOAD - 1) / WHDMI_MAX_PAYLOAD);
    if (total_chunks > WHDMI_MAX_CHUNKS) {
        fprintf(stderr, "server: frame %u too large (%zu bytes, %u chunks), dropping\n",
                frame_id, len, total_chunks);
        return -1;
    }

    uint8_t pkt[sizeof(whdmi_pkt_hdr_t) + WHDMI_MAX_PAYLOAD];
    uint16_t flags = is_key ? WHDMI_FLAG_KEY : 0;
    size_t offset = 0;

    for (uint16_t idx = 0; idx < total_chunks; idx++) {
        size_t chunk_len = len - offset;
        if (chunk_len > WHDMI_MAX_PAYLOAD) {
            chunk_len = WHDMI_MAX_PAYLOAD;
        }

        whdmi_hdr_pack((whdmi_pkt_hdr_t *)pkt, frame_id, idx,
                       total_chunks, (uint16_t)chunk_len, flags);
        memcpy(pkt + sizeof(whdmi_pkt_hdr_t), data + offset, chunk_len);

        ssize_t sent = sendto(sock, pkt, sizeof(whdmi_pkt_hdr_t) + chunk_len, 0,
                              (const struct sockaddr *)dst, sizeof(*dst));
        if (sent < 0 && errno != EAGAIN && errno != ENOBUFS) {
            perror("sendto");
            return -1;
        }
        offset += chunk_len;
    }
    return 0;
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  -c <ip>       Client IP address (optional; auto-discovers if omitted)\n"
            "  -p <port>     UDP port (default: %d)\n"
            "  -d <dev>      V4L2 device (default: auto)\n"
            "  -W <width>    Capture width (default: 1280)\n"
            "  -H <height>   Capture height (default: 720)\n"
            "  -f <fps>      Target FPS (default: 30)\n"
            "  -b <kbps>     H.264 bitrate in kbps (default: 4000)\n"
            "  -e <enc>      Encoder: auto | v4l2 | x264 (default: auto)\n"
            "  -t <hidg>     USB HID gadget device for touch (default: /dev/hidg0, or 'none')\n",
            prog, WHDMI_DEFAULT_PORT);
}

int main(int argc, char **argv)
{
    const char *client_ip = NULL;
    const char *dev       = "auto";
    const char *enc_mode  = "auto";
    const char *hid_dev   = "/dev/hidg0";
    uint16_t port         = WHDMI_DEFAULT_PORT;
    int width             = 1280;
    int height            = 720;
    int fps               = 30;
    int bitrate_kbps      = 4000;

    int opt;
    while ((opt = getopt(argc, argv, "c:p:d:W:H:f:b:e:t:h")) != -1) {
        switch (opt) {
        case 'c': client_ip    = optarg; break;
        case 'p': port         = (uint16_t)atoi(optarg); break;
        case 'd': dev          = optarg; break;
        case 'W': width        = atoi(optarg); break;
        case 'H': height       = atoi(optarg); break;
        case 'f': fps          = atoi(optarg); break;
        case 'b': bitrate_kbps = atoi(optarg); break;
        case 'e': enc_mode     = optarg; break;
        case 't': hid_dev      = optarg; break;
        default:
            print_usage(argv[0]);
            return 1;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    v4l2_cap_t cap;
    if (v4l2_cap_open(&cap, dev, width, height, fps) < 0) {
        return 1;
    }

    struct sockaddr_in client_addr;
    int has_client = 0;
    int sock = open_udp_socket(client_ip, port, &client_addr, &has_client);
    if (sock < 0) {
        v4l2_cap_close(&cap);
        return 1;
    }

    AVCodecContext *enc = open_h264_encoder(enc_mode, cap.width, cap.height,
                                            cap.fps, bitrate_kbps);
    if (!enc) {
        close(sock);
        v4l2_cap_close(&cap);
        return 1;
    }

    AVFrame *frame = av_frame_alloc();
    AVPacket *pkt  = av_packet_alloc();
    if (!frame || !pkt) {
        fprintf(stderr, "av_frame_alloc/av_packet_alloc failed\n");
        hid_touch_close(&hid);
    av_frame_free(&frame);
        av_packet_free(&pkt);
        avcodec_free_context(&enc);
        close(sock);
        v4l2_cap_close(&cap);
        return 1;
    }

    frame->format = enc->pix_fmt;
    frame->width  = enc->width;
    frame->height = enc->height;
    if (av_frame_get_buffer(frame, 32) < 0) {
        fprintf(stderr, "av_frame_get_buffer failed\n");
        hid_touch_close(&hid);
    av_frame_free(&frame);
        av_packet_free(&pkt);
        avcodec_free_context(&enc);
        close(sock);
        v4l2_cap_close(&cap);
        return 1;
    }

    hid_touch_t hid;
    hid_touch_open(&hid, hid_dev);

    uint32_t frame_id      = 0;
    int64_t pts            = 0;
    uint64_t stat_t0       = now_ms();
    uint64_t last_hello_ms = stat_t0;
    uint64_t stat_frames   = 0;
    uint64_t stat_bytes    = 0;
    int force_idr          = 0;

    if (client_ip) {
        fprintf(stderr, "server: streaming %s -> %s:%u\n", dev, client_ip, port);
    } else {
        fprintf(stderr, "server: waiting for client discovery on UDP port %u...\n", port);
    }

    while (g_running) {
        poll_client_packets(sock, client_ip != NULL, &client_addr,
                            &has_client, &last_hello_ms, &force_idr, &hid);
        if (!client_ip && has_client && (now_ms() - last_hello_ms > 10000)) {
            fprintf(stderr, "server: client timed out, waiting for client...\n");
            has_client = 0;
        }

        const uint8_t *yuyv = NULL;
        size_t yuyv_len     = 0;
        uint32_t buf_idx    = 0;

        int r = v4l2_cap_dequeue(&cap, &yuyv, &yuyv_len, &buf_idx, 200);
        if (r < 0) break;
        if (r == 0) continue;

        if (!has_client) {
            v4l2_cap_requeue(&cap, buf_idx);
            continue;
        }

        if (av_frame_make_writable(frame) < 0) {
            v4l2_cap_requeue(&cap, buf_idx);
            break;
        }

        if (enc->pix_fmt == AV_PIX_FMT_NV12) {
            yuyv_to_nv12(yuyv, cap.stride,
                         frame->data[0], frame->linesize[0],
                         frame->data[1], frame->linesize[1],
                         cap.width, cap.height);
        } else {
            yuyv_to_i420(yuyv, cap.stride,
                         frame->data[0], frame->linesize[0],
                         frame->data[1], frame->linesize[1],
                         frame->data[2], frame->linesize[2],
                         cap.width, cap.height);
        }

        /* Release V4L2 buffer immediately after color conversion */
        v4l2_cap_requeue(&cap, buf_idx);

        frame->pts = pts++;
        frame->pict_type = force_idr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        force_idr = 0;
        if (avcodec_send_frame(enc, frame) < 0) {
            continue;
        }

        while (avcodec_receive_packet(enc, pkt) == 0) {
            int is_key = (pkt->flags & AV_PKT_FLAG_KEY) ? 1 : 0;
            send_frame_udp(sock, &client_addr, frame_id++,
                           pkt->data, (size_t)pkt->size, is_key);
            stat_frames++;
            stat_bytes += (uint64_t)pkt->size;
            av_packet_unref(pkt);
        }

        uint64_t t1 = now_ms();
        if (t1 - stat_t0 >= 2000) {
            double dt = (double)(t1 - stat_t0) / 1000.0;
            fprintf(stderr, "server: %.1f fps, %.2f Mbps\n",
                    (double)stat_frames / dt,
                    ((double)stat_bytes * 8.0) / (dt * 1e6));
            stat_t0     = t1;
            stat_frames = 0;
            stat_bytes  = 0;
        }
    }

    hid_touch_close(&hid);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&enc);
    close(sock);
    v4l2_cap_close(&cap);
    return 0;
}
