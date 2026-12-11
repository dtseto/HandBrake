#!/usr/bin/env python3
"""Short HandBrakeCLI integration check for opt-in Lapsharp vImage.

Usage: python3 test/test_lapsharp_vimage_cli.py build/HandBrakeCLI INPUT.mp4
"""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2

    cli = Path(sys.argv[1]).resolve()
    source = Path(sys.argv[2]).resolve()
    if not cli.is_file() or not source.is_file():
        print("CLI executable and input video must exist", file=sys.stderr)
        return 2

    ffmpeg = shutil.which("ffmpeg")
    ffprobe = shutil.which("ffprobe")
    if ffmpeg is None or ffprobe is None:
        print("ffmpeg and ffprobe are required for frame-parity validation", file=sys.stderr)
        return 2

    with tempfile.TemporaryDirectory(prefix="hb-lapsharp-vimage-") as tmp:
        tmp_path = Path(tmp)
        short_source = tmp_path / "short-source.mp4"
        cpu_output = tmp_path / "lapsharp-cpu.mkv"
        vimage_output = tmp_path / "lapsharp-vimage.mkv"
        subprocess.run(
            [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i",
             str(source), "-t", "2", "-an", "-c:v", "libx264",
             "-preset", "ultrafast", "-crf", "23", "-pix_fmt", "yuv420p",
             str(short_source)],
            check=True, timeout=120,
        )

        def encode(output: Path, use_vimage: bool,
                   preset: str = "ultralight",
                   input_source: Path = short_source) -> subprocess.CompletedProcess:
            command = [
                str(cli), "--disable-hw-decoding", "-i", str(input_source),
                "-o", str(output), "-e", "x264", "--encoder-preset",
                "ultrafast", "-q", "0", "-f", "av_mkv",
                f"--lapsharp={preset}",
            ]
            if use_vimage:
                command.append("--lapsharp-vimage")
            return subprocess.run(
                command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, timeout=180,
            )

        cpu_result = encode(cpu_output, False)
        if cpu_result.returncode != 0:
            print(cpu_result.stdout, file=sys.stderr)
            return cpu_result.returncode or 1

        vimage_result = encode(vimage_output, True)
        if vimage_result.returncode != 0:
            print(vimage_result.stdout, file=sys.stderr)
            return vimage_result.returncode or 1
        if "lapsharp: using vImage" not in vimage_result.stdout:
            print("vImage selection marker missing from encode log", file=sys.stderr)
            print(vimage_result.stdout, file=sys.stderr)
            return 1
        fallback_markers = (
            "vImage initialization failed",
            "vImage unavailable for this format/platform",
            "vImage currently supports ultralight only",
            "vImage processing failed",
        )
        if any(marker in vimage_result.stdout for marker in fallback_markers):
            print("vImage path fell back to CPU during encode", file=sys.stderr)
            print(vimage_result.stdout, file=sys.stderr)
            return 1

        def stream_info(path: Path) -> str:
            result = subprocess.run(
                [ffprobe, "-v", "error", "-select_streams", "v:0",
                 "-show_entries", "stream=width,height,pix_fmt", "-of", "csv=p=0",
                 str(path)],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                check=True, timeout=30,
            )
            return result.stdout.strip()

        expected_info = stream_info(short_source)
        if not expected_info.endswith(",yuv420p"):
            print(f"unexpected source pixel format: {expected_info}", file=sys.stderr)
            return 1
        for output in (cpu_output, vimage_output):
            output_info = stream_info(output)
            if output_info != expected_info:
                print(
                    f"output stream differs from source: expected={expected_info}, "
                    f"actual={output_info}",
                    file=sys.stderr,
                )
                return 1

        def frame_hashes(path: Path) -> list[str]:
            result = subprocess.run(
                [ffmpeg, "-hide_banner", "-loglevel", "error", "-i", str(path),
                 "-map", "0:v:0", "-f", "framemd5", "-"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                check=True, timeout=120,
            )
            records = [line for line in result.stdout.splitlines()
                       if line and not line.startswith("#")]
            return [record.rsplit(",", 1)[-1].strip() for record in records]

        cpu_hashes = frame_hashes(cpu_output)
        vimage_hashes = frame_hashes(vimage_output)
        if not cpu_hashes or not vimage_hashes:
            print("standard-width parity check decoded no frames", file=sys.stderr)
            return 1
        first_difference = next(
            (i for i, pair in enumerate(zip(cpu_hashes, vimage_hashes))
             if pair[0] != pair[1]), None
        )
        if len(cpu_hashes) != len(vimage_hashes) or first_difference is not None:
            if first_difference is None:
                first_difference = min(len(cpu_hashes), len(vimage_hashes))
            print(
                f"CPU/vImage decoded frames differ: CPU={len(cpu_hashes)}, "
                f"vImage={len(vimage_hashes)}, first differing frame={first_difference}",
                file=sys.stderr,
            )
            return 1

        padded_source = tmp_path / "padded-source.mp4"
        subprocess.run(
            [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i",
             str(source), "-t", "2", "-vf", "scale=1918:1080", "-an",
             "-c:v", "libx264", "-preset", "ultrafast", "-crf", "23",
             "-pix_fmt", "yuv420p", str(padded_source)],
            check=True, timeout=120,
        )
        padded_cpu = tmp_path / "lapsharp-cpu-padded.mkv"
        padded_vimage = tmp_path / "lapsharp-vimage-padded.mkv"
        padded_cpu_result = encode(padded_cpu, False, input_source=padded_source)
        padded_vimage_result = encode(padded_vimage, True, input_source=padded_source)
        if padded_cpu_result.returncode != 0 or padded_vimage_result.returncode != 0:
            print(padded_cpu_result.stdout, file=sys.stderr)
            print(padded_vimage_result.stdout, file=sys.stderr)
            return 1
        if "lapsharp: using vImage" not in padded_vimage_result.stdout or any(
            marker in padded_vimage_result.stdout for marker in fallback_markers
        ):
            print("padded-width encode did not stay on the vImage path", file=sys.stderr)
            print(padded_vimage_result.stdout, file=sys.stderr)
            return 1
        padded_expected_info = stream_info(padded_source)
        if padded_expected_info != "1918,1080,yuv420p":
            print(f"unexpected padded source geometry: {padded_expected_info}", file=sys.stderr)
            return 1
        for output in (padded_cpu, padded_vimage):
            output_info = stream_info(output)
            if output_info != padded_expected_info:
                print(
                    f"padded output stream differs from source: expected={padded_expected_info}, "
                    f"actual={output_info}",
                    file=sys.stderr,
                )
                return 1
        padded_cpu_hashes = frame_hashes(padded_cpu)
        padded_vimage_hashes = frame_hashes(padded_vimage)
        if (not padded_cpu_hashes or not padded_vimage_hashes or
                len(padded_cpu_hashes) != len(padded_vimage_hashes) or
                padded_cpu_hashes != padded_vimage_hashes):
            print(
                f"CPU/vImage padded-width frames differ: CPU={len(padded_cpu_hashes)}, "
                f"vImage={len(padded_vimage_hashes)}",
                file=sys.stderr,
            )
            return 1

        cpu_light = tmp_path / "lapsharp-cpu-light.mkv"
        fallback_output = tmp_path / "lapsharp-vimage-light-fallback.mkv"
        cpu_light_result = encode(cpu_light, False, "light")
        fallback_result = encode(fallback_output, True, "light")
        if cpu_light_result.returncode != 0 or fallback_result.returncode != 0:
            print(cpu_light_result.stdout, file=sys.stderr)
            print(fallback_result.stdout, file=sys.stderr)
            return 1
        fallback_message = "vImage currently supports ultralight only; using CPU path"
        if fallback_message not in fallback_result.stdout or "using vImage" in fallback_result.stdout:
            print("unsupported preset did not log CPU fallback", file=sys.stderr)
            print(fallback_result.stdout, file=sys.stderr)
            return 1
        cpu_light_info = stream_info(cpu_light)
        fallback_info = stream_info(fallback_output)
        if cpu_light_info != expected_info or fallback_info != expected_info:
            print(
                f"unsupported-preset geometry/format mismatch: expected={expected_info}, "
                f"CPU={cpu_light_info}, fallback={fallback_info}",
                file=sys.stderr,
            )
            return 1
        cpu_light_hashes = frame_hashes(cpu_light)
        fallback_hashes = frame_hashes(fallback_output)
        if (not cpu_light_hashes or not fallback_hashes or
                len(cpu_light_hashes) != len(fallback_hashes) or
                cpu_light_hashes != fallback_hashes):
            print(
                f"unsupported-preset fallback differs from CPU: "
                f"CPU={len(cpu_light_hashes)} frames, fallback={len(fallback_hashes)} frames",
                file=sys.stderr,
            )
            return 1

    print(
        f"PASS: exact vImage parity for {len(cpu_hashes)} standard-width and "
        f"{len(padded_cpu_hashes)} padded-width frames; unsupported preset falls back exactly"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
