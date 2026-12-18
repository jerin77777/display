#include "yuv_convert.h"
#include <string.h>

#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#define USE_NEON 1
#else
#define USE_NEON 0
#endif

static inline void yuyv_rows_to_i420_scalar(const uint8_t *r0, const uint8_t *r1,
                                            uint8_t *y0, uint8_t *y1,
                                            uint8_t *u, uint8_t *v,
                                            int start_x, int width)
{
    for (int x = start_x; x < width; x += 2) {
        int i = x * 2;
        y0[x]     = r0[i + 0];
        y0[x + 1] = r0[i + 2];
        y1[x]     = r1[i + 0];
        y1[x + 1] = r1[i + 2];

        u[x >> 1] = (uint8_t)(((unsigned)r0[i + 1] + (unsigned)r1[i + 1] + 1u) >> 1);
        v[x >> 1] = (uint8_t)(((unsigned)r0[i + 3] + (unsigned)r1[i + 3] + 1u) >> 1);
    }
}

static inline void yuyv_rows_to_nv12_scalar(const uint8_t *r0, const uint8_t *r1,
                                            uint8_t *y0, uint8_t *y1,
                                            uint8_t *uv,
                                            int start_x, int width)
{
    for (int x = start_x; x < width; x += 2) {
        int i = x * 2;
        y0[x]     = r0[i + 0];
        y0[x + 1] = r0[i + 2];
        y1[x]     = r1[i + 0];
        y1[x + 1] = r1[i + 2];

        uv[x + 0] = (uint8_t)(((unsigned)r0[i + 1] + (unsigned)r1[i + 1] + 1u) >> 1);
        uv[x + 1] = (uint8_t)(((unsigned)r0[i + 3] + (unsigned)r1[i + 3] + 1u) >> 1);
    }
}

void yuyv_to_i420(const uint8_t *src, int src_stride,
                  uint8_t *dst_y, int y_stride,
                  uint8_t *dst_u, int u_stride,
                  uint8_t *dst_v, int v_stride,
                  int width, int height)
{
    for (int y = 0; y < height; y += 2) {
        const uint8_t *r0 = src + y * src_stride;
        const uint8_t *r1 = r0 + src_stride;
        uint8_t *y0 = dst_y + y * y_stride;
        uint8_t *y1 = y0 + y_stride;
        uint8_t *u  = dst_u + (y >> 1) * u_stride;
        uint8_t *v  = dst_v + (y >> 1) * v_stride;
        int x = 0;

#if USE_NEON
        for (; x + 32 <= width; x += 32) {
            uint8x16x4_t p0 = vld4q_u8(r0 + x * 2);
            uint8x16x4_t p1 = vld4q_u8(r1 + x * 2);

            uint8x16x2_t y0_pair = vzipq_u8(p0.val[0], p0.val[2]);
            uint8x16x2_t y1_pair = vzipq_u8(p1.val[0], p1.val[2]);

            vst1q_u8(y0 + x,      y0_pair.val[0]);
            vst1q_u8(y0 + x + 16, y0_pair.val[1]);
            vst1q_u8(y1 + x,      y1_pair.val[0]);
            vst1q_u8(y1 + x + 16, y1_pair.val[1]);

            uint8x16_t u_avg = vrhaddq_u8(p0.val[1], p1.val[1]);
            uint8x16_t v_avg = vrhaddq_u8(p0.val[3], p1.val[3]);

            vst1q_u8(u + (x >> 1), u_avg);
            vst1q_u8(v + (x >> 1), v_avg);
        }
#endif
        if (x < width) {
            yuyv_rows_to_i420_scalar(r0, r1, y0, y1, u, v, x, width);
        }
    }
}

void yuyv_to_nv12(const uint8_t *src, int src_stride,
                  uint8_t *dst_y, int y_stride,
                  uint8_t *dst_uv, int uv_stride,
                  int width, int height)
{
    for (int y = 0; y < height; y += 2) {
        const uint8_t *r0 = src + y * src_stride;
        const uint8_t *r1 = r0 + src_stride;
        uint8_t *y0 = dst_y + y * y_stride;
        uint8_t *y1 = y0 + y_stride;
        uint8_t *uv = dst_uv + (y >> 1) * uv_stride;
        int x = 0;

#if USE_NEON
        for (; x + 32 <= width; x += 32) {
            uint8x16x4_t p0 = vld4q_u8(r0 + x * 2);
            uint8x16x4_t p1 = vld4q_u8(r1 + x * 2);

            uint8x16x2_t y0_pair = vzipq_u8(p0.val[0], p0.val[2]);
            uint8x16x2_t y1_pair = vzipq_u8(p1.val[0], p1.val[2]);

            vst1q_u8(y0 + x,      y0_pair.val[0]);
            vst1q_u8(y0 + x + 16, y0_pair.val[1]);
            vst1q_u8(y1 + x,      y1_pair.val[0]);
            vst1q_u8(y1 + x + 16, y1_pair.val[1]);

            uint8x16_t u_avg = vrhaddq_u8(p0.val[1], p1.val[1]);
            uint8x16_t v_avg = vrhaddq_u8(p0.val[3], p1.val[3]);
            uint8x16x2_t uv_pair = vzipq_u8(u_avg, v_avg);

            vst1q_u8(uv + x,      uv_pair.val[0]);
            vst1q_u8(uv + x + 16, uv_pair.val[1]);
        }
#endif
        if (x < width) {
            yuyv_rows_to_nv12_scalar(r0, r1, y0, y1, uv, x, width);
        }
    }
}

