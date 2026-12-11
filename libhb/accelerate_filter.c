/* accelerate_filter.c

   Copyright (c) 2003-2026 HandBrake Team
   This file is part of the HandBrake source code
   Homepage: <http://handbrake.fr/>.
   It may be used under the terms of the GNU General Public License v2.
   For full terms see the file COPYING file or visit http://www.gnu.org/licenses/gpl-2.0.html
 */

#include "accelerate_filter.h"

#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
#include <arm_neon.h>
#endif

#ifdef __APPLE__
#include <Accelerate/Accelerate.h>
#endif

int hb_accelerate_filter_lapsharp_available(void)
{
#ifdef __APPLE__
    return 1;
#else
    return 0;
#endif
}

int hb_accelerate_filter_lapsharp_init(
    hb_accelerate_filter_context_t *context, int max_width, int max_height,
    const int * const kernels[3], const int kernel_sizes[3])
{
    if (context == NULL)
    {
        return -1;
    }
    memset(context, 0, sizeof(*context));

#ifdef __APPLE__
    if (max_width <= 0 || max_height <= 0 || kernels == NULL ||
        kernel_sizes == NULL ||
        (size_t)max_width > SIZE_MAX / (size_t)max_height / sizeof(float))
    {
        return -1;
    }

    size_t pixel_capacity = (size_t)max_width * (size_t)max_height;
    if (pixel_capacity > SIZE_MAX / sizeof(float))
    {
        return -1;
    }

    context->source = malloc(pixel_capacity * sizeof(float));
    context->convolved = malloc(pixel_capacity * sizeof(float));
    if (context->source == NULL || context->convolved == NULL)
    {
        hb_accelerate_filter_close(context);
        return -1;
    }

    vImage_Buffer source = {
        .data = context->source,
        .height = (vImagePixelCount)max_height,
        .width = (vImagePixelCount)max_width,
        .rowBytes = (size_t)max_width * sizeof(float),
    };
    vImage_Buffer convolved = {
        .data = context->convolved,
        .height = (vImagePixelCount)max_height,
        .width = (vImagePixelCount)max_width,
        .rowBytes = (size_t)max_width * sizeof(float),
    };

    size_t max_temp_size = 0;
    for (int plane = 0; plane < 3; plane++)
    {
        if (kernels[plane] == NULL ||
            (kernel_sizes[plane] != 3 && kernel_sizes[plane] != 5))
        {
            hb_accelerate_filter_close(context);
            return -1;
        }

        float float_kernel[25];
        int kernel_count = kernel_sizes[plane] * kernel_sizes[plane];
        for (int i = 0; i < kernel_count; i++)
        {
            float_kernel[i] = (float)kernels[plane][i];
        }

        vImage_Error required = vImageConvolve_PlanarF(
            &source, &convolved, NULL, 0, 0, float_kernel,
            (uint32_t)kernel_sizes[plane], (uint32_t)kernel_sizes[plane],
            0.0f, kvImageEdgeExtend | kvImageGetTempBufferSize);
        if (required < 0)
        {
            hb_accelerate_filter_close(context);
            return -1;
        }
        if ((size_t)required > max_temp_size)
        {
            max_temp_size = (size_t)required;
        }
    }

    context->temp_buffer = malloc(max_temp_size == 0 ? 1 : max_temp_size);
    if (context->temp_buffer == NULL)
    {
        hb_accelerate_filter_close(context);
        return -1;
    }
    context->pixel_capacity = pixel_capacity;
    context->temp_buffer_size = max_temp_size;
    context->max_width = max_width;
    context->max_height = max_height;
    return 0;
#else
    (void)max_width;
    (void)max_height;
    (void)kernels;
    (void)kernel_sizes;
    return -1;
#endif
}

