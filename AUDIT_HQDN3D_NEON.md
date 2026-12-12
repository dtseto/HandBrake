# Spatial HQDN3D critical-path audit and validation

**Base:** `vimage-filters` at `b205101005116550c3d7cc188a52e7ed12f17d38`

**Working branch:** `hqdn3d-neon` (isolated worktree; original dirty worktree untouched)

**Implementation status:** experimental and opt-in; CPU remains default/fallback. The macOS Filters UI exposes the backend through an HQDN3D checkbox, and an arm64 Release app was built locally. No PR or upstream merge.

## Decision summary

The exact H/V candidate passed full 900-frame lossless parity and the exhaustive 8-bit LUT-index test. After adding checked allocation-size arithmetic, the latest three-run Release retest measured **1.447×** HQDN3D-alone speedup (17.552 vs 12.134 ms/frame median) and **19.15%** lower wall time for the matched accelerated Lapsharp+Deblock+HQDN3D chain (22.175 vs 17.929 ms/frame median). An earlier comparison against the accelerated Lapsharp+Deblock configuration with HQDN3D omitted measured 19.707 vs 11.116 ms/frame; that is a different workload, not the like-for-like replacement gate. The implementation remains experimental and opt-in; CPU/default behavior is unchanged.

The proxy gate before implementation passed: Phase B's 2.179× isolated speed ratio projected 22.03% end-to-end gain versus the current full chain with CPU HQDN3D. That projection is not measured throughput and does not supersede the explicit comparisons above.

## 1. Source algorithm and state

The active path is HandBrake's own `libhb/denoise.c`; it does not call FFmpeg's HQDN3D AVFilter at runtime. The filter is configured for planar 4:2:0 8-bit in the accelerated path. Ultralight per-plane spatial/temporal strengths are Y `1/1`, Cb `0.7/2`, Cr `0.7/2`.

Input samples are promoted by `LOAD` into a 16-bit fixed-point-like domain. Spatial/temporal LUT entries are signed `int16_t`; persistent horizontal/vertical `line_ant` and temporal `frame_ant` state are `uint16_t`. The local `pixel_ant`, `tmp`, and return value of `hqdn3d_lowpass_mul` are `uint32_t`/`unsigned int`. H/V intermediates must therefore remain full-width through the matching T/output calculation; narrowing is only at the original persistent-state assignments. `STORE` shifts by `16-depth`; there is no additional clamp or intermediate 8-bit requantization.

For 8–14-bit input `LUT_BITS=4`, each of six LUTs has `512 << 4 = 8,192` `int16_t` entries (16 KiB). The lookup index is `d=(prev-curr) >> 4`; legal 8-bit promoted-state indices are −4,096…4,095. The table pointer is shifted by `256 << 4`. Coefficients use the source's `gamma=log(0.25)/log(1-min(dist25,252)/255-0.00001)` and `lrint(pow(simil,gamma)*256*f)` construction. The implementation preserves the LUT itself; no formula approximation replaces it.

Actual scalar order: the first row initializes `line_ant` using horizontal lowpass (including the x=0 self-pair). On later rows, x=0 starts from the raw sample; for each x, the loop updates V from `line_ant[x]` and the current horizontal value, advances the H recurrence to x+1, then updates T/output at x. Final x performs V then T without advancing H. H/V/T can be split into H→V→T passes byte-identically only if the source's boundaries, per-step order, `uint32_t` locals, and `uint16_t` state narrowing are preserved. The proof is induction over x for H, y for V, and frame number for T; the production path and full-chain tests below exercise that split.

## 2. Dependency graph and work/span

For 1920×1080 Y plus 960×540 Cb/Cr: Y has 2,073,600 samples; each chroma plane has 518,400; total is 3,110,400 samples/frame. Exact lowpass call counts from the source loop are H `w*h-h+1`, V `(h-1)*w`, T `w*h` per plane.

