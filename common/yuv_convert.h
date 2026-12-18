#ifndef WHDMI_YUV_CONVERT_H
#define WHDMI_YUV_CONVERT_H

#include <stdint.h>

/**
 * Convert packed YUYV (YUY2) to planar I420 (YUV420P).
 * Width and height must be even.
 */
void yuyv_to_i420(const uint8_t *src, int src_stride,
                  uint8_t *dst_y, int y_stride,
                  uint8_t *dst_u, int u_stride,
                  uint8_t *dst_v, int v_stride,
                  int width, int height);

/**
 * Convert packed YUYV (YUY2) to semi-planar NV12.
 * Width and height must be even.
 */
void yuyv_to_nv12(const uint8_t *src, int src_stride,
                  uint8_t *dst_y, int y_stride,
                  uint8_t *dst_uv, int uv_stride,
                  int width, int height);

void yuv422p_to_i420(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_u, int du_stride,
                     uint8_t *dst_v, int dv_stride,
                     int width, int height);

void yuv422p_to_nv12(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_uv, int duv_stride,
                     int width, int height);

void yuv420p_to_i420(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_u, int du_stride,
                     uint8_t *dst_v, int dv_stride,
                     int width, int height);

void yuv420p_to_nv12(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_uv, int duv_stride,
                     int width, int height);

void yuv444p_to_i420(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_u, int du_stride,
                     uint8_t *dst_v, int dv_stride,
                     int width, int height);

void yuv444p_to_nv12(const uint8_t *src_y, int sy_stride,
                     const uint8_t *src_u, int su_stride,
                     const uint8_t *src_v, int sv_stride,
                     uint8_t *dst_y, int dy_stride,
                     uint8_t *dst_uv, int duv_stride,
                     int width, int height);

#endif /* WHDMI_YUV_CONVERT_H */