int hb_accelerate_filter_lapsharp(
    hb_accelerate_filter_context_t *context,
    const uint8_t *src, uint8_t *dst, int width, int height,
    int src_stride, int dst_stride, const int *kernel, int kernel_size,
    double coefficient, double strength)
{
#ifdef __APPLE__
    if (context == NULL || context->source == NULL ||
        context->convolved == NULL || context->temp_buffer == NULL ||
        src == NULL || dst == NULL || kernel == NULL || width <= 0 ||
        height <= 0 || src_stride < width || dst_stride < width ||
        src_stride > context->max_width || height > context->max_height ||
        (kernel_size != 3 && kernel_size != 5) ||
        (size_t)src_stride > context->pixel_capacity / (size_t)height)
    {
        return -1;
    }

    vImage_Buffer source_8 = {
        .data = (void *)src,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)src_stride,
        .rowBytes = (size_t)src_stride,
    };
    vImage_Buffer source_f = {
        .data = context->source,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)src_stride,
        .rowBytes = (size_t)src_stride * sizeof(float),
    };
    vImage_Buffer convolved_f = {
        .data = context->convolved,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)src_stride,
        .rowBytes = (size_t)src_stride * sizeof(float),
    };

    if (vImageConvert_Planar8toPlanarF(
            &source_8, &source_f, 255.0f, 0.0f, kvImageNoFlags) != kvImageNoError)
    {
        return -1;
    }

    float float_kernel[25];
    int kernel_count = kernel_size * kernel_size;
    for (int i = 0; i < kernel_count; i++)
    {
        float_kernel[i] = (float)kernel[i];
    }

    if (vImageConvolve_PlanarF(
            &source_f, &convolved_f, context->temp_buffer, 0, 0,
            float_kernel, (uint32_t)kernel_size, (uint32_t)kernel_size,
            0.0f, kvImageEdgeExtend) != kvImageNoError)
    {
        return -1;
    }

    for (int y = 0; y < height; y++)
    {
        memcpy(dst + (size_t)y * dst_stride,
               src + (size_t)y * src_stride, (size_t)width);
    }

    /* Match CPU Lapsharp's stride boundary logic; the caller mirror-pads input. */
    const int offset_max =   (kernel_size + 1) / 2;
    const int stride_border = (src_stride - width) / 2;
    for (int y = 0; y < height; y++)
    {
        if (y < offset_max || y > height - offset_max)
        {
            continue;
        }
        for (int x = 0; x < width; x++)
        {
            if (x < stride_border + offset_max ||
                x > width + stride_border - offset_max)
            {
                continue;
            }

            int16_t pixel = (int16_t)(
                ((double)context->convolved[(size_t)y * src_stride + x] * coefficient -
                 src[(size_t)y * src_stride + x]) * strength) +
                 src[(size_t)y * src_stride + x];
            if (pixel < 0)
            {
                pixel = 0;
            }
            else if (pixel > 255)
            {
                pixel = 255;
            }
            dst[(size_t)y * dst_stride + x] = (uint8_t)pixel;
        }
    }
    return 0;
#else
    (void)context;
    (void)src;
    (void)dst;
    (void)width;
    (void)height;
    (void)src_stride;
    (void)dst_stride;
    (void)kernel;
    (void)kernel_size;
    (void)coefficient;
    (void)strength;
    return -1;
#endif
}

void hb_accelerate_filter_close(hb_accelerate_filter_context_t *context)
{
    if (context != NULL)
    {
        free(context->source);
        free(context->convolved);
        free(context->temp_buffer);
        memset(context, 0, sizeof(*context));
    }
}

