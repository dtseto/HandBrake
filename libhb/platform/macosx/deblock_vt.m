/* deblock_vt.m

   Copyright (c) 2003-2026 HandBrake Team
   This file is part of the HandBrake source code
   Homepage: <http://handbrake.fr/>.
   It may be used under the terms of the GNU General Public License v2.
   For full terms see COPYING or http://www.gnu.org/licenses/gpl-2.0.html
 */

#include "handbrake/handbrake.h"
#include "handbrake/internal.h"
#include "cv_utils.h"
#include "metal_utils.h"

extern char hb_deblock_vt_metallib_data[];
extern unsigned int hb_deblock_vt_metallib_len;

typedef struct {
    uint32_t channels;
    uint32_t block_size;
    uint32_t strong;
    float alpha_threshold;
    float beta_threshold;
    float gamma_threshold;
    float delta_threshold;
} deblock_params_t;

struct hb_filter_private_s {
    hb_metal_context_t *mtl;
    const AVPixFmtDescriptor *desc;
    hb_filter_init_t input;
    hb_filter_init_t output;
    deblock_params_t params;
};

static int deblock_vt_init(hb_filter_object_t *filter, hb_filter_init_t *init);
static int deblock_vt_work(hb_filter_object_t *filter,
                           hb_buffer_t **buf_in, hb_buffer_t **buf_out);
static void deblock_vt_close(hb_filter_object_t *filter);

static const char deblock_vt_template[] =
    "strength=^"HB_ALL_REG"$:thresh=^"HB_INT_REG"$:blocksize=^"HB_INT_REG"$:"
    "disable=^"HB_BOOL_REG"$";

hb_filter_object_t hb_filter_deblock_vt = {
    .id = HB_FILTER_DEBLOCK_VT,
    .enforce_order = 1,
    .name = "Deblock (Metal)",
    .short_name = "deblock_vt",
    .settings = NULL,
    .init = deblock_vt_init,
    .work = deblock_vt_work,
    .close = deblock_vt_close,
    .settings_template = deblock_vt_template,
};

static float deblock_threshold_scale(const AVComponentDescriptor *comp)
{
    int storage_bits = ((comp->depth + comp->shift + 7) / 8) * 8;
    uint32_t sample_max = ((1u << comp->depth) - 1u) << comp->shift;
    uint32_t storage_max = (1u << storage_bits) - 1u;
    return (float)sample_max / storage_max;
}

static int deblock_vt_init(hb_filter_object_t *filter, hb_filter_init_t *init)
{
    filter->private_data = calloc(1, sizeof(struct hb_filter_private_s));
    if (filter->private_data == NULL)
        return -1;

    hb_filter_private_t *pv = filter->private_data;
    pv->input = *init;
    pv->output = *init;
    pv->desc = av_pix_fmt_desc_get(init->pix_fmt);

    int block_size = 8;
    int thresh = -1;
    char *strength = NULL;
    hb_dict_extract_int(&block_size, filter->settings, "blocksize");
    hb_dict_extract_int(&thresh, filter->settings, "thresh");
    hb_dict_extract_string(&strength, filter->settings, "strength");

    if (block_size < 4 || block_size > 512 || pv->desc == NULL ||
        pv->desc->nb_components != 3 || pv->desc->log2_chroma_w != 1 ||
        pv->desc->log2_chroma_h != 1 || (pv->desc->flags & AV_PIX_FMT_FLAG_RGB) ||
        (pv->desc->comp[0].depth != 8 && pv->desc->comp[0].depth != 10) ||
        strength == NULL)
    {
        free(strength);
        return -1;
    }
    if (strcasecmp(strength, "strong") && strcasecmp(strength, "weak"))
    {
        free(strength);
        return -1;
    }

    pv->params.channels = 1;
    pv->params.block_size = block_size;
    pv->params.strong = !strcasecmp(strength, "strong");
    free(strength);
    float alpha = thresh > 0 ? thresh * 0.010f : 0.098f;
    float threshold_scale = deblock_threshold_scale(&pv->desc->comp[0]);
    pv->params.alpha_threshold = alpha * threshold_scale;
    pv->params.beta_threshold = (thresh > 0 ? alpha * 0.5f : 0.05f) * threshold_scale;
    pv->params.gamma_threshold = (thresh > 0 ? alpha * 0.5f : 0.05f) * threshold_scale;
    pv->params.delta_threshold = (thresh > 0 ? alpha * 0.5f : 0.05f) * threshold_scale;

    pv->mtl = hb_metal_context_init(hb_deblock_vt_metallib_data,
                                    hb_deblock_vt_metallib_len,
                                    "deblock_vertical", NULL,
                                    sizeof(deblock_params_t),
                                    init->geometry.width, init->geometry.height,
                                    init->pix_fmt, init->color_range);
    if (pv->mtl == NULL ||
        hb_metal_add_pipeline(pv->mtl, "deblock_horizontal", NULL, 1))
    {
        hb_error("deblock_vt: failed to initialize Metal pipelines");
        return -1;
    }
    return 0;
}

