#include "../common/protocol.h"
#include "touch_input.h"

#include <SDL2/SDL.h>
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define REASM_SLOTS    4
#define MAX_FRAME_SIZE (WHDMI_MAX_CHUNKS * WHDMI_MAX_PAYLOAD)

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

typedef struct {
    int      active;
    uint32_t frame_id;
    uint16_t total_chunks;
    uint16_t recv_chunks;
    uint16_t flags;
    size_t   total_len;
    uint8_t  seen[WHDMI_MAX_CHUNKS / 8];
    uint8_t *buf;
} reasm_slot_t;

static int open_udp_receiver(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    int bcast = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));

    int rcvbuf = 4 * 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }

    return fd;
}

static AVCodecContext *open_h264_decoder(const char *mode)
{
    const char *candidates[2] = { NULL, NULL };
    if (strcmp(mode, "v4l2") == 0) {
        candidates[0] = "h264_v4l2m2m";
    } else if (strcmp(mode, "sw") == 0) {
        candidates[0] = "h264";
    } else {
        candidates[0] = "h264_v4l2m2m";
        candidates[1] = "h264";
    }

    for (int i = 0; i < 2 && candidates[i]; i++) {
        const AVCodec *codec = avcodec_find_decoder_by_name(candidates[i]);
        if (!codec) {
            continue;
        }

        AVCodecContext *ctx = avcodec_alloc_context3(codec);
        if (!ctx) {
            continue;
        }

        ctx->flags  |= AV_CODEC_FLAG_LOW_DELAY;
        ctx->flags2 |= AV_CODEC_FLAG2_FAST;

        if (strcmp(candidates[i], "h264") == 0) {
            /* Slice threading avoids multi-frame buffering latency */
            ctx->thread_type  = FF_THREAD_SLICE;
            ctx->thread_count = 4;
        }

        if (avcodec_open2(ctx, codec, NULL) == 0) {
            fprintf(stderr, "decoder: using %s\n", candidates[i]);
            return ctx;
        }

        fprintf(stderr, "decoder: %s failed to open, trying fallback...\n",
                candidates[i]);
        avcodec_free_context(&ctx);
    }

    fprintf(stderr, "decoder: no working H.264 decoder found\n");
    return NULL;
}

typedef struct {
    SDL_Window        *win;
    SDL_Renderer      *ren;
    SDL_Texture       *tex;
    struct SwsContext *sws;
    AVFrame           *sws_frame;
    int                tex_w;
    int                tex_h;
    Uint32             tex_fmt;
} sdl_display_t;

static int display_init(sdl_display_t *d, int fullscreen, int vsync)
{
    memset(d, 0, sizeof(*d));
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return -1;
    }

    Uint32 wflags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    if (fullscreen) {
        wflags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }

    d->win = SDL_CreateWindow("Wireless HDMI",
                              SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              1280, 720, wflags);
    if (!d->win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return -1;
    }

    Uint32 rflags = SDL_RENDERER_ACCELERATED | (vsync ? SDL_RENDERER_PRESENTVSYNC : 0);
    d->ren = SDL_CreateRenderer(d->win, -1, rflags);
    if (!d->ren) {
        d->ren = SDL_CreateRenderer(d->win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!d->ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return -1;
    }

    SDL_RendererInfo rinfo;
    if (SDL_GetRendererInfo(d->ren, &rinfo) == 0) {
        fprintf(stderr, "display: SDL renderer=%s (%s)\n",
                rinfo.name ? rinfo.name : "unknown",
                (rinfo.flags & SDL_RENDERER_ACCELERATED) ? "hw" : "sw");
    }

    SDL_ShowCursor(fullscreen ? SDL_DISABLE : SDL_ENABLE);
    return 0;
}

