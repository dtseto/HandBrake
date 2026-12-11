/* deblock.c

   Copyright (c) 2003-2026 HandBrake Team
   This file is part of the HandBrake source code
   Homepage: <http://handbrake.fr/>.
   It may be used under the terms of the GNU General Public License v2.
   For full terms see the file COPYING file or visit http://www.gnu.org/licenses/gpl-2.0.html
 */

#include "handbrake/common.h"
#include "handbrake/avfilter_priv.h"
#include "accelerate_filter.h"

#include <stdlib.h>
#include <string.h>

static int deblock_init(hb_filter_object_t *filter, hb_filter_init_t *init);
static int deblock_work(hb_filter_object_t *filter,
                        hb_buffer_t **buf_in, hb_buffer_t **buf_out);
static void deblock_vimage_close(hb_filter_object_t *filter);

typedef struct
{
    hb_filter_private_t base;
    hb_accelerate_filter_deblock_context_t context;
    int context_initialized;
    int use_accelerate;
} deblock_vimage_private_t;

const char deblock_template[] =
    "strength=^"HB_ALL_REG"$:thresh=^"HB_INT_REG"$:blocksize=^"HB_INT_REG"$:"
    "disable=^"HB_BOOL_REG"$";

hb_filter_object_t hb_filter_deblock =
{
    .id                = HB_FILTER_DEBLOCK,
    .enforce_order     = 1,
    .skip              = 1,
    .name              = "Deblock",
    .short_name        = "deblock",
    .settings          = NULL,
    .init              = deblock_init,
    .work              = hb_avfilter_null_work,
    .close             = hb_avfilter_alias_close,
    .settings_template = deblock_template,
};

static int deblock_vimage_yuv420p8(enum AVPixelFormat pix_fmt)
{
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(pix_fmt);
    return desc != NULL && desc->nb_components == 3 &&
           desc->log2_chroma_w == 1 && desc->log2_chroma_h == 1 &&
           (desc->flags & AV_PIX_FMT_FLAG_PLANAR) != 0 &&
           desc->comp[0].depth == 8 && desc->comp[1].depth == 8 &&
           desc->comp[2].depth == 8 && desc->comp[0].plane == 0 &&
           desc->comp[1].plane == 1 && desc->comp[2].plane == 2;
}

static int deblock_init(hb_filter_object_t *filter, hb_filter_init_t *init)
{
    const char *implementation = hb_dict_get_string(filter->settings,
                                                    "implementation");
    int request_accelerate = implementation != NULL &&
                             !strcasecmp(implementation, "vimage");
    hb_filter_private_t *pv;
    deblock_vimage_private_t *vimage = NULL;

    if (request_accelerate)
    {
        vimage = calloc(1, sizeof(*vimage));
        pv = vimage != NULL ? &vimage->base : NULL;
        filter->close = deblock_vimage_close;
    }
    else
    {
        pv = calloc(1, sizeof(*pv));
    }
    filter->private_data = pv;
    if (pv == NULL)
    {
        return 1;
    }
    pv->input = *init;

    hb_dict_t *settings = filter->settings;
    int thresh = -1, blocksize = 8;
    char *strength = NULL;

    hb_dict_extract_string(&strength, settings, "strength");
    int weak_strength = strength != NULL && !strcasecmp(strength, "weak");
    hb_dict_extract_int(&thresh, settings, "thresh");
    hb_dict_extract_int(&blocksize, settings, "blocksize");

    hb_dict_t *avfilter = hb_dict_init();
    hb_dict_t *avsettings = hb_dict_init();

    if (strength != NULL)
    {
        hb_dict_set_string(avsettings, "filter", strength);
        free(strength);
    }
    hb_dict_set_int(avsettings, "block", blocksize);

    if (thresh > 0)
    {
        double alpha = thresh * 0.010;
        hb_dict_set_double(avsettings, "alpha", alpha);
        hb_dict_set_double(avsettings, "beta", alpha / 2);
        hb_dict_set_double(avsettings, "gamma", alpha / 2);
        hb_dict_set_double(avsettings, "delta", alpha / 2);
    }
    hb_dict_set(avfilter, "deblock", avsettings);
    pv->avfilters = avfilter;
    pv->output = *init;

    if (!request_accelerate)
    {
        return 0;
    }

    /* Exact weak filter only: ultralight, medium tune (blocksize 8). */
    int supported_preset = weak_strength && thresh == 20 && blocksize == 8;
    if (!supported_preset)
    {
        hb_log("deblock: Accelerate currently supports ultralight only; using CPU path");
        return 0;
    }

    if (!deblock_vimage_yuv420p8(init->pix_fmt) ||
        init->geometry.width <= 0 || init->geometry.height < 16)
    {
        hb_log("deblock: Accelerate unavailable for this format/platform; using CPU path");
        return 0;
    }

    if (hb_accelerate_filter_deblock_weak8_init(
            &vimage->context, init->geometry.width) != 0)
    {
        hb_log("deblock: Accelerate unavailable for this format/platform; using CPU path");
        return 0;
    }

    vimage->context_initialized = 1;
    vimage->use_accelerate = 1;
    filter->skip = 0;
    filter->work = deblock_work;
    hb_log("deblock: using Accelerate exact weak path (8-bit planar YUV420)");
    return 0;
}