static void copy_y_plane(const uint8_t *src_y, int sy_stride,
                         uint8_t *dst_y, int dy_stride,
                         int width, int height)
{
    for (int y = 0; y < height; y++) {
        memcpy(dst_y + y * dy_stride, src_y + y * sy_stride, (size_t)width);
    }
}

void yuv422p_to_i420(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_u, int du_stride,
                     uint8_t *dst_v, int dv_stride,
                     int width, int height)
{
    copy_y_plane(src_y, sy_stride, dst_y, dy_stride, width, height);
    int cw = width >> 1;
    int ch = height >> 1;
    for (int y = 0; y < ch; y++) {
        const uint8_t *u0 = src_u + (y * 2) * su_stride;
        const uint8_t *u1 = u0 + su_stride;
        const uint8_t *v0 = src_v + (y * 2) * sv_stride;
        const uint8_t *v1 = v0 + sv_stride;
        uint8_t *du       = dst_u + y * du_stride;
        uint8_t *dv       = dst_v + y * dv_stride;
        int x = 0;
#if USE_NEON
        for (; x + 16 <= cw; x += 16) {
            vst1q_u8(du + x, vrhaddq_u8(vld1q_u8(u0 + x), vld1q_u8(u1 + x)));
            vst1q_u8(dv + x, vrhaddq_u8(vld1q_u8(v0 + x), vld1q_u8(v1 + x)));
        }
#endif
        for (; x < cw; x++) {
            du[x] = (uint8_t)(((unsigned)u0[x] + (unsigned)u1[x] + 1u) >> 1);
            dv[x] = (uint8_t)(((unsigned)v0[x] + (unsigned)v1[x] + 1u) >> 1);
        }
    }
}

void yuv422p_to_nv12(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_uv, int duv_stride,
                     int width, int height)
{
    copy_y_plane(src_y, sy_stride, dst_y, dy_stride, width, height);
    int cw = width >> 1;
    int ch = height >> 1;
    for (int y = 0; y < ch; y++) {
        const uint8_t *u0 = src_u + (y * 2) * su_stride;
        const uint8_t *u1 = u0 + su_stride;
        const uint8_t *v0 = src_v + (y * 2) * sv_stride;
        const uint8_t *v1 = v0 + sv_stride;
        uint8_t *duv      = dst_uv + y * duv_stride;
        int x = 0;
#if USE_NEON
        for (; x + 16 <= cw; x += 16) {
            uint8x16_t u_avg = vrhaddq_u8(vld1q_u8(u0 + x), vld1q_u8(u1 + x));
            uint8x16_t v_avg = vrhaddq_u8(vld1q_u8(v0 + x), vld1q_u8(v1 + x));
            uint8x16x2_t uv  = vzipq_u8(u_avg, v_avg);
            vst1q_u8(duv + x * 2,      uv.val[0]);
            vst1q_u8(duv + x * 2 + 16, uv.val[1]);
        }
#endif
        for (; x < cw; x++) {
            duv[x * 2 + 0] = (uint8_t)(((unsigned)u0[x] + (unsigned)u1[x] + 1u) >> 1);
            duv[x * 2 + 1] = (uint8_t)(((unsigned)v0[x] + (unsigned)v1[x] + 1u) >> 1);
        }
    }
}

void yuv420p_to_i420(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_u, int du_stride,
                     uint8_t *dst_v, int dv_stride,
                     int width, int height)
{
    copy_y_plane(src_y, sy_stride, dst_y, dy_stride, width, height);
    int cw = width >> 1;
    int ch = height >> 1;
    for (int y = 0; y < ch; y++) {
        memcpy(dst_u + y * du_stride, src_u + y * su_stride, (size_t)cw);
        memcpy(dst_v + y * dv_stride, src_v + y * sv_stride, (size_t)cw);
    }
}

void yuv420p_to_nv12(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_uv, int duv_stride,
                     int width, int height)
{
    copy_y_plane(src_y, sy_stride, dst_y, dy_stride, width, height);
    int cw = width >> 1;
    int ch = height >> 1;
    for (int y = 0; y < ch; y++) {
        const uint8_t *su = src_u + y * su_stride;
        const uint8_t *sv = src_v + y * sv_stride;
        uint8_t *duv      = dst_uv + y * duv_stride;
        for (int x = 0; x < cw; x++) {
            duv[x * 2 + 0] = su[x];
            duv[x * 2 + 1] = sv[x];
        }
    }
}

void yuv444p_to_i420(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_u, int du_stride,
                     uint8_t *dst_v, int dv_stride,
                     int width, int height)
{
    copy_y_plane(src_y, sy_stride, dst_y, dy_stride, width, height);
    int cw = width >> 1;
    int ch = height >> 1;
    for (int y = 0; y < ch; y++) {
        const uint8_t *su = src_u + (y * 2) * su_stride;
        const uint8_t *sv = src_v + (y * 2) * sv_stride;
        uint8_t *du       = dst_u + y * du_stride;
        uint8_t *dv       = dst_v + y * dv_stride;
        for (int x = 0; x < cw; x++) {
            du[x] = su[x * 2];
            dv[x] = sv[x * 2];
        }
    }
}

void yuv444p_to_nv12(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_uv, int duv_stride,
                     int width, int height)
{
    copy_y_plane(src_y, sy_stride, dst_y, dy_stride, width, height);
    int cw = width >> 1;
    int ch = height >> 1;
    for (int y = 0; y < ch; y++) {
        const uint8_t *su = src_u + (y * 2) * su_stride;
        const uint8_t *sv = src_v + (y * 2) * sv_stride;
        uint8_t *duv      = dst_uv + y * duv_stride;
        for (int x = 0; x < cw; x++) {
            duv[x * 2 + 0] = su[x * 2];
            duv[x * 2 + 1] = sv[x * 2];
        }
    }
}