static void display_render_frame(sdl_display_t *d, const AVFrame *f)
{
    Uint32 target_fmt = (f->format == AV_PIX_FMT_NV12)
                        ? SDL_PIXELFORMAT_NV12
                        : SDL_PIXELFORMAT_IYUV;

    if (!d->tex || d->tex_w != f->width || d->tex_h != f->height || d->tex_fmt != target_fmt) {
        if (d->tex) SDL_DestroyTexture(d->tex);
        d->tex = SDL_CreateTexture(d->ren, target_fmt,
                                   SDL_TEXTUREACCESS_STREAMING,
                                   f->width, f->height);
        d->tex_w   = f->width;
        d->tex_h   = f->height;
        d->tex_fmt = target_fmt;

        if (!d->tex) {
            fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
            return;
        }
    }

    if (f->format == AV_PIX_FMT_NV12) {
        SDL_UpdateNVTexture(d->tex, NULL,
                            f->data[0], f->linesize[0],
                            f->data[1], f->linesize[1]);
    } else if (f->format == AV_PIX_FMT_YUV420P) {
        SDL_UpdateYUVTexture(d->tex, NULL,
                             f->data[0], f->linesize[0],
                             f->data[1], f->linesize[1],
                             f->data[2], f->linesize[2]);
    } else {
        if (!d->sws) {
            d->sws = sws_getContext(f->width, f->height, (enum AVPixelFormat)f->format,
                                    f->width, f->height, AV_PIX_FMT_YUV420P,
                                    SWS_BILINEAR, NULL, NULL, NULL);
            d->sws_frame = av_frame_alloc();
            d->sws_frame->format = AV_PIX_FMT_YUV420P;
            d->sws_frame->width  = f->width;
            d->sws_frame->height = f->height;
            av_frame_get_buffer(d->sws_frame, 32);
        }
        sws_scale(d->sws, (const uint8_t *const *)f->data, f->linesize,
                  0, f->height, d->sws_frame->data, d->sws_frame->linesize);
        SDL_UpdateYUVTexture(d->tex, NULL,
                             d->sws_frame->data[0], d->sws_frame->linesize[0],
                             d->sws_frame->data[1], d->sws_frame->linesize[1],
                             d->sws_frame->data[2], d->sws_frame->linesize[2]);
    }

    SDL_RenderClear(d->ren);
    SDL_RenderCopy(d->ren, d->tex, NULL, NULL);
    SDL_RenderPresent(d->ren);
}

static void display_close(sdl_display_t *d)
{
    if (d->sws) sws_freeContext(d->sws);
    if (d->sws_frame) av_frame_free(&d->sws_frame);
    if (d->tex) SDL_DestroyTexture(d->tex);
    if (d->ren) SDL_DestroyRenderer(d->ren);
    if (d->win) SDL_DestroyWindow(d->win);
    SDL_Quit();
}

static reasm_slot_t *find_or_alloc_slot(reasm_slot_t slots[REASM_SLOTS], uint32_t frame_id)
{
    int free_idx   = -1;
    int oldest_idx = 0;

    for (int i = 0; i < REASM_SLOTS; i++) {
        if (slots[i].active && slots[i].frame_id == frame_id) {
            return &slots[i];
        }
        if (!slots[i].active && free_idx < 0) {
            free_idx = i;
        }
        if (slots[i].active &&
            (int32_t)(slots[i].frame_id - slots[oldest_idx].frame_id) < 0) {
            oldest_idx = i;
        }
    }

    int idx = (free_idx >= 0) ? free_idx : oldest_idx;
    slots[idx].active       = 1;
    slots[idx].frame_id     = frame_id;
    slots[idx].total_chunks = 0;
    slots[idx].recv_chunks  = 0;
    slots[idx].flags        = 0;
    slots[idx].total_len    = 0;
    memset(slots[idx].seen, 0, sizeof(slots[idx].seen));
    return &slots[idx];
}

static void add_hello_target(uint32_t *targets, int *count, int max_targets, uint32_t addr)
{
    if (addr == 0 || *count >= max_targets) return;
    for (int i = 0; i < *count; i++) {
        if (targets[i] == addr) return;
    }
    targets[(*count)++] = addr;
}

static void collect_route_gateways(uint32_t *targets, int *count, int max_targets)
{
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return;

    char line[256];
    /* Skip header line */
    if (!fgets(line, sizeof(line), f)) {
        fclose(f);
        return;
    }

    while (fgets(line, sizeof(line), f)) {
        char iface[32];
        unsigned long dest = 0, gw = 0, flags = 0;
        if (sscanf(line, "%31s %lx %lx %lx", iface, &dest, &gw, &flags) == 4) {
            if ((flags & 0x3u) == 0x3u && gw != 0) {
                add_hello_target(targets, count, max_targets, (uint32_t)gw);
            }
        }
    }
    fclose(f);
}