static int deblock_dispatch(hb_filter_private_t *pv, id<MTLTexture> dst,
                            id<MTLTexture> src, int channels, int pipeline)
{
    pv->params.channels = channels;
    memcpy(pv->mtl->params_buffer.contents, &pv->params, sizeof(pv->params));
    id<MTLCommandBuffer> command = pv->mtl->queue.commandBuffer;
    id<MTLComputeCommandEncoder> encoder = command.computeCommandEncoder;
    [encoder setTexture:dst atIndex:0];
    [encoder setTexture:src atIndex:1];
    [encoder setBuffer:pv->mtl->params_buffer offset:0 atIndex:0];
    hb_metal_compute_encoder_dispatch(pv->mtl->device,
                                      pv->mtl->pipelines[pipeline], encoder,
                                      dst.width, dst.height);
    [encoder endEncoding];
    [command commit];
    [command waitUntilCompleted];
    return command.status == MTLCommandBufferStatusError ? -1 : 0;
}

static hb_buffer_t *deblock_vt_filter_frame(hb_filter_private_t *pv, hb_buffer_t *in)
{
    CVPixelBufferRef source = hb_cv_get_pixel_buffer(in);
    CVPixelBufferRef middle = NULL;
    CVPixelBufferRef destination = NULL;
    hb_buffer_t *out = NULL;
    if (source == NULL)
        goto fail;

    if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pv->mtl->pool, &middle) != kCVReturnSuccess ||
        CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pv->mtl->pool, &destination) != kCVReturnSuccess)
        goto fail;

    for (int i = 0; i < pv->desc->nb_components; i++)
    {
        const AVComponentDescriptor *comp = &pv->desc->comp[i];
        if (comp->plane < i)
            continue;

        int channels = 0;
        MTLPixelFormat format = hb_metal_pix_fmt_from_component(comp, 0, &channels);
        CVMetalTextureRef src_ref = NULL, mid_ref = NULL, dst_ref = NULL;
        if (format != MTLPixelFormatInvalid)
        {
            src_ref = hb_metal_create_texture_from_pixbuf(pv->mtl->cache, source, i, channels, format);
            mid_ref = hb_metal_create_texture_from_pixbuf(pv->mtl->cache, middle, i, channels, format);
            dst_ref = hb_metal_create_texture_from_pixbuf(pv->mtl->cache, destination, i, channels, format);
        }
        if (src_ref == NULL || mid_ref == NULL || dst_ref == NULL)
        {
            if (src_ref) CFRelease(src_ref);
            if (mid_ref) CFRelease(mid_ref);
            if (dst_ref) CFRelease(dst_ref);
            goto fail;
        }
        id<MTLTexture> src_texture = CVMetalTextureGetTexture(src_ref);
        id<MTLTexture> mid_texture = CVMetalTextureGetTexture(mid_ref);
        id<MTLTexture> dst_texture = CVMetalTextureGetTexture(dst_ref);
        int result = deblock_dispatch(pv, mid_texture, src_texture, channels, 0);
        if (result == 0)
            result = deblock_dispatch(pv, dst_texture, mid_texture, channels, 1);
        CFRelease(src_ref);
        CFRelease(mid_ref);
        CFRelease(dst_ref);
        if (result != 0)
            goto fail;
    }

    CVBufferPropagateAttachments(source, destination);
    out = hb_buffer_wrapper_init();
    if (out == NULL)
        goto fail;
    out->storage_type = COREMEDIA;
    out->storage = destination;
    destination = NULL;
    out->f.width = pv->output.geometry.width;
    out->f.height = pv->output.geometry.height;
    out->f.fmt = pv->output.pix_fmt;
    out->f.color_prim = pv->output.color_prim;
    out->f.color_transfer = pv->output.color_transfer;
    out->f.color_matrix = pv->output.color_matrix;
    out->f.color_range = pv->output.color_range;
    out->f.chroma_location = pv->output.chroma_location;
    hb_buffer_copy_props(out, in);
    goto done;

fail:
    hb_buffer_close(&out);
done:
    if (middle) CVPixelBufferRelease(middle);
    if (destination) CVPixelBufferRelease(destination);
    return out;
}

static int deblock_vt_work(hb_filter_object_t *filter,
                           hb_buffer_t **buf_in, hb_buffer_t **buf_out)
{
    hb_buffer_t *in = *buf_in;
    if (in->s.flags & HB_BUF_FLAG_EOF)
    {
        *buf_out = in;
        *buf_in = NULL;
        return HB_FILTER_DONE;
    }
    @autoreleasepool
    {
        *buf_out = deblock_vt_filter_frame(filter->private_data, in);
    }
    return *buf_out == NULL ? HB_FILTER_FAILED : HB_FILTER_OK;
}

static void deblock_vt_close(hb_filter_object_t *filter)
{
    hb_filter_private_t *pv = filter->private_data;
    if (pv == NULL)
        return;
    hb_metal_context_close(&pv->mtl);
    free(pv);
    filter->private_data = NULL;
}
