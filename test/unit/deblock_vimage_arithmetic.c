/*
 * Exact arithmetic tests for the opt-in 8-bit weak Deblock lane kernel.
 * Copyright (c) 2003-2026 HandBrake Team
 * This file is part of the HandBrake source code and is available under GPL-2.0.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../libhb/accelerate_filter.h"

#define LANES 8
#define CAPACITY 32

static uint8_t clip8(int value)
{
    if (value < 0) return 0;
    if (value > 255) return 255;
    return (uint8_t)value;
}

static void reference(uint8_t a, uint8_t b, uint8_t c, uint8_t d,
                      uint8_t *oa, uint8_t *ob, uint8_t *oc, uint8_t *od)
{
    int delta = (int)c - (int)b;
    if (abs(delta) >= 51 || abs((int)b - (int)a) >= 25 ||
        abs((int)c - (int)d) >= 25)
    {
        *oa = a; *ob = b; *oc = c; *od = d;
        return;
    }

    /* C signed integer division truncates toward zero, as FFmpeg does. */
    *oa = clip8((int)a + delta / 8);
    *ob = clip8((int)b + delta / 2);
    *oc = clip8((int)c - delta / 2);
    *od = clip8((int)d - delta / 8);
}

static uint8_t in_a[CAPACITY], in_b[CAPACITY], in_c[CAPACITY], in_d[CAPACITY];
static uint8_t exp_a[CAPACITY], exp_b[CAPACITY], exp_c[CAPACITY], exp_d[CAPACITY];
static uint8_t out_a[CAPACITY], out_b[CAPACITY], out_c[CAPACITY], out_d[CAPACITY];
static uint8_t ip_a[CAPACITY], ip_b[CAPACITY], ip_c[CAPACITY], ip_d[CAPACITY];
static size_t used;
static uint64_t cases_checked;

static int flush_batch(void)
{
    if (used == 0) return 0;

    if (hb_accelerate_filter_deblock_weak8_samples(
            in_a, in_b, in_c, in_d, out_a, out_b, out_c, out_d, used) != 0)
    {
        fprintf(stderr, "out-of-place SIMD helper failed for %zu lanes\n", used);
        return 1;
    }
    for (size_t i = 0; i < used; i++)
    {
        if (out_a[i] != exp_a[i] || out_b[i] != exp_b[i] ||
            out_c[i] != exp_c[i] || out_d[i] != exp_d[i])
        {
            fprintf(stderr,
                    "out-of-place mismatch at case %llu lane %zu: "
                    "in=%u,%u,%u,%u got=%u,%u,%u,%u expected=%u,%u,%u,%u\n",
                    (unsigned long long)cases_checked, i,
                    in_a[i], in_b[i], in_c[i], in_d[i],
                    out_a[i], out_b[i], out_c[i], out_d[i],
                    exp_a[i], exp_b[i], exp_c[i], exp_d[i]);
            return 1;
        }
    }

    memcpy(ip_a, in_a, used); memcpy(ip_b, in_b, used);
    memcpy(ip_c, in_c, used); memcpy(ip_d, in_d, used);
    if (hb_accelerate_filter_deblock_weak8_samples(
            ip_a, ip_b, ip_c, ip_d, ip_a, ip_b, ip_c, ip_d, used) != 0)
    {
        fprintf(stderr, "in-place SIMD helper failed for %zu lanes\n", used);
        return 1;
    }
    for (size_t i = 0; i < used; i++)
    {
        if (ip_a[i] != exp_a[i] || ip_b[i] != exp_b[i] ||
            ip_c[i] != exp_c[i] || ip_d[i] != exp_d[i])
        {
            fprintf(stderr, "in-place mismatch at case %llu lane %zu\n",
                    (unsigned long long)cases_checked, i);
            return 1;
        }
    }
    cases_checked += used;
    used = 0;
    return 0;
}

static int add_case(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    size_t i = used++;
    in_a[i] = a; in_b[i] = b; in_c[i] = c; in_d[i] = d;
    reference(a, b, c, d, &exp_a[i], &exp_b[i], &exp_c[i], &exp_d[i]);
    return used == LANES ? flush_batch() : 0;
}