int hb_accelerate_filter_deblock_weak8_samples(
    const uint8_t *a, const uint8_t *b, const uint8_t *c, const uint8_t *d,
    uint8_t *out_a, uint8_t *out_b, uint8_t *out_c, uint8_t *out_d,
    size_t count)
{
    if (count == 0)
    {
        return 0;
    }
    if (a == NULL || b == NULL || c == NULL || d == NULL ||
        out_a == NULL || out_b == NULL || out_c == NULL || out_d == NULL)
    {
        return -1;
    }

#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    const int16x8_t zero = vdupq_n_s16(0);
    const int16x8_t max = vdupq_n_s16(255);
    const uint8x8_t ath = vdup_n_u8(51);
    const uint8x8_t bth = vdup_n_u8(25);
    size_t i = 0;

    while (count - i >= 8)
    {
        /* Load every source lane before any potentially aliased output store. */
        const uint8x8_t av = vld1_u8(a + i);
        const uint8x8_t bv = vld1_u8(b + i);
        const uint8x8_t cv = vld1_u8(c + i);
        const uint8x8_t dv = vld1_u8(d + i);
        const uint16x8_t au = vmovl_u8(av);
        const uint16x8_t bu = vmovl_u8(bv);
        const uint16x8_t cu = vmovl_u8(cv);
        const uint16x8_t du = vmovl_u8(dv);
        const int16x8_t delta = vsubq_s16(vreinterpretq_s16_u16(cu),
                                           vreinterpretq_s16_u16(bu));
        const int16x8_t magnitude = vabsq_s16(delta);
        const uint8x8_t gate = vand_u8(
            vclt_u8(vabd_u8(cv, bv), ath),
            vand_u8(vclt_u8(vabd_u8(bv, av), bth),
                    vclt_u8(vabd_u8(cv, dv), bth)));
        const uint16x8_t negative = vreinterpretq_u16_s16(vcltq_s16(delta, zero));
        const int16x8_t half_magnitude = vshrq_n_s16(magnitude, 1);
        const int16x8_t eighth_magnitude = vshrq_n_s16(magnitude, 3);
        const int16x8_t half = vreinterpretq_s16_u16(vbslq_u16(
            negative, vreinterpretq_u16_s16(vnegq_s16(half_magnitude)),
            vreinterpretq_u16_s16(half_magnitude)));
        const int16x8_t eighth = vreinterpretq_s16_u16(vbslq_u16(
            negative, vreinterpretq_u16_s16(vnegq_s16(eighth_magnitude)),
            vreinterpretq_u16_s16(eighth_magnitude)));
        const int16x8_t ca = vmaxq_s16(vminq_s16(
            vaddq_s16(vreinterpretq_s16_u16(au), eighth), max), zero);
        const int16x8_t cb = vmaxq_s16(vminq_s16(
            vaddq_s16(vreinterpretq_s16_u16(bu), half), max), zero);
        const int16x8_t cc = vmaxq_s16(vminq_s16(
            vsubq_s16(vreinterpretq_s16_u16(cu), half), max), zero);
        const int16x8_t cd = vmaxq_s16(vminq_s16(
            vsubq_s16(vreinterpretq_s16_u16(du), eighth), max), zero);

        const uint8x8_t ra = vbsl_u8(gate, vmovn_u16(vreinterpretq_u16_s16(ca)), av);
        const uint8x8_t rb = vbsl_u8(gate, vmovn_u16(vreinterpretq_u16_s16(cb)), bv);
        const uint8x8_t rc = vbsl_u8(gate, vmovn_u16(vreinterpretq_u16_s16(cc)), cv);
        const uint8x8_t rd = vbsl_u8(gate, vmovn_u16(vreinterpretq_u16_s16(cd)), dv);
        vst1_u8(out_a + i, ra);
        vst1_u8(out_b + i, rb);
        vst1_u8(out_c + i, rc);
        vst1_u8(out_d + i, rd);
        i += 8;
    }

    for (; i < count; i++)
    {
        const int ai = a[i], bi = b[i], ci = c[i], di = d[i];
        const int delta = ci - bi;
        if (abs(delta) >= 51 || abs(bi - ai) >= 25 || abs(ci - di) >= 25)
        {
            out_a[i] = (uint8_t)ai;
            out_b[i] = (uint8_t)bi;
            out_c[i] = (uint8_t)ci;
            out_d[i] = (uint8_t)di;
        }
        else
        {
            int va = ai + delta / 8;
            int vb = bi + delta / 2;
            int vc = ci - delta / 2;
            int vd = di - delta / 8;
            out_a[i] = (uint8_t)(va < 0 ? 0 : va > 255 ? 255 : va);
            out_b[i] = (uint8_t)(vb < 0 ? 0 : vb > 255 ? 255 : vb);
            out_c[i] = (uint8_t)(vc < 0 ? 0 : vc > 255 ? 255 : vc);
            out_d[i] = (uint8_t)(vd < 0 ? 0 : vd > 255 ? 255 : vd);
        }
    }
    return 0;
#else
    (void)a; (void)b; (void)c; (void)d;
    (void)out_a; (void)out_b; (void)out_c; (void)out_d;
    return -1;
#endif
}