| Step | Work T1 LUT updates/frame | DAG span T∞ after separation | Serial fraction | Independent chains |
|---|---:|---:|---:|---|
| H | 3,108,243 | 1,920 | 0.06177% | 2,160 rows across planes |
| V | 3,106,560 | 1,080 | 0.03477% | 3,840 columns across planes |
| T | 3,110,400 | 1/frame (900 ordered updates per pixel across the clip) | 0.0000322% per-frame | 3,110,400 pixels within a frame |
| H+V+T | **9,325,203** | **3,001** with H→V→T barriers and planes parallel | **0.03218%** | Step-specific chains above |

The original schedule has one HQDN3D worker, so its scheduled span is essentially its work. If planes are kept sequential, the separated-pass longest path is about 6,003 updates. The host has 8 CPUs; practical worker count is capped at 8 before contention with other pipeline work. NEON is 128-bit: the exact 32-bit arithmetic uses four lanes per vector. The candidate groups eight independent H rows or V columns as two 4-lane vectors; scalar LUT gathers remain. H is a left-to-right chain per row; V is a top-to-bottom chain per column; T pixels are independent within a frame but ordered across frames. The implemented candidate parallelizes H rows and V columns only; T remains scalar/single-worker.

Idealized equal-cost Amdahl ceilings, not timing predictions, use `S(P)=1/(f+(1-f)/P)`:

| Step | 4 NEON lanes only (P=4) | 8 threads only (P=8) | Both (P=32) | T1/T∞ |
|---|---:|---:|---:|---:|
| H | 3.993× | 7.966× | 31.399× | 1,618.9× |
| V | 3.996× | 7.981× | 31.659× | 2,876.4× |
| T | 4.000×* | 8.000×* | 32.000×* | 3,110,400× |
| H+V+T | 3.996× | 7.982× | 31.684× | 3,107.4× |

`*` Hypothetical parallel resources applied uniformly; the candidate does not SIMD/thread T. These upper bounds ignore scalar LUT gathers, dispatch/barriers, uneven plane sizes, cache behavior, and pipeline contention.

## 3. Pipeline position and memory

The filter callback is sequential over Y/Cb/Cr and one worker; other filter workers can overlap through bounded FIFO queues (capacity 4, wake threshold 3). Existing signposts measured HQDN3D plane callback service Y 17.822, Cb 3.612, Cr 3.663 ms/frame in one capture; the median sum across three valid captures was 24.746 ms/frame. This is elapsed callback service, not sampled CPU. Prior sampled CPU attribution was H/V/T 1.437/2.628/3.643 ms/frame with 59% unassigned loop/store/control; it is not used as a wall-time split. The profile supports HQDN3D being near the critical path, but exact decode/filter/encode overlap, queue occupancy/waits, and encoder-feed wait were not captured; no stronger pipeline regime claim is made.

`line_ant` is contiguous across x and reused row-to-row; `frame_ant` is packed row-major; input/output row strides are byte strides. V updates contiguous state and does **not** have Deblock's vertical gather/scatter trap. H's eight row streams are strided, with no general NEON gather; scalar table gathers remain. For 8-bit 4:2:0, temporal state is 6,220,800 B total; a packed H and V `uint32_t` scratch plane each adds 12,441,600 B (11.87 MiB), 23.73 MiB combined. Candidate traffic and scratch allocation are included in CLI wall benchmarks; the isolated microbenchmark excludes one-time LUT/pool startup and measures per-call dispatch separately.

## 4. Candidate microbenchmarks

The corrected harness used the natural-content 1080p fixture, persistent state across 120 frames, `uint16_t` persistent state and `uint32_t` locals/intermediates. Reference/candidate order alternated; every visible output byte and padding sentinel was checked. Three-run finalist medians below include candidate loops and per-frame dispatch/barriers; one-time allocation/LUT setup is outside. Times are ms/frame. The no-op pool-dispatch cost was measured separately.

