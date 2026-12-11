#!/usr/bin/env python3
"""Build and run exhaustive Apple-Silicon Deblock SIMD arithmetic tests."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main() -> int:
    if len(sys.argv) not in (1, 2):
        print("Usage: test_deblock_vimage_unit.py [INPUT.mp4]", file=sys.stderr)
        return 2
    source = Path(sys.argv[1]).resolve() if len(sys.argv) == 2 else None
    if source is not None and not source.is_file():
        print("input video must exist", file=sys.stderr)
        return 2
    if sys.platform != "darwin":
        print("SKIP: Deblock SIMD arithmetic test requires Apple Silicon macOS")
        return 0
    machine_result = subprocess.run(
        ["/usr/bin/arch", "-arm64", "/usr/bin/uname", "-m"],
        capture_output=True, text=True,
    )
    if machine_result.returncode != 0 or machine_result.stdout.strip() != "arm64":
        print("SKIP: Deblock SIMD arithmetic test requires Apple Silicon macOS")
        return 0

    repo = Path(__file__).resolve().parents[1]
    clang = shutil.which("clang")
    if clang is None:
        print("clang is required", file=sys.stderr)
        return 2

    with tempfile.TemporaryDirectory(prefix="hb-deblock-vimage-unit-") as tmp:
        executable = Path(tmp) / "deblock_vimage_arithmetic"
        command = [
            clang, "-std=c11", "-O3", "-arch", "arm64",
            "-I", str(repo / "libhb"),
            str(repo / "test/unit/deblock_vimage_arithmetic.c"),
            str(repo / "libhb/accelerate_filter.c"),
            "-framework", "Accelerate", "-o", str(executable),
        ]
        build = subprocess.run(command, capture_output=True, text=True)
        if build.returncode != 0:
            print(build.stdout, file=sys.stderr)
            print(build.stderr, file=sys.stderr)
            return build.returncode

        arguments = ["/usr/bin/arch", "-arm64", str(executable)]
        if source is not None:
            ffmpeg, ffprobe = shutil.which("ffmpeg"), shutil.which("ffprobe")
            if ffmpeg is None or ffprobe is None:
                print("ffmpeg and ffprobe are required for fixture benchmarking", file=sys.stderr)
                return 2
            probe = subprocess.run(
                [ffprobe, "-v", "error", "-select_streams", "v:0",
                 "-show_entries", "stream=width,height,pix_fmt", "-of", "csv=p=0",
                 str(source)], capture_output=True, text=True,
            )
            if probe.returncode != 0:
                print(probe.stderr, file=sys.stderr)
                return probe.returncode
            fields = probe.stdout.strip().split(",")
            if len(fields) != 3 or fields[2] != "yuv420p":
                print(f"fixture must be 8-bit yuv420p; found {probe.stdout.strip()!r}",
                      file=sys.stderr)
                return 2
            width, height = int(fields[0]), int(fields[1])
            raw = Path(tmp) / "fixture-60frames.yuv"
            decode = subprocess.run(
                [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i", str(source),
                 "-map", "0:v:0", "-frames:v", "60", "-pix_fmt", "yuv420p",
                 "-f", "rawvideo", str(raw)], capture_output=True, text=True, timeout=120,
            )
            if decode.returncode != 0:
                print(decode.stderr, file=sys.stderr)
                return decode.returncode
            chroma_width, chroma_height = (width + 1) // 2, (height + 1) // 2
            frame_bytes = width * height + 2 * chroma_width * chroma_height
            if raw.stat().st_size != 60 * frame_bytes:
                print(f"expected 60 raw frames, got {raw.stat().st_size} bytes", file=sys.stderr)
                return 1
            arguments.extend([str(raw), str(width), str(height)])

        result = subprocess.run(
            arguments, capture_output=True, text=True, timeout=300,
        )
        if result.stdout:
            print(result.stdout, end="")
        if result.returncode != 0 and result.stderr:
            print(result.stderr, file=sys.stderr, end="")
        return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