static void send_hello(int sock, uint16_t port, const struct sockaddr_in *unicast_dst)
{
    whdmi_pkt_hdr_t hdr;
    whdmi_hdr_pack(&hdr, 0, 0, 1, 0, WHDMI_FLAG_HELLO);

    if (unicast_dst) {
        if (sendto(sock, &hdr, sizeof(hdr), 0,
                   (const struct sockaddr *)unicast_dst, sizeof(*unicast_dst)) < 0) {
            perror("client: send_hello");
        }
        return;
    }

    /* Probe gateways (e.g. 192.168.50.1 on the AP via unicast), subnet .1 hosts,
     * per-interface directed broadcasts, and global broadcast. Unicast to the AP
     * gateway avoids 802.11 broadcast drops and works even if eth0 has default route. */
    uint32_t targets[32];
    int ntargets = 0;

    collect_route_gateways(targets, &ntargets, 32);

    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) == 0) {
        for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) {
                continue;
            }
            if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) {
                continue;
            }
            uint32_t ip = ((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr;
            if (ifa->ifa_netmask && ifa->ifa_netmask->sa_family == AF_INET) {
                uint32_t mask = ((const struct sockaddr_in *)ifa->ifa_netmask)->sin_addr.s_addr;
                uint32_t gw1  = (ip & mask) | htonl(1u);
                if (gw1 != ip) {
                    add_hello_target(targets, &ntargets, 32, gw1);
                }
            }
            if ((ifa->ifa_flags & IFF_BROADCAST) && ifa->ifa_broadaddr) {
                uint32_t bcast = ((const struct sockaddr_in *)ifa->ifa_broadaddr)->sin_addr.s_addr;
                add_hello_target(targets, &ntargets, 32, bcast);
            }
        }
        freeifaddrs(ifaddr);
    }

    add_hello_target(targets, &ntargets, 32, htonl(INADDR_BROADCAST));

    static int logged_targets = 0;
    int sent_any = 0;
    for (int i = 0; i < ntargets; i++) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family      = AF_INET;
        dst.sin_port        = htons(port);
        dst.sin_addr.s_addr = targets[i];
        if (sendto(sock, &hdr, sizeof(hdr), 0,
                   (const struct sockaddr *)&dst, sizeof(dst)) >= 0) {
            sent_any = 1;
        }
    }

    if (!logged_targets) {
        logged_targets = 1;
        fprintf(stderr, "client: discovery probing");
        for (int i = 0; i < ntargets; i++) {
            char ipbuf[INET_ADDRSTRLEN];
            struct in_addr in = { .s_addr = targets[i] };
            inet_ntop(AF_INET, &in, ipbuf, sizeof(ipbuf));
            fprintf(stderr, "%s%s", (i == 0) ? " " : ", ", ipbuf);
        }
        fprintf(stderr, "\n");
    }

    if (!sent_any) {
        perror("client: broadcast hello failed");
    }
}

typedef struct {
    int                       sock;
    const struct sockaddr_in *dst;
    int                       has_dst;
} touch_send_ctx_t;

static void on_touch_event(const whdmi_touch_evt_t *evt, void *user)
{
    touch_send_ctx_t *ctx = (touch_send_ctx_t *)user;
    if (!ctx->has_dst) return;

    uint8_t pkt[sizeof(whdmi_pkt_hdr_t) + sizeof(whdmi_touch_evt_t)];
    whdmi_hdr_pack((whdmi_pkt_hdr_t *)pkt, 0, 0, 1,
                   (uint16_t)sizeof(whdmi_touch_evt_t), WHDMI_FLAG_TOUCH);

    whdmi_touch_evt_t net_evt = *evt;
    net_evt.x = htons(evt->x);
    net_evt.y = htons(evt->y);
    memcpy(pkt + sizeof(whdmi_pkt_hdr_t), &net_evt, sizeof(net_evt));

    sendto(ctx->sock, pkt, sizeof(pkt), 0,
           (const struct sockaddr *)ctx->dst, sizeof(*ctx->dst));
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  -s <ip>       Server IP (optional; broadcasts discovery if omitted)\n"
            "  -p <port>     UDP listen port (default: %d)\n"
            "  -d <dec>      Decoder: auto | v4l2 | sw (default: auto)\n"
            "  -t <dev>      Touch evdev device (default: auto, or 'none')\n"
            "  -F            Start in fullscreen mode\n"
            "  -V            Enable VSync (off by default for lowest latency)\n",
            prog, WHDMI_DEFAULT_PORT);
}