| Candidate | H | V | T | Total | Speedup vs scalar | Dispatch/frame | Projected wall gain* |
|---|---:|---:|---:|---:|---:|---:|---:|
| Scalar split passes | 13.179 | 2.893 | 3.571 | 19.650 | 0.765× | — | −12.50% |
| Scalar lockstep rows ×8 | 4.212 | 3.031 | 3.746 | 10.996 | 1.455× | — | 12.73% |
| NEON H+V serial | 5.946 | 2.856 | 3.692 | 12.541 | 1.246× | — | 8.03% |
| Plane-parallel, 3 workers | 9.189 | 2.101 | 2.177 | 13.475 | 1.179× | 0.1321 ms | 6.19% |
| H-row/V-column bands, 4 workers | 3.590 | 1.769 | 3.885 | 9.250 | 1.767× | 0.0828 ms | 17.68% |
| H-row/V-column bands, 8 workers | 3.123 | 2.301 | 3.970 | 9.448 | 1.782× | 0.0956 ms | 17.87% |
| NEON H/V + bands, 4 workers | 2.248 | 1.683 | 4.013 | 8.014 | 2.121× | 0.1038 ms | 21.52% |
| **NEON H/V + bands, 8 workers** | **1.820** | **1.938** | **3.891** | **7.619** | **2.179×** | **0.0838 ms** | **22.03%** |

`*` Screening proxy from the established full-HQ vs no-HQ ablation: `T_new = 26.228 − 10.680 + 10.680/S`. For the winner this predicts 20.450 ms/frame and 22.03% gain vs the full chain with CPU HQDN3D. It is not measured end-to-end performance. The exact 8–14-bit LUT is 16 KiB, exceeding NEON `tbl`'s 64-byte table group; `tbl` is inapplicable. Vectorized index arithmetic plus exact scalar LUT lookup wins; the scalar serial NEON candidate fails the 1.3× gate, while bands + NEON clear the projection gate.

An exhaustive LUT-domain test compared the shared production/harness helper against scalar lookup for all six tables, `d=-4096..4095`: **49,152/49,152 lookups passed**. Standard 1920×1080 and padded-stride harness runs passed. Production also passed a 1918×1080 (non-8-aligned width) encode parity test.

## 5. Implementation and exactness gates

Branch `hqdn3d-neon` contains an opt-in `--hqdn3d-neon` route, guarded to supported ARM NEON + 8-bit planar 4:2:0 input; unsupported depth/format, unavailable NEON, invalid/overflowing allocation sizes, or scratch allocation failure uses the original CPU path. Eight persistent HandBrake taskset workers process H row bands and V column bands; T stays in the original scalar path. CPU remains default. The shared exact NEON and checked-size helpers are in `libhb/handbrake/hqdn3d_neon.h`.

- The `./configure --arch arm64 --disable-xcode --launch-jobs=8 --launch` wrapper exited 2 after the nested x265 target completed. A subsequent `make -C build -j8` linked the native arm64 CLI with `-O3 -g0`; the final incremental make after checked-size changes returned 0. The focused C size-arithmetic test and CLI smoke passed; the 900-frame smoke log showed NEON selected.
- Final-code HQDN3D-alone parity: CPU vs opt-in, x265 `lossless=1`, software decode, raw YUV; **900/900 frames byte-identical**, 2,799,360,000 decoded bytes, SHA-256 `0f98923e8021de1ff8e92a48add75941156fa98b2267320817f128cb57bd2100` for both.
- Final-code full-chain parity with Deblock NEON + Lapsharp vImage: CPU HQDN3D vs opt-in HQDN3D, x265 `lossless=1`; **900/900 frames byte-identical**, 2,799,360,000 decoded bytes, SHA-256 `0a52136deae0abb1b1cb2523ec790a62d23b02536d235b7247200f5ea495aa54` for both.
- Mixed-spatial edge case (`y-spatial=1`, `cb/cr-spatial=0`, temporal strengths `1/2/2`): Y used NEON while the zero-spatial chroma planes used CPU temporal-only; x265 `lossless=1`, software decode; **900/900 frames byte-identical**, 2,799,360,000 decoded bytes, SHA-256 `79a0679d3368a7811820b9ac73fdf29e9c944463a4d1587c2efd5451d32fc211` for both.
- Non-vector-aligned 1918×1080, 60 frames: CPU vs opt-in lossless raw YUV byte-identical.
- 10-bit fixture: opt-in requested, explicit log `NEON path unsupported or unavailable; using CPU fallback`; successful 60-frame output. Software decode verified.
- All release rows had exit 0, 900 output frames, zero dropped frames, software decode, and VideoToolbox H.265 encoder verified in logs.

