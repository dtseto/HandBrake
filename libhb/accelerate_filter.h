/* accelerate_filter.h

   Copyright (c) 2003-2026 HandBrake Team
   This file is part of the HandBrake source code
   Homepage: <http://handbrake.fr/>.
   It may be used under the terms of the GNU General Public License v2.
   For full terms see the file COPYING file or visit http://www.gnu.org/licenses/gpl-2.0.html
 */

#ifndef HB_ACCELERATE_FILTER_H
#define HB_ACCELERATE_FILTER_H

#include <stddef.h>
#include <stdint.h>

typedef struct hb_accelerate_filter_context_s
{
    float  *source;
    float  *convolved;
    void   *temp_buffer;
    size_t  pixel_capacity;
    size_t  temp_buffer_size;
    int     max_width;
    int     max_height;
} hb_accelerate_filter_context_t;

int hb_accelerate_filter_lapsharp_available(void);
int hb_accelerate_filter_lapsharp_init(
    hb_accelerate_filter_context_t *context, int max_width, int max_height,
    const int * const kernels[3], const int kernel_sizes[3]);
int hb_accelerate_filter_lapsharp(
    hb_accelerate_filter_context_t *context,
    const uint8_t *src, uint8_t *dst, int width, int height,
    int src_stride, int dst_stride, const int *kernel, int kernel_size,
    double coefficient, double strength);

/* Exact FFmpeg weak Deblock kernel for 8-bit samples (ath=51, bth=gth=25). */
int hb_accelerate_filter_deblock_weak8_samples(
    const uint8_t *a, const uint8_t *b, const uint8_t *c, const uint8_t *d,
    uint8_t *out_a, uint8_t *out_b, uint8_t *out_c, uint8_t *out_d,
    size_t count);

typedef struct hb_accelerate_filter_deblock_context_s
{
    uint8_t *a, *b, *c, *d, *advance;
    int *cursor_y;
    size_t capacity;
    size_t max_edges;
} hb_accelerate_filter_deblock_context_t;

int hb_accelerate_filter_deblock_weak8_init(
    hb_accelerate_filter_deblock_context_t *context, int max_width);
int hb_accelerate_filter_deblock_weak8_plane(
    hb_accelerate_filter_deblock_context_t *context,
    uint8_t *data, int width, int height, int stride);
int hb_accelerate_filter_deblock_weak8_plane_scalar(
    uint8_t *data, int width, int height, int stride);
void hb_accelerate_filter_deblock_weak8_close(
    hb_accelerate_filter_deblock_context_t *context);

void hb_accelerate_filter_close(hb_accelerate_filter_context_t *context);

#endif
