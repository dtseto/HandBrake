#!/usr/bin/env python3
"""Exact CLI parity/fallback checks for opt-in Deblock Accelerate."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

FRAME_COUNT = 60
ACCEL_MARKER = "deblock: using Accelerate exact weak path"
PRESET_FALLBACK = "deblock: Accelerate currently supports ultralight only; using CPU path"
FORMAT_FALLBACK = "deblock: Accelerate unavailable for this format/platform; using CPU path"


def run(command: list[str], timeout: int = 180) -> subprocess.CompletedProcess:
    return subprocess.run(command, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, timeout=timeout)


def stream_info(ffprobe: str, path: Path) -> tuple[str, int]:
    result = run([ffprobe, "-v", "error", "-count_frames", "-select_streams", "v:0",
                  "-show_entries", "stream=width,height,pix_fmt,nb_read_frames",
                  "-of", "csv=p=0", str(path)], timeout=60)
    if result.returncode:
        raise RuntimeError(result.stdout)
    fields = result.stdout.strip().split(",")
    if len(fields) != 4:
        raise RuntimeError(f"unexpected ffprobe output for {path}: {result.stdout!r}")
    width, height, pix_fmt, frames = fields
    return f"{width},{height},{pix_fmt}", int(frames)


def frame_hashes(ffmpeg: str, path: Path) -> list[str]:
    result = run([ffmpeg, "-hide_banner", "-loglevel", "error", "-i", str(path),
                  "-map", "0:v:0", "-f", "framemd5", "-"], timeout=120)
    if result.returncode:
        raise RuntimeError(result.stdout)
    rows = [line for line in result.stdout.splitlines()
            if line and not line.startswith("#")]
    return [row.rsplit(",", 1)[-1].strip() for row in rows]


def encode(cli: Path, source: Path, output: Path, preset: str,
           accelerated: bool, encoder: str = "x264",
           extra_args: list[str] | None = None) -> subprocess.CompletedProcess:
    command = [str(cli), "--disable-hw-decoding", "-i", str(source), "-o", str(output),
               "-e", encoder, "--encoder-preset", "ultrafast", "-q", "0",
               "-f", "av_mkv", f"--deblock={preset}", "--deblock-tune=medium"]
    if accelerated:
        command.append("--deblock-vimage")
    command.extend(extra_args or [])
    return run(command, timeout=240)


def require(condition: bool, message: str, result: subprocess.CompletedProcess | None = None) -> None:
    if not condition:
        if result is not None:
            print(result.stdout, file=sys.stderr)
        raise AssertionError(message)


def compare_case(cli: Path, ffmpeg: str, ffprobe: str, source: Path,
                 tmp: Path, name: str, expected_info: str, preset: str = "ultralight",
                 fallback_marker: str | None = None, encoder: str = "x264",
                 extra_args: list[str] | None = None) -> None:
    cpu_path = tmp / f"{name}-cpu.mkv"
    accel_path = tmp / f"{name}-accelerate.mkv"
    cpu = encode(cli, source, cpu_path, preset, False, encoder, extra_args)
    require(cpu.returncode == 0, f"CPU {name} encode failed", cpu)
    accelerated = encode(cli, source, accel_path, preset, True, encoder, extra_args)
    require(accelerated.returncode == 0, f"Accelerate-requested {name} encode failed", accelerated)

    if fallback_marker is None:
        require(ACCEL_MARKER in accelerated.stdout,
                f"{name}: accelerated selection marker missing", accelerated)
        require("using CPU path" not in accelerated.stdout,
                f"{name}: unexpectedly fell back to CPU", accelerated)
    else:
        require(fallback_marker in accelerated.stdout,
                f"{name}: expected fallback marker missing", accelerated)
        require(ACCEL_MARKER not in accelerated.stdout,
                f"{name}: unsupported case entered Accelerate path", accelerated)

    for path in (cpu_path, accel_path):
        info, frames = stream_info(ffprobe, path)
        require(info == expected_info,
                f"{name}: output format/geometry {info}, expected {expected_info}")
        require(frames == FRAME_COUNT,
                f"{name}: output has {frames} frames, expected {FRAME_COUNT}")
    cpu_hashes = frame_hashes(ffmpeg, cpu_path)
    accel_hashes = frame_hashes(ffmpeg, accel_path)
    require(len(cpu_hashes) == FRAME_COUNT and len(accel_hashes) == FRAME_COUNT,
            f"{name}: framemd5 decoded an unexpected frame count")
    require(cpu_hashes == accel_hashes,
            f"{name}: CPU and Accelerate decoded frames differ")


def main() -> int:
    if len(sys.argv) != 3:
        print(f"Usage: {Path(sys.argv[0]).name} HANDBRAKE-CLI INPUT.mp4", file=sys.stderr)
        return 2
    cli, source = (Path(arg).resolve() for arg in sys.argv[1:])
    if not cli.is_file() or not source.is_file():
        print("CLI executable and input video must exist", file=sys.stderr)
        return 2
    ffmpeg, ffprobe = shutil.which("ffmpeg"), shutil.which("ffprobe")
    if ffmpeg is None or ffprobe is None:
        print("ffmpeg and ffprobe are required", file=sys.stderr)
        return 2

    help_result = run([str(cli), "--help"], timeout=30)
    require(help_result.returncode == 0 and "--deblock-vimage" in help_result.stdout,
            "HandBrakeCLI help does not advertise --deblock-vimage", help_result)

    with tempfile.TemporaryDirectory(prefix="hb-deblock-vimage-cli-") as directory:
        tmp = Path(directory)
        short_source = tmp / "standard-1080p.mp4"
        make_standard = run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i",
                             str(source), "-t", "2", "-an", "-c:v", "libx264",
                             "-preset", "ultrafast", "-crf", "23", "-pix_fmt", "yuv420p",
                             str(short_source)], timeout=120)
        require(make_standard.returncode == 0, "could not create standard test clip", make_standard)
        compare_case(cli, ffmpeg, ffprobe, short_source, tmp, "standard",
                     "1920,1080,yuv420p")

        padded_source = tmp / "padded-1918x1080.mp4"
        make_padded = run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i",
                           str(source), "-t", "2", "-vf", "scale=1918:1080", "-an",
                           "-c:v", "libx264", "-preset", "ultrafast", "-crf", "23",
                           "-pix_fmt", "yuv420p", str(padded_source)], timeout=120)
        require(make_padded.returncode == 0, "could not create padded-width test clip", make_padded)
        compare_case(cli, ffmpeg, ffprobe, padded_source, tmp, "padded",
                     "1918,1080,yuv420p")
        compare_case(cli, ffmpeg, ffprobe, short_source, tmp, "avfilter-chain-boundaries",
                     "1080,1920,yuv420p",
                     extra_args=["--deinterlace=default", "--rotate=angle=90"])

        compare_case(cli, ffmpeg, ffprobe, short_source, tmp, "unsupported-preset",
                     "1920,1080,yuv420p", preset="light", fallback_marker=PRESET_FALLBACK)

        ten_bit_source = tmp / "source-10bit.mkv"
        make_10bit = run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i",
                          str(short_source), "-vf", "format=yuv420p10le", "-an",
                          "-c:v", "libx265", "-preset", "ultrafast",
                          "-x265-params", "lossless=1", "-pix_fmt", "yuv420p10le",
                          str(ten_bit_source)], timeout=180)
        require(make_10bit.returncode == 0, "could not create 10-bit fallback fixture", make_10bit)
        compare_case(cli, ffmpeg, ffprobe, ten_bit_source, tmp, "unsupported-10bit",
                     "1920,1080,yuv420p10le", fallback_marker=FORMAT_FALLBACK,
                     encoder="x265_10bit")

    print("PASS: exact Deblock parity for 60 standard-width and 60 padded-width frames, "
          "AVFilter chain boundaries, and CPU fallback for unsupported preset/10-bit format")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
