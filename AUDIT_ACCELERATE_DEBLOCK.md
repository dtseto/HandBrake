# Accelerate Deblock audit

**Date:** 2026-12-12
**Branch:** `vimage-filters`
**Audited implementation commit:** `c855543ff3f4380226da8367bac347ec70bc1d62`
**Scope:** Phase A audit, Phase C release matrix, and Phase D recommendation. No fused NEON, no Lapsharp edits, no GUI edits, no PR/merge.

## Result

**Accelerated Deblock is not exact against CPU on the release benchmark clip.** The existing arithmetic/unit and short CLI parity tests pass, but lossless decoded-frame hashes differ on the 900-frame benchmark clip in all three CPU-vs-Accelerate Deblock-only comparisons. No source fix was made: the task only permits output-preserving inefficiency fixes, and no such fix was both identified and validated after the parity failure.

## Build and test evidence

- Release CLI: `build/xroot/HandBrakeCLI`, Mach-O arm64; HandBrake reports `20261211202906-c855543ff-vimage-filters`.
- Build environment: `CONFIGURATION=release-sandbox`, `EXTERNAL_O=3`, `ARCHS=arm64`; `make -C build -j8` exited 0.
- Benchmark input: H.264, 1920×1080, yuv420p, 30 fps, 900 frames / 30 seconds, 58,029,931 bytes.
- `python3 test/test_deblock_vimage_unit.py`: passed 52,837,845 exhaustive arithmetic cases and standard/padded plane parity. Its synthetic stage-only results varied by pattern: noisy CPU 330.25 fps vs Accelerate/NEON 311.33 fps; smooth CPU 342.35 fps vs Accelerate/NEON 352.49 fps (7-run medians).
- `python3 test/test_deblock_vimage_cli.py build/xroot/HandBrakeCLI /Users/user2/.hermes/cache/scratch/hb-vimage-bench-30s.mp4`: passed its 60 standard-width and 60 padded-width frames, AVFilter-chain-boundary checks, and unsupported-preset/10-bit CPU fallbacks. This short test does not establish parity across the full 900-frame benchmark clip.

## Parity

All benchmark outputs were losslessly encoded with x264 `-q 0`, decoded to per-frame hashes, and checked for 900 frames at 1920×1080 yuv420p.

| Comparison | Frames/pair | Result |
|---|---:|---|
| CPU Deblock only vs Accelerate Deblock only, paired reruns 1–3 | 900 × 3 | Hashes differ in all 3 pairs; first differing frame index 2 in each (zero-based; third frame). |
| Accelerate Lapsharp + CPU Deblock vs Accelerate Lapsharp + Accelerate Deblock, paired reruns 1–3 | 900 × 3 | Hashes differ in all 3 pairs; first differing frame indices 2, 3, 2. |
| CPU all filters vs Accelerate Lapsharp only, original matrix run 1 | 900 | Hash mismatch detected; this changes Lapsharp, outside this Deblock audit. The matrix parity loop stopped at this first mismatch. |

Thus there is **no infinite-PSNR/exact-parity claim** for Accelerate Deblock. The short CLI tests passing does not override the full-clip mismatch. The root cause of this content-dependent CLI mismatch was not isolated during the audit; no formula, threshold, rounding, or pass-order changes were attempted.

## Calls per 1920×1080 yuv420p frame

This backend is labeled Accelerate, but the Deblock kernel makes **zero vImage/vDSP/Accelerate-framework calls**. It uses ARM NEON intrinsics in `hb_accelerate_filter_deblock_weak8_samples`. The counts below are source-level calls/iterations for the selected 8-bit weak filter; the compiler may inline wrapper functions.

| Plane | H bands / sample-helper calls | H sample tuples | V bands | Vertical edges/band | V sample-helper calls | V edge tuples |
|---|---:|---:|---:|---:|---:|---:|
| Y 1920×1080 | 133 | 255,360 | 135 | 239 | 1,080 | 258,120 |
| U 960×540 | 66 | 63,360 | 68 | 119 | 540 | 64,260 |
| V 960×540 | 66 | 63,360 | 68 | 119 | 540 | 64,260 |
| **Total** | **265** | **382,080** | **271** | — | **2,160** | **386,640** |

