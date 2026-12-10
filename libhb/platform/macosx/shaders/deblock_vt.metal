/* deblock_vt.metal

   Copyright (c) 2003-2026 HandBrake Team
   This file is part of the HandBrake source code.
   Homepage: <http://handbrake.fr/>.
   It may be used under the terms of the GNU General Public License v2.
   For full terms see COPYING or http://www.gnu.org/licenses/gpl-2.0.html
 */

#include <metal_stdlib>
using namespace metal;

struct DeblockParams {
    uint channels;
    uint block_size;
    uint strong;
    float alpha_threshold;
    float beta_threshold;
    float gamma_threshold;
    float delta_threshold;
};

constexpr sampler nearest(coord::pixel, address::clamp_to_edge, filter::nearest);

static inline float4 sample_axis(texture2d<float, access::sample> tex,
                                 int axis, int tangent, bool vertical)
{
    return vertical ? tex.sample(nearest, float2(axis, tangent)) :
                      tex.sample(nearest, float2(tangent, axis));
}

static inline float4 pack(float4 v, constant DeblockParams& p)
{
    v = saturate(v);
    return p.channels == 1 ? float4(v.x, 0.0f, 0.0f, 1.0f) :
                             float4(v.x, v.y, 0.0f, 1.0f);
}

static inline float4 filter_value(texture2d<float, access::sample> src,
                                  int edge, int tangent, int offset,
                                  bool vertical, float4 original,
                                  constant DeblockParams& p)
{
    if (p.strong) {
        float4 A = sample_axis(src, edge - 3, tangent, vertical);
        float4 B = sample_axis(src, edge - 2, tangent, vertical);
        float4 C = sample_axis(src, edge - 1, tangent, vertical);
        float4 D = sample_axis(src, edge,     tangent, vertical);
        float4 E = sample_axis(src, edge + 1, tangent, vertical);
        float4 F = sample_axis(src, edge + 2, tangent, vertical);
        float4 d = D - C;
        if (any(abs(d) >= p.alpha_threshold) || any(abs(B-C) >= p.beta_threshold) ||
            any(abs(E-F) >= p.gamma_threshold) || any(abs(D-E) >= p.delta_threshold))
            return original;
        switch (offset) {
            case -3: return pack(A + d/8.0f, p);
            case -2: return pack(B + d/4.0f, p);
            case -1: return pack(C + d/2.0f, p);
            case  0: return pack(D - d/2.0f, p);
            case  1: return pack(E - d/4.0f, p);
            case  2: return pack(F - d/8.0f, p);
        }
    } else {
        float4 A = sample_axis(src, edge - 2, tangent, vertical);
        float4 B = sample_axis(src, edge - 1, tangent, vertical);
        float4 C = sample_axis(src, edge,     tangent, vertical);
        float4 D = sample_axis(src, edge + 1, tangent, vertical);
        float4 d = C - B;
        if (any(abs(d) >= p.alpha_threshold) || any(abs(B-A) >= p.beta_threshold) ||
            any(abs(C-D) >= p.gamma_threshold))
            return original;
        switch (offset) {
            case -2: return pack(A + d/8.0f, p);
            case -1: return pack(B + d/2.0f, p);
            case  0: return pack(C - d/2.0f, p);
            case  1: return pack(D - d/8.0f, p);
        }
    }
    return original;
}

static inline void run_deblock(texture2d<float, access::write> dst,
                               texture2d<float, access::sample> src,
                               constant DeblockParams& p,
                               ushort2 pos, bool vertical)
{
    uint coordinate = vertical ? pos.x : pos.y;
    uint tangent = vertical ? pos.y : pos.x;
    uint dimension = vertical ? src.get_width() : src.get_height();
    int radius_after = p.strong ? 2 : 1;
    int radius_before = p.strong ? 3 : 2;
    int edge = int((coordinate / p.block_size) * p.block_size);
    int offset = int(coordinate) - edge;
    if (offset > radius_after) { edge += int(p.block_size); offset -= int(p.block_size); }

    float4 original = sample_axis(src, coordinate, tangent, vertical);
    if (edge <= 0 || offset < -radius_before || offset > radius_after ||
        edge - radius_before < 0 || edge + radius_after >= int(dimension) ||
        (!vertical && edge + int(p.block_size) >= int(dimension))) {
        dst.write(original, pos);
        return;
    }
    dst.write(filter_value(src, edge, tangent, offset, vertical, original, p), pos);
}

kernel void deblock_vertical(texture2d<float, access::write> dst [[texture(0)]],
                             texture2d<float, access::sample> src [[texture(1)]],
                             constant DeblockParams& p [[buffer(0)]],
                             ushort2 pos [[thread_position_in_grid]])
{
    if (pos.x < dst.get_width() && pos.y < dst.get_height())
        run_deblock(dst, src, p, pos, true);
}

kernel void deblock_horizontal(texture2d<float, access::write> dst [[texture(0)]],
                               texture2d<float, access::sample> src [[texture(1)]],
                               constant DeblockParams& p [[buffer(0)]],
                               ushort2 pos [[thread_position_in_grid]])
{
    if (pos.x < dst.get_width() && pos.y < dst.get_height())
        run_deblock(dst, src, p, pos, false);
}
