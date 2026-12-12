/* Exact 8-lane HQDN3D index arithmetic; coef points at LUT entry d=0. */
#ifndef HANDBRAKE_HQDN3D_NEON_H
#define HANDBRAKE_HQDN3D_NEON_H

#include <stdint.h>
#include <stddef.h>

static inline int hb_hqdn3d_neon_buffer_size(size_t width, size_t height,
                                             size_t element_size, size_t *bytes)
{
    if (bytes == NULL)
        return 0;
    *bytes = 0;
    if (width == 0 || height == 0 || element_size == 0 ||
        width > SIZE_MAX / height)
        return 0;
    size_t samples = width * height;
    if (samples > SIZE_MAX / element_size)
        return 0;
    *bytes = samples * element_size;
    return 1;
}

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>

static inline void hb_hqdn3d_neon_lowpass8(const uint32_t prev[8],
                                            const uint32_t curr[8],
                                            const int16_t *coef,
                                            uint32_t out[8])
{
    int32_t index[8];
    uint32x4_t p0 = vld1q_u32(prev), p1 = vld1q_u32(prev + 4);
    uint32x4_t c0 = vld1q_u32(curr), c1 = vld1q_u32(curr + 4);
    int32x4_t d0 = vshrq_n_s32(vreinterpretq_s32_u32(vsubq_u32(p0, c0)), 4);
    int32x4_t d1 = vshrq_n_s32(vreinterpretq_s32_u32(vsubq_u32(p1, c1)), 4);
    vst1q_s32(index, d0);
    vst1q_s32(index + 4, d1);
    for (int i = 0; i < 8; i++)
        out[i] = curr[i] + coef[index[i]];
}
#endif

#endif /* HANDBRAKE_HQDN3D_NEON_H */