No mismatch was observed, so H/V/T mismatch isolation was not needed. The previous x264 QP0 hashes were not used as parity evidence.

## 6. Release wall benchmarks

900-frame fixture, Release HandBrakeCLI, VT H.265 CQ60, software decode. The first three cases below are the original matrix; the next four are the earlier shared-helper retest; the last four are three alternating-order post-allocation-guard retests. `wall fps = 900 / elapsed wall seconds`; HandBrake-reported fps is separately listed. Medians:

| Case | Median wall ms/frame | Wall fps | HandBrake-reported fps | Meaning |
|---|---:|---:|---:|---|
| No filters | 10.548 | 94.81 | 115.43 | Baseline |
| CPU all-three | 32.299 | 30.96 | 33.36 | CPU Deblock + HQDN3D + Lapsharp |
| Accelerated L+D, no HQDN3D | 11.116 | 89.96 | 101.73 | Strict L+D-only baseline |
| Accelerated L+D + CPU HQDN3D | 24.795 | 40.33 | 43.26 | Like-for-like HQ replacement baseline |
| Accelerated L+D + opt-in HQDN3D | 19.707 | 50.74 | 55.39 | Final-code retest |
| HQDN3D alone, CPU | 18.892 | 52.93 | 57.00 | Earlier final-code retest |
| HQDN3D alone, opt-in | 13.512 | 74.01 | 81.71 | Earlier final-code retest |
| HQDN3D alone, CPU (post-guard) | 17.552 | 56.97 | 62.24 | Latest three-run median |
| HQDN3D alone, opt-in (post-guard) | 12.134 | 82.42 | 91.90 | Latest three-run median |
| Accelerated L+D + CPU HQDN3D (post-guard) | 22.175 | 45.10 | 49.11 | Matched replacement baseline |
| Accelerated L+D + opt-in HQDN3D (post-guard) | 17.929 | 55.77 | 61.32 | Latest three-run median |

The latest post-guard standalone speedup is **17.552/12.134 = 1.447×**, clearing the 1.3× gate. The matched three-filter replacement gain is `(22.175−17.929)/22.175 = 19.15%`, clearing 10%. The literal no-HQ comparison remains a different workload: adding HQDN3D necessarily adds work, so it is not treated as the combined replacement gate. The code is still experimental and unmerged; CPU remains default, with both workload comparisons disclosed.

The next measured end-to-end ceiling after the replacement is the L+D-only 11.116 ms/frame configuration, close to the no-filter 10.548 ms/frame. There is no post-optimization stage trace proving which remaining stage gates throughput, so no decode/encoder bottleneck attribution is made.

## 7. Artifacts and remaining limitation

Supporting results and logs are in `/Users/user2/.hermes/cache/scratch/hqdn3d-neon/`, including `release_final_hqdn3d_acceptance_20261212.json`, `parity_final_checked_20261212.json`, `fullchain_parity_final_checked_20261212.json`, and `mixed_spatial_cpu_neon_parity_20261212.json`. The macOS Release app built successfully for arm64 using a command-line `OTHER_LDFLAGS` Accelerate-framework override; the project file was not changed. The XCTest target's focused model round-trip remains unexecuted because the test target has stale API/header compile failures. The branch is experimental and unmerged; the downloadable test build is not a public/notarized release.
