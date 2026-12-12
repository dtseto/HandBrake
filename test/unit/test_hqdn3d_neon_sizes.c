#include <stdint.h>
#include <stdio.h>

#include "handbrake/hqdn3d_neon.h"

int main(void)
{
    size_t bytes = 0;

    if (!hb_hqdn3d_neon_buffer_size(1920, 1080, sizeof(uint16_t), &bytes) ||
        bytes != (size_t)1920 * 1080 * sizeof(uint16_t))
    {
        fputs("valid 16-bit frame size was rejected or miscomputed\n", stderr);
        return 1;
    }

    if (!hb_hqdn3d_neon_buffer_size(1920, 1080, sizeof(uint32_t), &bytes) ||
        bytes != (size_t)1920 * 1080 * sizeof(uint32_t))
    {
        fputs("valid 32-bit scratch size was rejected or miscomputed\n", stderr);
        return 1;
    }

    if (hb_hqdn3d_neon_buffer_size(SIZE_MAX, 2, sizeof(uint16_t), &bytes))
    {
        fputs("sample-count overflow was accepted\n", stderr);
        return 1;
    }

    if (hb_hqdn3d_neon_buffer_size(SIZE_MAX / sizeof(uint32_t) + 1, 1,
                                   sizeof(uint32_t), &bytes))
    {
        fputs("byte-count overflow was accepted\n", stderr);
        return 1;
    }

    if (hb_hqdn3d_neon_buffer_size(0, 1, sizeof(uint16_t), &bytes) ||
        hb_hqdn3d_neon_buffer_size(1, 0, sizeof(uint16_t), &bytes) ||
        hb_hqdn3d_neon_buffer_size(1, 1, 0, &bytes) ||
        hb_hqdn3d_neon_buffer_size(1, 1, sizeof(uint16_t), NULL))
    {
        fputs("invalid size arguments were accepted\n", stderr);
        return 1;
    }

    puts("PASS: HQDN3D size arithmetic rejects sample and byte overflow");
    return 0;
}
