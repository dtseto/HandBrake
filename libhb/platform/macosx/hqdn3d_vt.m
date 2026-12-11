/* hqdn3d_vt.m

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

#include <math.h>

extern char hb_hqdn3d_vt_metallib_data[];
extern unsigned int hb_hqdn3d_vt_metallib_len;

#define HQ_LUT_BITS 4
#define HQ_LUT_SIZE (512 << HQ_LUT_BITS)
#define HQ_LUT_COUNT 6

struct hqdn3d_metal_params_s {
    uint32_t width;
    uint32_t height;
    uint32_t channels;
    uint32_t depth;
    uint32_t shift;
    uint32_t lut_bits;
    uint32_t first_frame;
    uint32_t spatial_offset[2];
    uint32_t temporal_offset[2];
    uint32_t spatial_enabled[2];
};
typedef struct hqdn3d_metal_params_s hqdn3d_metal_params_t;

struct hb_filter_private_s {
    hb_metal_context_t *mtl;
    const AVPixFmtDescriptor *desc;
    hb_filter_init_t input;
    hb_filter_init_t output;
    id<MTLBuffer> lut_buffer;
    id<MTLBuffer> scratch[2];
    id<MTLBuffer> temporal[2];
    size_t buffer_length[2];
    int initialized;
};

static int hqdn3d_vt_init(hb_filter_object_t *filter, hb_filter_init_t *init);
static int hqdn3d_vt_work(hb_filter_object_t *filter,
                          hb_buffer_t **buf_in, hb_buffer_t **buf_out);
static void hqdn3d_vt_close(hb_filter_object_t *filter);

static const char hqdn3d_vt_template[] =
    "y-spatial=^"HB_FLOAT_REG"$:cb-spatial=^"HB_FLOAT_REG"$:"
    "cr-spatial=^"HB_FLOAT_REG"$:y-temporal=^"HB_FLOAT_REG"$:"
    "cb-temporal=^"HB_FLOAT_REG"$:cr-temporal=^"HB_FLOAT_REG"$";

hb_filter_object_t hb_filter_hqdn3d_vt = {
    .id = HB_FILTER_HQDN3D_VT,
    .enforce_order = 1,
    .name = "Denoise (hqdn3d Metal)",
    .short_name = "hqdn3d_vt",
    .settings = NULL,
    .init = hqdn3d_vt_init,
    .work = hqdn3d_vt_work,
    .close = hqdn3d_vt_close,
    .settings_template = hqdn3d_vt_template,
};

static void precalc_coef(int16_t *coef, double strength)
{
    double gamma = log(0.25) / log(1.0 - FFMIN(strength, 252.0) / 255.0 - 0.00001);
    for (int i = -(256 << HQ_LUT_BITS); i < (256 << HQ_LUT_BITS); i++)
    {
        double f = (i * (1 << (9 - HQ_LUT_BITS)) + (1 << (8 - HQ_LUT_BITS)) - 1) / 512.0;
        double similar = FFMAX(0, 1.0 - fabs(f) / 255.0);
        coef[(256 << HQ_LUT_BITS) + i] = lrint(pow(similar, gamma) * 256.0 * f);
    }
    coef[0] = !!strength;
}

static int hqdn3d_vt_init(hb_filter_object_t *filter, hb_filter_init_t *init)
{
    hb_filter_private_t *pv = calloc(1, sizeof(*pv));
    if (pv == NULL)
        return -1;
    filter->private_data = pv;
    pv->input = pv->output = *init;
    pv->desc = av_pix_fmt_desc_get(init->pix_fmt);
    if (pv->desc == NULL || pv->desc->nb_components != 3 ||
        pv->desc->log2_chroma_w != 1 || pv->desc->log2_chroma_h != 1 ||
        (pv->desc->comp[0].depth != 8 && pv->desc->comp[0].depth != 10))
        return -1;

    double spatial[3], temporal[3];
    if (!hb_dict_extract_double(&spatial[0], filter->settings, "y-spatial"))
        spatial[0] = 4.0;
    if (!hb_dict_extract_double(&spatial[1], filter->settings, "cb-spatial"))
        spatial[1] = 3.0 * spatial[0] / 4.0;
    if (!hb_dict_extract_double(&spatial[2], filter->settings, "cr-spatial"))
        spatial[2] = spatial[1];
    if (!hb_dict_extract_double(&temporal[0], filter->settings, "y-temporal"))
        temporal[0] = 6.0 * spatial[0] / 4.0;
    if (!hb_dict_extract_double(&temporal[1], filter->settings, "cb-temporal"))
        temporal[1] = spatial[0] != 0.0 ? temporal[0] * spatial[1] / spatial[0] : 0.0;
    if (!hb_dict_extract_double(&temporal[2], filter->settings, "cr-temporal"))
        temporal[2] = temporal[1];

    for (int i = 0; i < 3; i++)
    {
        if (!isfinite(spatial[i]) || spatial[i] < 0.0 ||
            !isfinite(temporal[i]) || temporal[i] < 0.0)
        {
            hb_error("hqdn3d_vt: invalid spatial or temporal strength");
            return -1;
        }
    }

    int16_t *lut = calloc(HQ_LUT_COUNT * HQ_LUT_SIZE, sizeof(*lut));
    if (lut == NULL)
        return -1;
    precalc_coef(lut + 0 * HQ_LUT_SIZE, spatial[0]);
    precalc_coef(lut + 1 * HQ_LUT_SIZE, temporal[0]);
    precalc_coef(lut + 2 * HQ_LUT_SIZE, spatial[1]);
    precalc_coef(lut + 3 * HQ_LUT_SIZE, temporal[1]);
    precalc_coef(lut + 4 * HQ_LUT_SIZE, spatial[2]);
    precalc_coef(lut + 5 * HQ_LUT_SIZE, temporal[2]);

    pv->mtl = hb_metal_context_init(hb_hqdn3d_vt_metallib_data,
                                    hb_hqdn3d_vt_metallib_len,
                                    "hqdn3d_horizontal", NULL,
                                    sizeof(hqdn3d_metal_params_t),
                                    init->geometry.width, init->geometry.height,
                                    init->pix_fmt, init->color_range);
    if (pv->mtl == NULL ||
        hb_metal_add_pipeline(pv->mtl, "hqdn3d_vertical", NULL, 1) ||
        hb_metal_add_pipeline(pv->mtl, "hqdn3d_temporal", NULL, 2))
    {
        free(lut);
        hb_error("hqdn3d_vt: failed to initialize Metal pipelines");
        return -1;
    }

    pv->lut_buffer = [pv->mtl->device newBufferWithBytes:lut
                                                  length:HQ_LUT_COUNT * HQ_LUT_SIZE * sizeof(*lut)
                                                 options:MTLResourceStorageModeShared];
    free(lut);
    if (pv->lut_buffer == nil)
        return -1;

    for (int plane = 0; plane < 2; plane++)
    {
        size_t width = plane == 0 ? init->geometry.width : AV_CEIL_RSHIFT(init->geometry.width, 1) * 2;
        size_t height = plane == 0 ? init->geometry.height : AV_CEIL_RSHIFT(init->geometry.height, 1);
        pv->buffer_length[plane] = width * height * sizeof(uint16_t);
        pv->scratch[plane] = [pv->mtl->device newBufferWithLength:pv->buffer_length[plane]
                                                           options:MTLResourceStorageModeShared];
        pv->temporal[plane] = [pv->mtl->device newBufferWithLength:pv->buffer_length[plane]
                                                            options:MTLResourceStorageModeShared];
        if (pv->scratch[plane] == nil || pv->temporal[plane] == nil)
            return -1;
    }
    return 0;
}

static int hqdn3d_dispatch(hb_filter_private_t *pv, CVPixelBufferRef source,
                           CVPixelBufferRef destination, int plane)
{
    const AVComponentDescriptor *comp = &pv->desc->comp[plane == 0 ? 0 : 1];
    int channels = 0;
    MTLPixelFormat format = hb_metal_pix_fmt_from_component(comp, 1, &channels);
    if (format == MTLPixelFormatInvalid || channels < 1 || channels > 2)
        return -1;

    CVMetalTextureRef src_ref = hb_metal_create_texture_from_pixbuf(pv->mtl->cache, source,
                                                                     plane, channels, format);
    CVMetalTextureRef dst_ref = hb_metal_create_texture_from_pixbuf(pv->mtl->cache, destination,
                                                                     plane, channels, format);
    if (src_ref == NULL || dst_ref == NULL)
    {
        if (src_ref) CFRelease(src_ref);
        if (dst_ref) CFRelease(dst_ref);
        return -1;
    }

    id<MTLTexture> src = CVMetalTextureGetTexture(src_ref);
    id<MTLTexture> dst = CVMetalTextureGetTexture(dst_ref);
    uint32_t width = (uint32_t)src.width;
    uint32_t height = (uint32_t)src.height;
    if ((size_t)width * height * sizeof(uint16_t) > pv->buffer_length[plane])
    {
        CFRelease(src_ref);
        CFRelease(dst_ref);
        return -1;
    }

    hqdn3d_metal_params_t params = {0};
    params.width = width;
    params.height = height;
    params.channels = channels;
    params.depth = comp->depth;
    params.shift = comp->shift;
    params.lut_bits = HQ_LUT_BITS;
    params.first_frame = !pv->initialized;
    params.spatial_offset[0] = plane == 0 ? 0 : 2 * HQ_LUT_SIZE;
    params.spatial_offset[1] = plane == 0 ? 0 : 4 * HQ_LUT_SIZE;
    params.temporal_offset[0] = plane == 0 ? HQ_LUT_SIZE : 3 * HQ_LUT_SIZE;
    params.temporal_offset[1] = plane == 0 ? HQ_LUT_SIZE : 5 * HQ_LUT_SIZE;

    id<MTLCommandBuffer> command = pv->mtl->queue.commandBuffer;
    id<MTLComputeCommandEncoder> encoder = command.computeCommandEncoder;
    BOOL spatial_enabled = YES;
    if (plane == 0)
    {
        spatial_enabled = ((int16_t *)pv->lut_buffer.contents)[0] != 0;
    }
    else
    {
        int16_t *lut = pv->lut_buffer.contents;
        spatial_enabled = lut[2 * HQ_LUT_SIZE] != 0 || lut[4 * HQ_LUT_SIZE] != 0;
    }
    if (spatial_enabled)
    {
        [encoder setTexture:src atIndex:0];
        [encoder setBuffer:pv->scratch[plane] offset:0 atIndex:0];
        [encoder setBuffer:pv->lut_buffer offset:0 atIndex:1];
        [encoder setBytes:&params length:sizeof(params) atIndex:2];
        hb_metal_compute_encoder_dispatch_fixed_threadgroup_size(pv->mtl->device,
                                                                 pv->mtl->pipelines[0], encoder,
                                                                 1, height, 1, 64);
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
        [encoder setTexture:src atIndex:0];
        [encoder setTexture:dst atIndex:1];
        [encoder setBuffer:pv->scratch[plane] offset:0 atIndex:0];
        [encoder setBuffer:pv->temporal[plane] offset:0 atIndex:1];
        [encoder setBuffer:pv->lut_buffer offset:0 atIndex:2];
        [encoder setBytes:&params length:sizeof(params) atIndex:3];
        hb_metal_compute_encoder_dispatch_fixed_threadgroup_size(pv->mtl->device,
                                                                 pv->mtl->pipelines[1], encoder,
                                                                 width, 1, 64, 1);
    }
    else
    {
        [encoder setTexture:src atIndex:0];
        [encoder setTexture:dst atIndex:1];
        [encoder setBuffer:pv->temporal[plane] offset:0 atIndex:0];
        [encoder setBuffer:pv->lut_buffer offset:0 atIndex:1];
        [encoder setBytes:&params length:sizeof(params) atIndex:2];
        hb_metal_compute_encoder_dispatch(pv->mtl->device, pv->mtl->pipelines[2], encoder,
                                          width, height);
    }
    [encoder endEncoding];
    [command commit];
    [command waitUntilCompleted];
    CFRelease(src_ref);
    CFRelease(dst_ref);
    return command.status == MTLCommandBufferStatusError ? -1 : 0;
}

static hb_buffer_t *hqdn3d_vt_filter_frame(hb_filter_private_t *pv, hb_buffer_t *in)
{
    CVPixelBufferRef source = hb_cv_get_pixel_buffer(in);
    CVPixelBufferRef destination = NULL;
    if (source == NULL ||
        CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pv->mtl->pool, &destination) != kCVReturnSuccess)
        return NULL;

    if (hqdn3d_dispatch(pv, source, destination, 0) != 0 ||
        hqdn3d_dispatch(pv, source, destination, 1) != 0)
    {
        CVPixelBufferRelease(destination);
        return NULL;
    }
    pv->initialized = 1;
    CVBufferPropagateAttachments(source, destination);

    hb_buffer_t *out = hb_buffer_wrapper_init();
    if (out == NULL)
    {
        CVPixelBufferRelease(destination);
        return NULL;
    }
    out->storage_type = COREMEDIA;
    out->storage = destination;
    out->f.width = pv->output.geometry.width;
    out->f.height = pv->output.geometry.height;
    out->f.fmt = pv->output.pix_fmt;
    out->f.color_prim = pv->output.color_prim;
    out->f.color_transfer = pv->output.color_transfer;
    out->f.color_matrix = pv->output.color_matrix;
    out->f.color_range = pv->output.color_range;
    out->f.chroma_location = pv->output.chroma_location;
    hb_buffer_copy_props(out, in);
    return out;
}

static int hqdn3d_vt_work(hb_filter_object_t *filter,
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
        *buf_out = hqdn3d_vt_filter_frame(filter->private_data, in);
    }
    return *buf_out == NULL ? HB_FILTER_FAILED : HB_FILTER_OK;
}

static void hqdn3d_vt_close(hb_filter_object_t *filter)
{
    hb_filter_private_t *pv = filter->private_data;
    if (pv == NULL)
        return;
    hb_metal_context_close(&pv->mtl);
    [pv->lut_buffer release];
    [pv->scratch[0] release];
    [pv->scratch[1] release];
    [pv->temporal[0] release];
    [pv->temporal[1] release];
    free(pv);
    filter->private_data = NULL;
}
