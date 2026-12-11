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
void hb_accelerate_filter_close(hb_accelerate_filter_context_t *context);

#endif