void hb_accelerate_filter_deblock_weak8_close(
    hb_accelerate_filter_deblock_context_t *context)
{
    if (context == NULL) return;
    free(context->a);
    free(context->b);
    free(context->c);
    free(context->d);
    free(context->advance);
    free(context->cursor_y);
    memset(context, 0, sizeof(*context));
}

int hb_accelerate_filter_deblock_weak8_init(
    hb_accelerate_filter_deblock_context_t *context, int max_width)
{
    if (context == NULL) return -1;
    memset(context, 0, sizeof(*context));
#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    if (max_width <= 0) return -1;
    context->capacity = (size_t)max_width;
    context->max_edges = (size_t)(max_width - 1) / 8;
    context->a = malloc(context->capacity);
    context->b = malloc(context->capacity);
    context->c = malloc(context->capacity);
    context->d = malloc(context->capacity);
    context->advance = malloc(context->capacity);
    context->cursor_y = calloc(context->max_edges == 0 ? 1 : context->max_edges,
                               sizeof(*context->cursor_y));
    if (context->a == NULL || context->b == NULL || context->c == NULL ||
        context->d == NULL || context->advance == NULL ||
        context->cursor_y == NULL)
    {
        hb_accelerate_filter_deblock_weak8_close(context);
        return -1;
    }
    return 0;
#else
    (void)max_width;
    return -1;
#endif
}

#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
static int deblock_weak8_vertical_band(
    hb_accelerate_filter_deblock_context_t *context, uint8_t *data,
    int width, int stride, int y, int rows)
{
    size_t edges = (size_t)(width - 1) / 8;
    if (rows <= 0 || edges == 0) return 0;
    if (edges > context->max_edges || edges * (size_t)rows > context->capacity)
        return -1;

    for (size_t edge = 0; edge < edges; edge++)
        context->cursor_y[edge] = y;

    for (int iteration = 0; iteration < rows; iteration++)
    {
        for (size_t edge = 0; edge < edges; edge++)
        {
            int x = (int)(edge + 1) * 8;
            uint8_t *p = data + (size_t)context->cursor_y[edge] * stride + x;
            uint8_t a = p[-2], b = p[-1], c = p[0], d = p[1];
            context->a[edge] = a;
            context->b[edge] = b;
            context->c[edge] = c;
            context->d[edge] = d;
            int delta = (int)c - (int)b;
            context->advance[edge] =
                abs(delta) < 51 && abs((int)b - (int)a) < 25 &&
                abs((int)c - (int)d) < 25;
        }

        if (hb_accelerate_filter_deblock_weak8_samples(
                context->a, context->b, context->c, context->d,
                context->a, context->b, context->c, context->d, edges) != 0)
            return -1;

        for (size_t edge = 0; edge < edges; edge++)
        {
            int x = (int)(edge + 1) * 8;
            uint8_t *p = data + (size_t)context->cursor_y[edge] * stride + x;
            p[-2] = context->a[edge];
            p[-1] = context->b[edge];
            p[0]  = context->c[edge];
            p[1]  = context->d[edge];
            /* FFmpeg's weak vertical kernel advances only on the non-continue path. */
            context->cursor_y[edge] += context->advance[edge] != 0;
        }
    }
    return 0;
}

static int deblock_weak8_horizontal_band(uint8_t *data, int width,
                                         int stride, int y)
{
    uint8_t *a = data + (size_t)(y - 2) * stride;
    uint8_t *b = data + (size_t)(y - 1) * stride;
    uint8_t *c = data + (size_t)y * stride;
    uint8_t *d = data + (size_t)(y + 1) * stride;
    return hb_accelerate_filter_deblock_weak8_samples(
        a, b, c, d, a, b, c, d, (size_t)width);
}
#endif