static int test_tails(void)
{
    for (size_t count = 1; count < LANES * 3 + 2; count++)
    {
        for (size_t i = 0; i < count; i++)
        {
            in_a[i] = (uint8_t)(i * 37 + count * 11);
            in_b[i] = (uint8_t)(i * 53 + count * 7);
            in_c[i] = (uint8_t)(i * 29 + count * 17);
            in_d[i] = (uint8_t)(i * 19 + count * 23);
            reference(in_a[i], in_b[i], in_c[i], in_d[i],
                      &exp_a[i], &exp_b[i], &exp_c[i], &exp_d[i]);
        }
        used = count;
        if (flush_batch()) return 1;
    }
    return 0;
}

static void cpu_deblockh(uint8_t *dst, int stride, int block)
{
    for (int x = 0; x < block; x++)
    {
        uint8_t *p = dst + x;
        uint8_t oa, ob, oc, od;
        reference(p[-2 * stride], p[-stride], p[0], p[stride],
                  &oa, &ob, &oc, &od);
        p[-2 * stride] = oa; p[-stride] = ob; p[0] = oc; p[stride] = od;
    }
}

static void cpu_deblockv(uint8_t *dst, int stride, int block)
{
    for (int y = 0; y < block; y++)
    {
        int delta = (int)dst[0] - (int)dst[-1];
        if (abs(delta) >= 51 || abs((int)dst[-1] - (int)dst[-2]) >= 25 ||
            abs((int)dst[0] - (int)dst[1]) >= 25)
        {
            /* Preserve the pinned FFmpeg weak-kernel continue semantics. */
            continue;
        }
        uint8_t oa, ob, oc, od;
        reference(dst[-2], dst[-1], dst[0], dst[1], &oa, &ob, &oc, &od);
        dst[-2] = oa; dst[-1] = ob; dst[0] = oc; dst[1] = od;
        dst += stride;
    }
}

static void cpu_deblock_plane(uint8_t *data, int width, int height, int stride)
{
    const int block = 8;
    for (int x = block; x < width; x += block)
        cpu_deblockv(data + x, stride, height < block ? height : block);

    int y;
    for (y = block; y < height - block; y += block)
    {
        uint8_t *dst = data + (size_t)y * stride;
        int count = width < block ? width : block;
        cpu_deblockh(dst, stride, count);
        for (int x = block; x < width; x += block)
        {
            count = width - x < block ? width - x : block;
            cpu_deblockh(dst + x, stride, count);
            count = height - y < block ? height - y : block;
            cpu_deblockv(dst + x, stride, count);
        }
    }

    uint8_t *dst = data + (size_t)y * stride;
    int count = height - y < block ? height - y : block;
    for (int x = block; x < width; x += block)
        cpu_deblockv(dst + x, stride, count);
}

static int test_plane(int width, int height, int stride, int pattern,
                      hb_accelerate_filter_deblock_context_t *context)
{
    size_t bytes = (size_t)stride * height;
    uint8_t *base = malloc(bytes), *cpu = malloc(bytes),
            *accelerated = malloc(bytes), *scalar = malloc(bytes);
    if (base == NULL || cpu == NULL || accelerated == NULL || scalar == NULL)
    {
        fprintf(stderr, "plane-test allocation failed\n");
        free(base); free(cpu); free(accelerated); free(scalar);
        return 1;
    }
    uint32_t state = 0x7f4a7c15u + (uint32_t)width * 31u + (uint32_t)pattern;
    memset(base, 0xa5, bytes);
    for (int y = 0; y < height; y++)
    {
        for (int x = 0; x < width; x++)
        {
            if (pattern == 0)
            {
                state ^= state << 13; state ^= state >> 17; state ^= state << 5;
                base[(size_t)y * stride + x] = (uint8_t)state;
            }
            else
            {
                base[(size_t)y * stride + x] = (uint8_t)(x + y + pattern * 3);
            }
        }
    }
    memcpy(cpu, base, bytes);
    memcpy(accelerated, base, bytes);
    memcpy(scalar, base, bytes);
    cpu_deblock_plane(cpu, width, height, stride);
    if (hb_accelerate_filter_deblock_weak8_plane(
            context, accelerated, width, height, stride) != 0)
    {
        fprintf(stderr, "accelerated plane rejected %dx%d stride %d\n",
                width, height, stride);
        free(base); free(cpu); free(accelerated); free(scalar);
        return 1;
    }
    if (hb_accelerate_filter_deblock_weak8_plane_scalar(
            scalar, width, height, stride) != 0)
    {
        fprintf(stderr, "scalar fallback rejected %dx%d stride %d\n",
                width, height, stride);
        free(base); free(cpu); free(accelerated); free(scalar);
        return 1;
    }
    if (memcmp(cpu, accelerated, bytes) != 0 || memcmp(cpu, scalar, bytes) != 0)
    {
        size_t i = 0;
        while (i < bytes && cpu[i] == accelerated[i]) i++;
        fprintf(stderr,
                "plane parity mismatch for %dx%d stride %d pattern %d at byte %zu: CPU=%u SIMD=%u scalar=%u\n",
                width, height, stride, pattern, i,
                i < bytes ? cpu[i] : 0, i < bytes ? accelerated[i] : 0,
                i < bytes ? scalar[i] : 0);
        free(base); free(cpu); free(accelerated); free(scalar);
        return 1;
    }
    free(base); free(cpu); free(accelerated); free(scalar);
    return 0;
}

