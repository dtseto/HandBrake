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