static void deblock_vimage_close(hb_filter_object_t *filter)
{
    deblock_vimage_private_t *pv = (deblock_vimage_private_t *)filter->private_data;
    if (pv == NULL)
    {
        return;
    }
    if (pv->context_initialized)
    {
        hb_accelerate_filter_deblock_weak8_close(&pv->context);
        pv->context_initialized = 0;
    }
    /* The common private struct is the first member; alias_close frees it. */
    hb_avfilter_alias_close(filter);
}

static int deblock_work(hb_filter_object_t *filter,
                        hb_buffer_t **buf_in, hb_buffer_t **buf_out)
{
    deblock_vimage_private_t *pv = (deblock_vimage_private_t *)filter->private_data;
    hb_buffer_t *in = *buf_in;
    if (in->s.flags & HB_BUF_FLAG_EOF)
    {
        *buf_out = in;
        *buf_in = NULL;
        return HB_FILTER_DONE;
    }

    hb_frame_buffer_mirror_stride(in);
    hb_buffer_t *out = hb_frame_buffer_init(pv->base.output.pix_fmt,
                                            in->f.width, in->f.height);
    if (out == NULL)
    {
        hb_error("deblock: output frame allocation failed");
        return HB_FILTER_FAILED;
    }

    int use_accelerate = pv->use_accelerate && pv->context_initialized;
    for (int plane = 0; plane < 3; plane++)
    {
        int width = in->plane[plane].width;
        int height = in->plane[plane].height;
        int src_stride = in->plane[plane].stride;
        int dst_stride = out->plane[plane].stride;
        if (width != out->plane[plane].width || height != out->plane[plane].height)
        {
            hb_error("deblock: input/output plane geometry mismatch");
            hb_buffer_close(&out);
            return HB_FILTER_FAILED;
        }
        for (int y = 0; y < height; y++)
        {
            memcpy(out->plane[plane].data + (size_t)y * dst_stride,
                   in->plane[plane].data + (size_t)y * src_stride, width);
        }

        if (use_accelerate &&
            hb_accelerate_filter_deblock_weak8_plane(
                &pv->context, out->plane[plane].data, width, height,
                dst_stride) == 0)
        {
            continue;
        }
        if (use_accelerate)
        {
            /* Re-copy in case a future kernel can fail after partial work. */
            for (int y = 0; y < height; y++)
            {
                memcpy(out->plane[plane].data + (size_t)y * dst_stride,
                       in->plane[plane].data + (size_t)y * src_stride, width);
            }
            pv->use_accelerate = 0;
            use_accelerate = 0;
            hb_log("deblock: Accelerate processing failed; using exact CPU fallback");
        }
        if (hb_accelerate_filter_deblock_weak8_plane_scalar(
                out->plane[plane].data, width, height, dst_stride) != 0)
        {
            hb_error("deblock: CPU fallback rejected frame plane geometry");
            hb_buffer_close(&out);
            return HB_FILTER_FAILED;
        }
    }

    hb_buffer_copy_props(out, in);
    *buf_out = out;
    return HB_FILTER_OK;
}