static int benchmark_stage(hb_accelerate_filter_deblock_context_t *context)
{
    typedef struct
    {
        int width, height, stride;
        uint8_t *base, *cpu, *accelerated;
    } bench_plane_t;
    bench_plane_t planes[3] = {
        {1920, 1080, 1920, NULL, NULL, NULL},
        {960, 540, 976, NULL, NULL, NULL},
        {960, 540, 976, NULL, NULL, NULL},
    };
    const int repeats = 7;
    int failed = 0;

    for (int p = 0; p < 3; p++)
    {
        size_t bytes = (size_t)planes[p].stride * planes[p].height;
        planes[p].base = malloc(bytes);
        planes[p].cpu = malloc(bytes);
        planes[p].accelerated = malloc(bytes);
        if (planes[p].base == NULL || planes[p].cpu == NULL ||
            planes[p].accelerated == NULL)
        {
            failed = 1;
            goto done;
        }
    }

    for (int pattern = 0; pattern < 2 && !failed; pattern++)
    {
        for (int p = 0; p < 3; p++)
        {
            bench_plane_t *plane = &planes[p];
            memset(plane->base, 0xa5, (size_t)plane->stride * plane->height);
            uint32_t state = 0xa341316cu + (uint32_t)p * 911u + (uint32_t)pattern;
            for (int y = 0; y < plane->height; y++)
            {
                for (int x = 0; x < plane->width; x++)
                {
                    uint8_t value;
                    if (pattern == 0)
                    {
                        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
                        value = (uint8_t)state;
                    }
                    else
                    {
                        value = (uint8_t)(x + y + 17 * p);
                    }
                    plane->base[(size_t)y * plane->stride + x] = value;
                }
            }
        }

        double cpu_seconds[repeats], accelerated_seconds[repeats];
        for (int r = 0; r < repeats; r++)
        {
            for (int p = 0; p < 3; p++)
                memcpy(planes[p].cpu, planes[p].base,
                       (size_t)planes[p].stride * planes[p].height);
            clock_t start = clock();
            for (int p = 0; p < 3; p++)
                cpu_deblock_plane(planes[p].cpu, planes[p].width,
                                  planes[p].height, planes[p].stride);
            cpu_seconds[r] = (double)(clock() - start) / CLOCKS_PER_SEC;

            for (int p = 0; p < 3; p++)
                memcpy(planes[p].accelerated, planes[p].base,
                       (size_t)planes[p].stride * planes[p].height);
            start = clock();
            for (int p = 0; p < 3; p++)
            {
                if (hb_accelerate_filter_deblock_weak8_plane(
                        context, planes[p].accelerated, planes[p].width,
                        planes[p].height, planes[p].stride) != 0)
                {
                    failed = 1;
                    break;
                }
            }
            accelerated_seconds[r] =
                (double)(clock() - start) / CLOCKS_PER_SEC;
            for (int p = 0; p < 3 && !failed; p++)
            {
                if (memcmp(planes[p].cpu, planes[p].accelerated,
                           (size_t)planes[p].stride * planes[p].height) != 0)
                {
                    fprintf(stderr, "stage benchmark found output mismatch\n");
                    failed = 1;
                }
            }
            if (failed) break;
        }
        if (!failed)
        {
            for (int i = 0; i < repeats; i++)
            {
                for (int j = i + 1; j < repeats; j++)
                {
                    if (cpu_seconds[j] < cpu_seconds[i])
                    {
                        double t = cpu_seconds[i]; cpu_seconds[i] = cpu_seconds[j]; cpu_seconds[j] = t;
                    }
                    if (accelerated_seconds[j] < accelerated_seconds[i])
                    {
                        double t = accelerated_seconds[i];
                        accelerated_seconds[i] = accelerated_seconds[j];
                        accelerated_seconds[j] = t;
                    }
                }
            }
            printf("Stage-only 1080p YUV420 %s: CPU reference %.2f fps, "
                   "Accelerate/NEON %.2f fps (median of %d)\n",
                   pattern == 0 ? "noise" : "smooth", 1.0 / cpu_seconds[repeats / 2],
                   1.0 / accelerated_seconds[repeats / 2], repeats);
        }
    }

done:
    for (int p = 0; p < 3; p++)
    {
        free(planes[p].base);
        free(planes[p].cpu);
        free(planes[p].accelerated);
    }
    return failed;
}