int hb_accelerate_filter_deblock_weak8_plane(
    hb_accelerate_filter_deblock_context_t *context,
    uint8_t *data, int width, int height, int stride)
{
#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    if (context == NULL || context->a == NULL || data == NULL ||
        width <= 0 || height < 16 || stride < width ||
        (size_t)width > context->capacity ||
        (size_t)(width - 1) / 8 > context->max_edges)
        return -1;

    const int block = 8;
    int rows = height < block ? height : block;
    if (deblock_weak8_vertical_band(context, data, width, stride, 0, rows) != 0)
        return -1;

    int y;
    for (y = block; y < height - block; y += block)
    {
        /*
         * The pinned FFmpeg code interleaves 8-column horizontal chunks with
         * vertical seams.  For the weak kernel each horizontal sample is
         * independent, so all horizontal chunks may run first.  A vertical
         * seam at x writes only [x-2, x+1]; seams are spaced by 8, and the
         * only horizontal chunks it overlaps (the chunks ending at x and
         * starting at x) have already run before that seam in FFmpeg's order.
         * Later chunks are disjoint.  Keep the sequence of 8-row bands intact:
         * the next horizontal seam can overlap this band's vertical support.
         */
        if (deblock_weak8_horizontal_band(data, width, stride, y) != 0)
            return -1;
        rows = height - y < block ? height - y : block;
        if (deblock_weak8_vertical_band(context, data, width, stride,
                                        y, rows) != 0)
            return -1;
    }

    rows = height - y < block ? height - y : block;
    return deblock_weak8_vertical_band(context, data, width, stride, y, rows);
#else
    (void)context;
    (void)data;
    (void)width;
    (void)height;
    (void)stride;
    return -1;
#endif
}

static uint8_t deblock_weak8_clip(int value)
{
    if (value < 0) return 0;
    if (value > 255) return 255;
    return (uint8_t)value;
}

static void deblock_weak8_scalar_sample(uint8_t *a, uint8_t *b,
                                        uint8_t *c, uint8_t *d)
{
    int delta = (int)*c - (int)*b;
    if (abs(delta) >= 51 || abs((int)*b - (int)*a) >= 25 ||
        abs((int)*c - (int)*d) >= 25)
        return;

    /* FFmpeg's signed integer division truncates toward zero. */
    int eighth = delta / 8;
    int half = delta / 2;
    *a = deblock_weak8_clip((int)*a + eighth);
    *b = deblock_weak8_clip((int)*b + half);
    *c = deblock_weak8_clip((int)*c - half);
    *d = deblock_weak8_clip((int)*d - eighth);
}

static void deblock_weak8_scalar_horizontal(uint8_t *data, int width,
                                           int stride, int y)
{
    for (int x = 0; x < width; x += 8)
    {
        int count = width - x < 8 ? width - x : 8;
        for (int i = 0; i < count; i++)
        {
            uint8_t *p = data + (size_t)y * stride + x + i;
            deblock_weak8_scalar_sample(p - 2 * stride, p - stride, p, p + stride);
        }
    }
}

static void deblock_weak8_scalar_vertical(uint8_t *data, int stride,
                                         int x, int y, int rows)
{
    int cursor_y = y;
    for (int i = 0; i < rows; i++)
    {
        uint8_t *p = data + (size_t)cursor_y * stride + x;
        int delta = (int)p[0] - (int)p[-1];
        if (abs(delta) >= 51 || abs((int)p[-1] - (int)p[-2]) >= 25 ||
            abs((int)p[0] - (int)p[1]) >= 25)
        {
            /* Preserve vf_deblock.c's continue-without-pointer-advance rule. */
            continue;
        }
        deblock_weak8_scalar_sample(p - 2, p - 1, p, p + 1);
        cursor_y++;
    }
}

static void deblock_weak8_scalar_vertical_band(uint8_t *data, int width,
                                               int stride, int y, int rows)
{
    for (int x = 8; x < width; x += 8)
        deblock_weak8_scalar_vertical(data, stride, x, y, rows);
}

int hb_accelerate_filter_deblock_weak8_plane_scalar(
    uint8_t *data, int width, int height, int stride)
{
    if (data == NULL || width <= 0 || height < 16 || stride < width)
        return -1;

    int rows = height < 8 ? height : 8;
    deblock_weak8_scalar_vertical_band(data, width, stride, 0, rows);

    int y;
    for (y = 8; y < height - 8; y += 8)
    {
        deblock_weak8_scalar_horizontal(data, width, stride, y);
        rows = height - y < 8 ? height - y : 8;
        deblock_weak8_scalar_vertical_band(data, width, stride, y, rows);
    }

    rows = height - y < 8 ? height - y : 8;
    deblock_weak8_scalar_vertical_band(data, width, stride, y, rows);
    return 0;
}