int main(int argc, char **argv)
{
    const char *server_ip = NULL;
    uint16_t port         = WHDMI_DEFAULT_PORT;
    const char *dec_mode  = "auto";
    const char *touch_dev = "auto";
    int fullscreen        = 0;
    int vsync             = 0;

    int opt;
    while ((opt = getopt(argc, argv, "s:p:d:t:FVh")) != -1) {
        switch (opt) {
        case 's': server_ip  = optarg; break;
        case 'p': port       = (uint16_t)atoi(optarg); break;
        case 'd': dec_mode   = optarg; break;
        case 't': touch_dev  = optarg; break;
        case 'F': fullscreen = 1; break;
        case 'V': vsync      = 1; break;
        default:
            print_usage(argv[0]);
            return 1;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    int sock = open_udp_receiver(port);
    if (sock < 0) {
        return 1;
    }

    AVCodecContext *dec = open_h264_decoder(dec_mode);
    if (!dec) {
        close(sock);
        return 1;
    }

    sdl_display_t disp;
    if (display_init(&disp, fullscreen, vsync) < 0) {
        avcodec_free_context(&dec);
        close(sock);
        return 1;
    }

    reasm_slot_t slots[REASM_SLOTS];
    memset(slots, 0, sizeof(slots));
    for (int i = 0; i < REASM_SLOTS; i++) {
        slots[i].buf = malloc(MAX_FRAME_SIZE);
        if (!slots[i].buf) {
            fprintf(stderr, "Out of memory allocating reassembly buffers\n");
            return 1;
        }
    }

    AVPacket *pkt        = av_packet_alloc();
    AVFrame *frame       = av_frame_alloc();
    AVFrame *render_frm  = av_frame_alloc();
    uint8_t udp_buf[sizeof(whdmi_pkt_hdr_t) + WHDMI_MAX_PAYLOAD];

    struct sockaddr_in hello_dst;
    memset(&hello_dst, 0, sizeof(hello_dst));
    hello_dst.sin_family = AF_INET;
    hello_dst.sin_port   = htons(port);
    if (server_ip) {
        if (inet_pton(AF_INET, server_ip, &hello_dst.sin_addr) != 1) {
            fprintf(stderr, "Invalid server IP: %s\n", server_ip);
            return 1;
        }
    } else {
        hello_dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    }

    touch_input_t touch;
    touch_input_open(&touch, touch_dev);

    struct sockaddr_in server_addr = hello_dst;
    int has_server = (server_ip != NULL);
    touch_send_ctx_t touch_ctx = {
        .sock    = sock,
        .dst     = &server_addr,
        .has_dst = has_server,
    };

    int has_synced         = 0;
    int need_keyframe      = 1;
    uint32_t last_frame    = 0;
    uint64_t stat_t0       = now_ms();
    uint64_t last_hello_ms = 0;
    uint64_t stat_frames   = 0;
    uint64_t stat_dropped  = 0;

    fprintf(stderr, "client: listening on UDP port %u (%s discovery)\n",
            port, server_ip ? server_ip : "broadcast");

    while (g_running) {
        uint64_t now = now_ms();
        uint64_t hello_interval = has_synced ? 2000 : 500;
        if (now - last_hello_ms >= hello_interval) {
            send_hello(sock, port, server_ip ? &hello_dst : NULL);
            last_hello_ms = now;
        }

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT ||
                (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE)) {
                g_running = 0;
            }
        }
        if (!g_running) break;

        struct pollfd pfds[2];
        pfds[0].fd      = sock;
        pfds[0].events  = POLLIN;
        pfds[0].revents = 0;
        nfds_t nfds     = 1;
        if (touch.fd >= 0) {
            pfds[1].fd      = touch.fd;
            pfds[1].events  = POLLIN;
            pfds[1].revents = 0;
            nfds            = 2;
        }

        int pr = poll(pfds, nfds, 15);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (nfds == 2 && (pfds[1].revents & POLLIN)) {
            touch_ctx.has_dst = has_server;
            touch_input_poll(&touch, on_touch_event, &touch_ctx);
        }
        if (!(pfds[0].revents & POLLIN)) continue;

        /* Drain all queued UDP packets and decode frames, rendering only the newest */
        int have_render_frm = 0;
        while (g_running) {
            struct sockaddr_in src;
            socklen_t srclen = sizeof(src);
            ssize_t n = recvfrom(sock, udp_buf, sizeof(udp_buf), MSG_DONTWAIT,
                                 (struct sockaddr *)&src, &srclen);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                if (errno == EINTR) continue;
                break;
            }
            if ((size_t)n < sizeof(whdmi_pkt_hdr_t)) continue;

            uint32_t fid;
            uint16_t cidx, total, plen, flags;
            if (whdmi_hdr_unpack((const whdmi_pkt_hdr_t *)udp_buf,
                                 &fid, &cidx, &total, &plen, &flags) < 0) {
                continue;
            }
            if (flags & (WHDMI_FLAG_HELLO | WHDMI_FLAG_TOUCH)) {
                continue; /* Ignore our own broadcast HELLO or touch echoes */
            }
            if (!has_server) {
                server_addr = src;
                server_addr.sin_port = htons(port);
                has_server = 1;
            }
            if ((size_t)n < sizeof(whdmi_pkt_hdr_t) + plen) continue;

            if (has_synced && (int32_t)(fid - last_frame) <= 0) {
                /* If server restarted (frame_id jumped far back on a keyframe), resync */
                if ((flags & WHDMI_FLAG_KEY) && (int32_t)(fid - last_frame) < -10) {
                    has_synced    = 0;
                    need_keyframe = 1;
                    for (int i = 0; i < REASM_SLOTS; i++) {
                        slots[i].active = 0;
                    }
                } else {
                    continue; /* Late packet for an already-processed frame */
                }
            }

            reasm_slot_t *s = find_or_alloc_slot(slots, fid);
            if (s->total_chunks == 0) {
                s->total_chunks = total;
                s->flags        = flags;
            } else if (s->total_chunks != total) {
                continue;
            }

            if (!(s->seen[cidx >> 3] & (1u << (cidx & 7)))) {
                s->seen[cidx >> 3] |= (uint8_t)(1u << (cidx & 7));
                memcpy(s->buf + (size_t)cidx * WHDMI_MAX_PAYLOAD,
                       udp_buf + sizeof(whdmi_pkt_hdr_t), plen);
                s->recv_chunks++;
                if (cidx == total - 1) {
                    s->total_len = (size_t)cidx * WHDMI_MAX_PAYLOAD + plen;
                }
            }

            if (s->recv_chunks == s->total_chunks && s->total_len > 0) {
                int is_key = (s->flags & WHDMI_FLAG_KEY) ? 1 : 0;

                if (has_synced && fid != last_frame + 1) {
                    stat_dropped += (fid - last_frame - 1);
                    need_keyframe = 1;
                }

                last_frame = fid;
                has_synced = 1;

                if (need_keyframe && !is_key) {
                    s->active = 0;
                    continue;
                }
                need_keyframe = 0;

                pkt->data = s->buf;
                pkt->size = (int)s->total_len;
                if (avcodec_send_packet(dec, pkt) == 0) {
                    while (avcodec_receive_frame(dec, frame) == 0) {
                        av_frame_unref(render_frm);
                        av_frame_move_ref(render_frm, frame);
                        have_render_frm = 1;
                    }
                } else {
                    need_keyframe = 1;
                }
                s->active = 0;
            }
        }

        if (have_render_frm) {
            display_render_frame(&disp, render_frm);
            stat_frames++;
            av_frame_unref(render_frm);
        }

        uint64_t t1 = now_ms();
        if (t1 - stat_t0 >= 2000) {
            double dt = (double)(t1 - stat_t0) / 1000.0;
            fprintf(stderr, "client: %.1f fps (dropped=%llu)\n",
                    (double)stat_frames / dt,
                    (unsigned long long)stat_dropped);
            stat_t0      = t1;
            stat_frames  = 0;
            stat_dropped = 0;
        }
    }

    touch_input_close(&touch);
    for (int i = 0; i < REASM_SLOTS; i++) {
        free(slots[i].buf);
    }
    av_frame_free(&render_frm);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    display_close(&disp);
    avcodec_free_context(&dec);
    close(sock);
    return 0;
}
