#include "yuv_convert.h"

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