- `hb_accelerate_filter_deblock_weak8_plane`: 3 calls/frame (Y/U/V).
- `deblock_weak8_horizontal_band`: 265 source-level calls/frame.
- `deblock_weak8_vertical_band`: 271 source-level calls/frame.
- `hb_accelerate_filter_deblock_weak8_samples`: 2,425 calls/frame; 768,720 total four-sample tuples/frame. Each NEON vector iteration handles 8 lanes, followed by a scalar tail where needed.
- CPU reference loop source-level calls for the same geometry: 47,760 `deblockh8_weak` and 48,449 `deblockv8_weak` calls/frame.

## Allocation, copies, and conversions

| Item | Per-frame / lifetime | Size and notes |
|---|---:|---|
| Scratch `a`, `b`, `c`, `d`, `advance` | Once at filter init; freed at close | 5 × 1,920 bytes. |
| `cursor_y` | Once at filter init; freed at close | 239 × `sizeof(int)` = 956 bytes on this arm64 build. Total reusable scratch: **10,556 bytes**. |
| Output frame buffer | One request per input frame | Visible YUV420p payload **3,110,400 bytes**. `hb_buffer_init_internal` adds 64 bytes before pool-class selection; with pooling enabled this fits the 4,194,304-byte class. The pool can reuse buffers; actual malloc/free count depends on pool state and was not inferred from a sample trace. |
| vImage/vDSP temp buffers, textures | None | No such calls/resources in this path. |
| Pixel-format conversions | None | No 8-bit↔float/16-bit or planar/interleaved conversion. |
| Input-to-output copy | 2,160 row `memcpy` source-level calls/frame | Copies 3,110,400 visible bytes/frame (Y/U/V); at least **6,220,800 bytes** of logical read+write traffic. Widths/strides are aligned for this fixture. A failed-kernel fallback can re-copy a plane, but that did not occur in the measured runs. |

The row copy covers the entire image, including non-edge pixels; it is the only full-plane stage. No vImage internal temporary allocation is possible because this implementation does not call vImage.

## Work volume and traffic estimate

The filter uses 8-pixel block spacing and four-sample edge neighborhoods. The CPU and NEON implementations evaluate **768,720 four-sample tuples/frame** for this geometry. The union of geometric edge-neighborhood support is about 1,545,328 Y pixels (74.5%) and 384,816 pixels on each chroma plane (74.2%); this is support area, not a claim that every sample is modified—threshold rejects leave samples unchanged.

Estimated logical data movement (not measured DRAM traffic; cache-line reuse/write allocation and control-array traffic are excluded):

| Path/stage | Estimate per frame |
|---|---:|
| CPU edge reads | About 3,074,880 bytes for four sample reads/tuple; up to another 3,074,880 bytes of writes if every tuple passes. Assumes the writable in-place AVFilter path; a non-writable AVFrame may require an additional plane copy. |
| Accelerate full-plane copy | 6,220,800 read+write bytes. |
| Accelerate horizontal helper | 3,056,640 bytes (four byte reads and four byte stores per tuple). |
| Accelerate vertical gather + scratch helper + scatter | 9,279,360 bytes (24 logical bytes per vertical tuple). |
| **Accelerate subtotal** | **18,556,800 logical bytes/frame**, excluding cursor/advance metadata and cache effects. |

The accelerated path currently performs a full-frame copy in its wrapper, plus scratch gather/scatter for vertical edges. These are source-derived logical estimates, not observed memory-controller counters.

## Threading and dispatch

- No vImage flags, thread pool, tiling API, or per-call framework dispatch are used.
- `deblock_work` processes Y, U, and V sequentially; the two smaller chroma planes are separate plane-kernel calls, not separately dispatched jobs.
- Time Profiler shows one `Deblock` worker thread for the accelerated path and one `AVFilter` worker for CPU Deblock in the captured runs. No parallel per-plane dispatch was observed.

## Release Time Profiler (900 frames; 1 ms sample weights)

These are sampled CPU stack times per frame, not wall-clock timings. The profile can attribute the sample helper but cannot split its internal vector operations into separate difference/mask/candidate/select costs. Sub-millisecond buckets are approximate at the 1 ms sample interval.

