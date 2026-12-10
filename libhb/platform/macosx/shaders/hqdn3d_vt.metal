/* hqdn3d_vt.metal

   Copyright (c) 2003-2026 HandBrake Team
   This file is part of the HandBrake source code.
   Homepage: <http://handbrake.fr/>.
   It may be used under the terms of the GNU General Public License v2.
   For full terms see COPYING or http://www.gnu.org/licenses/gpl-2.0.html
 */

#include <metal_stdlib>
using namespace metal;

struct HQDN3DParams {
    uint width;
    uint height;
    uint channels;
    uint depth;
    uint shift;
    uint lut_bits;
    uint first_frame;
    uint spatial_offset[2];
    uint temporal_offset[2];
};

static inline uint load_fixed(texture2d<uint, access::read> src,
                              uint x, uint y,
                              constant HQDN3DParams& p)
{
    uint sample = src.read(uint2(x, y)).r >> p.shift;
    uint scale = 1u << (16u - p.depth);
    return (sample << (16u - p.depth)) + ((scale - 1u) >> 1u);
}

static inline uint lowpass(uint previous, uint current,
                           device const short* lut, uint offset,
                           constant HQDN3DParams& p)
{
    int difference = int(previous) - int(current);
    int index = int(256u << p.lut_bits) + (difference >> (8u - p.lut_bits));
    return uint(int(current) + int(lut[offset + uint(index)]));
}

static inline void store_sample(texture2d<uint, access::write> dst,
                                uint x, uint y, uint fixed,
                                constant HQDN3DParams& p)
{
    uint sample = fixed >> (16u - p.depth);
    dst.write(uint4(sample << p.shift, 0, 0, 0), uint2(x, y));
}

kernel void hqdn3d_horizontal(
    texture2d<uint, access::read> src [[texture(0)]],
    device ushort* scratch [[buffer(0)]],
    device const short* lut [[buffer(1)]],
    constant HQDN3DParams& p [[buffer(2)]],
    uint2 gid [[thread_position_in_grid]])
{
    uint row = gid.y;
    if (row >= p.height || p.width == 0) return;
    for (uint channel = 0; channel < p.channels; channel++) {
        uint previous = load_fixed(src, channel, row, p);
        if (row == 0)
            previous = lowpass(previous, previous, lut,
                               p.spatial_offset[channel], p);
        scratch[row * p.width + channel] = ushort(previous);
        for (uint x = channel + p.channels; x < p.width; x += p.channels) {
            uint current = load_fixed(src, x, row, p);
            previous = lowpass(previous, current, lut,
                               p.spatial_offset[channel], p);
            scratch[row * p.width + x] = ushort(previous);
        }
    }
}

kernel void hqdn3d_vertical(
    texture2d<uint, access::read> src [[texture(0)]],
    texture2d<uint, access::write> dst [[texture(1)]],
    device const ushort* scratch [[buffer(0)]],
    device ushort* temporal_state [[buffer(1)]],
    device const short* lut [[buffer(2)]],
    constant HQDN3DParams& p [[buffer(3)]],
    uint2 gid [[thread_position_in_grid]])
{
    uint x = gid.x;
    if (x >= p.width) return;
    uint channel = x % p.channels;
    uint spatial_offset = p.spatial_offset[channel];
    uint temporal_offset = p.temporal_offset[channel];
    uint spatial = 0;
    for (uint y = 0; y < p.height; y++) {
        uint index = y * p.width + x;
        uint horizontal = scratch[index];
        spatial = y == 0 ? horizontal : lowpass(spatial, horizontal, lut,
                                                 spatial_offset, p);
        if (p.first_frame != 0)
            temporal_state[index] = ushort(load_fixed(src, x, y, p));
        uint filtered = lowpass(temporal_state[index], spatial, lut,
                                temporal_offset, p);
        temporal_state[index] = ushort(filtered);
        store_sample(dst, x, y, filtered, p);
    }
}

kernel void hqdn3d_temporal(
    texture2d<uint, access::read> src [[texture(0)]],
    texture2d<uint, access::write> dst [[texture(1)]],
    device ushort* temporal_state [[buffer(0)]],
    device const short* lut [[buffer(1)]],
    constant HQDN3DParams& p [[buffer(2)]],
    uint2 pos [[thread_position_in_grid]])
{
    if (pos.x >= p.width || pos.y >= p.height) return;
    uint index = pos.y * p.width + pos.x;
    uint channel = pos.x % p.channels;
    uint current = load_fixed(src, pos.x, pos.y, p);
    if (p.first_frame != 0)
        temporal_state[index] = ushort(current);
    uint filtered = lowpass(temporal_state[index], current, lut,
                            p.temporal_offset[channel], p);
    temporal_state[index] = ushort(filtered);
    store_sample(dst, pos.x, pos.y, filtered, p);
}