static int test_planes(void)
{
    hb_accelerate_filter_deblock_context_t context = {0};
    if (hb_accelerate_filter_deblock_weak8_init(&context, 1920) != 0)
    {
        fprintf(stderr, "accelerated plane context initialization failed\n");
        return 1;
    }
    const int cases[][3] = {
        {1920, 1080, 1920}, {1918, 1080, 1920},
        {960, 540, 976}, {959, 540, 960}, {1919, 1079, 1936},
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]) && !failed; i++)
    {
        for (int pattern = 0; pattern < 2 && !failed; pattern++)
            failed = test_plane(cases[i][0], cases[i][1], cases[i][2],
                                pattern, &context);
    }
    if (!failed) failed = benchmark_stage(&context);
    hb_accelerate_filter_deblock_weak8_close(&context);
    return failed;
}

static int test_raw_fixture(const char *path, int width, int height)
{
    if (path == NULL || width <= 0 || height < 16 ||
        (size_t)width > SIZE_MAX / (size_t)height)
        return 2;
    size_t y_size = (size_t)width * height;
    size_t chroma_width = ((size_t)width + 1) / 2;
    size_t chroma_height = ((size_t)height + 1) / 2;
    if (chroma_width > SIZE_MAX / chroma_height)
        return 2;
    size_t chroma_size = chroma_width * chroma_height;
    if (chroma_size > (SIZE_MAX - y_size) / 2)
        return 2;
    size_t frame_size = y_size + 2 * chroma_size;

    FILE *input = fopen(path, "rb");
    uint8_t *raw = malloc(frame_size), *cpu = malloc(frame_size);
    uint8_t *accelerated = malloc(frame_size);
    hb_accelerate_filter_deblock_context_t context = {0};
    if (input == NULL || raw == NULL || cpu == NULL || accelerated == NULL ||
        hb_accelerate_filter_deblock_weak8_init(&context, width) != 0)
    {
        fprintf(stderr, "fixture-stage benchmark initialization failed\n");
        if (input != NULL) fclose(input);
        free(raw); free(cpu); free(accelerated);
        hb_accelerate_filter_deblock_weak8_close(&context);
        return 1;
    }

    size_t frames = 0;
    double cpu_seconds = 0.0, accelerated_seconds = 0.0;
    for (;;)
    {
        size_t got = fread(raw, 1, frame_size, input);
        if (got == 0 && feof(input)) break;
        if (got != frame_size)
        {
            fprintf(stderr, "fixture raw frame is truncated at frame %zu\n", frames);
            fclose(input); free(raw); free(cpu); free(accelerated);
            hb_accelerate_filter_deblock_weak8_close(&context);
            return 1;
        }
        memcpy(cpu, raw, frame_size);
        clock_t start = clock();
        cpu_deblock_plane(cpu, width, height, width);
        cpu_deblock_plane(cpu + y_size, (int)chroma_width,
                          (int)chroma_height, (int)chroma_width);
        cpu_deblock_plane(cpu + y_size + chroma_size, (int)chroma_width,
                          (int)chroma_height, (int)chroma_width);
        cpu_seconds += (double)(clock() - start) / CLOCKS_PER_SEC;

        memcpy(accelerated, raw, frame_size);
        start = clock();
        int result = hb_accelerate_filter_deblock_weak8_plane(
            &context, accelerated, width, height, width);
        if (result == 0)
            result = hb_accelerate_filter_deblock_weak8_plane(
                &context, accelerated + y_size, (int)chroma_width,
                (int)chroma_height, (int)chroma_width);
        if (result == 0)
            result = hb_accelerate_filter_deblock_weak8_plane(
                &context, accelerated + y_size + chroma_size,
                (int)chroma_width, (int)chroma_height, (int)chroma_width);
        accelerated_seconds += (double)(clock() - start) / CLOCKS_PER_SEC;
        if (result != 0 || memcmp(cpu, accelerated, frame_size) != 0)
        {
            fprintf(stderr, "fixture CPU/Accelerate mismatch at frame %zu\n", frames);
            fclose(input); free(raw); free(cpu); free(accelerated);
            hb_accelerate_filter_deblock_weak8_close(&context);
            return 1;
        }
        frames++;
    }
    fclose(input);
    free(raw); free(cpu); free(accelerated);
    hb_accelerate_filter_deblock_weak8_close(&context);
    if (frames == 0 || cpu_seconds <= 0 || accelerated_seconds <= 0)
    {
        fprintf(stderr, "fixture-stage benchmark had no measurable frames\n");
        return 1;
    }
    printf("Fixture stage-only %dx%d (%zu frames): CPU reference %.2f fps, "
           "Accelerate/NEON %.2f fps; exact parity\n",
           width, height, frames, frames / cpu_seconds,
           frames / accelerated_seconds);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 1 && argc != 4)
    {
        fprintf(stderr, "usage: %s [RAW_YUV420P WIDTH HEIGHT]\n", argv[0]);
        return 2;
    }
    /* Exhaust every tuple that passes all three strict weak-filter gates. */
    for (int b = 0; b <= 255; b++)
    {
        int c_min = b - 50 < 0 ? 0 : b - 50;
        int c_max = b + 50 > 255 ? 255 : b + 50;
        int a_min = b - 24 < 0 ? 0 : b - 24;
        int a_max = b + 24 > 255 ? 255 : b + 24;
        for (int c = c_min; c <= c_max; c++)
        {
            int d_min = c - 24 < 0 ? 0 : c - 24;
            int d_max = c + 24 > 255 ? 255 : c + 24;
            for (int a = a_min; a <= a_max; a++)
            {
                for (int d = d_min; d <= d_max; d++)
                {
                    if (add_case((uint8_t)a, (uint8_t)b,
                                 (uint8_t)c, (uint8_t)d)) return 1;
                }
            }
        }
    }

    /* Exhaust each threshold-pair domain while holding the other gates open. */
    for (int x = 0; x <= 255; x++)
    {
        for (int y = 0; y <= 255; y++)
        {
            if (abs(x - y) >= 51 &&
                add_case((uint8_t)y, (uint8_t)y, (uint8_t)x, (uint8_t)x)) return 1;
            if (abs(x - y) >= 25 &&
                add_case((uint8_t)x, (uint8_t)y, (uint8_t)y, (uint8_t)y)) return 1;
            if (abs(x - y) >= 25 &&
                add_case((uint8_t)x, (uint8_t)x, (uint8_t)x, (uint8_t)y)) return 1;
        }
    }
    if (flush_batch() || test_tails() || test_planes()) return 1;
    if (argc == 4)
    {
        int width = atoi(argv[2]);
        int height = atoi(argv[3]);
        int result = test_raw_fixture(argv[1], width, height);
        if (result != 0) return result;
    }

    printf("PASS: exact weak-Deblock arithmetic for %llu exhaustive cases; "
           "standard/padded plane parity and stage benchmark passed\n",
           (unsigned long long)cases_checked);
    return 0;
}