| Function/stage | Total sampled time | ms/frame | Interpretation |
|---|---:|---:|---|
| Accelerate `deblock_work` | 4,548 ms | **5.053** | Whole accelerated filter wrapper. |
| Accelerate `deblock_weak8_vertical_band` inclusive | 4,020 ms | 4.467 | Includes sample-helper time. |
| └ vertical-band self time | 3,539 ms | **3.932** | Gather/scatter, cursor/gate bookkeeping, and loop work; not separable further from this trace. |
| `hb_accelerate_filter_deblock_weak8_samples` | 481 ms | **0.534** | Difference, threshold mask, candidate arithmetic, clipping/select combined. |
| Accelerate plane function inclusive | 4,330 ms | 4.811 | Includes vertical bands. Its exclusive remainder is 310 ms / **0.344 ms/frame** (horizontal bands and plane control). |
| `deblock_work` exclusive remainder | 218 ms | **0.242** | Frame-buffer setup, row copy, metadata, and wrapper overhead; Instruments did not separate these reliably. |
| CPU `filter_frame` | 4,576 ms | **5.084** | CPU Deblock filter stage. `deblockh8_weak`: 2,703 ms / **3.003 ms/frame**; `deblockv8_weak`: 1,778 ms / **1.976 ms/frame**; remainder about 0.106 ms/frame. |
| Conversions | 0 | **0** | None in source. |
| Allocation/copy isolated profile samples | Not resolved | — | `hb_frame_buffer_init` accumulated 1 ms over the trace (≈0.001 ms/frame, below useful precision); copy cost is included in wrapper remainder, while exact byte counts come from source. |

The profile attributes only about 0.534 ms/frame to the sample helper; most accelerated time is in the vertical-band wrapper and its gather/scatter/control path. The whole-frame copy exists, but the trace cannot isolate its share from allocation and wrapper overhead. This is insufficient evidence for a fused rewrite while exact parity is failing.

## Phase B disposition

No code changes. Reusable scratch buffers are already allocated once and reused; there are no vImage temporary allocations or format conversions to remove. Removing the frame copy would require changing buffer ownership/writability behavior, and no safe exact-preserving change was demonstrated. The full-clip parity failure is a correctness blocker, not an inefficiency fix; do not alter filter math or pass order under this task.

## Phase C release matrix

Same 900-frame input and settings in all runs; x264 ultrafast, `-q 0`, Matroska, software decode forced. Each scenario ran three times. FPS is **900 / total CLI wall time**, which includes CLI startup/title scan; ms/frame is its reciprocal. This is end-to-end CLI throughput, not encoder-reported throughput. Output dimensions, pixel format, and frame counts were checked for all outputs; sizes below are medians.

| # | Scenario | Median fps | Median ms/frame | Median output bytes | Parity |
|---:|---|---:|---:|---:|---|
| 1 | No filters | 238.44 | 4.19 | 77,196,142 | Baseline |
| 2 | CPU Deblock + CPU HQDN3D + CPU Lapsharp | 37.65 | 26.56 | 77,173,905 | Baseline |
| 3 | Accelerate Lapsharp only + CPU Deblock + CPU HQDN3D | 44.50 | 22.47 | 77,182,821 | Hash mismatch vs #2 in matrix run 1; Lapsharp change, outside this audit. |
| 4 | Accelerate Lapsharp + Accelerate Deblock + CPU HQDN3D | 45.73 | 21.87 | 77,177,940 | Differs from #3 in all 3 paired checks; first mismatch frames 2, 3, 2. |
| 5 | CPU Deblock alone | 137.65 | 7.26 | 77,169,709 | Reference for #6. |
| 6 | Accelerate Deblock alone | 146.34 | 6.83 | 77,167,342 | Differs from #5 in all 3 paired checks; first mismatch frame 2 each time. |

On these medians, #6 is 6.31% faster than #5 (0.431 ms/frame lower), and #4 is 2.76% faster than #3 (0.603 ms/frame lower). Those speed differences do **not** satisfy the keep criterion because both Deblock comparisons fail exact parity. The matrix run completed all 18 encodes and then stopped at the first parity assertion (#2 vs #3); a separate paired rerun supplied the three #3/#4 and #5/#6 parity results above.

## Phase D recommendation

**Recommendation b — leave Deblock on CPU; do not use the Accelerate Deblock opt-in.** This choice is driven by the stronger blocker that the Accelerate output is not exact on the 900-frame clip—not by a lack of measured speed. Keep CPU Deblock as the active path; the Accelerate Deblock code remains opt-in in this branch and should stay disabled until the mismatch is isolated and corrected. Do not build fused edge-only NEON in this task; exactness must be established first.
