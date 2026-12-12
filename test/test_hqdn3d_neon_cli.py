#!/usr/bin/env python3
"""Smoke-test the opt-in HQDN3D backend and its runtime selection."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def run_size_tests() -> bool:
    root = Path(__file__).resolve().parent.parent
    source = Path(__file__).resolve().parent / "unit" / "test_hqdn3d_neon_sizes.c"
    compiler = shutil.which("clang") or shutil.which("cc")
    if compiler is None:
        print("FAIL: no C compiler found for HQDN3D size tests", file=sys.stderr)
        return False
    with tempfile.TemporaryDirectory(prefix="hqdn3d-size-test-") as temp_dir:
        executable = Path(temp_dir) / "test_hqdn3d_neon_sizes"
        compile_result = subprocess.run(
            [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-I", str(root / "libhb"), str(source), "-o", str(executable)],
            capture_output=True, text=True, check=False,
        )
        if compile_result.returncode != 0:
            print(compile_result.stdout + compile_result.stderr, file=sys.stderr)
            print("FAIL: HQDN3D size test did not compile", file=sys.stderr)
            return False
        test_result = subprocess.run(
            [str(executable)], capture_output=True, text=True, check=False,
        )
        if test_result.returncode != 0:
            print(test_result.stdout + test_result.stderr, file=sys.stderr)
            print("FAIL: HQDN3D size arithmetic test failed", file=sys.stderr)
            return False
        print(test_result.stdout, end="")
    return True


def main() -> int:
    if len(sys.argv) not in (2, 3):
        print(f"usage: {sys.argv[0]} /path/to/HandBrakeCLI [fixture.mp4]", file=sys.stderr)
        return 2
    if not run_size_tests():
        return 1
    cli = sys.argv[1]
    help_result = subprocess.run([cli, "--help"], capture_output=True, text=True, check=False)
    help_output = help_result.stdout + help_result.stderr
    if help_result.returncode != 0 or "--hqdn3d-neon" not in help_output:
        print("FAIL: --hqdn3d-neon is missing from HandBrakeCLI help", file=sys.stderr)
        return 1
    print("PASS: --hqdn3d-neon is documented in HandBrakeCLI help")

    if len(sys.argv) == 3:
        fixture = Path(sys.argv[2]).resolve()
        with tempfile.TemporaryDirectory(prefix="hqdn3d-neon-") as temp_dir:
            output = Path(temp_dir) / "smoke.mkv"
            command = [
                cli, "-i", str(fixture), "-o", str(output), "-f", "av_mkv",
                "-e", "x265", "-q", "28", "--encoder-preset", "ultrafast",
                "-a", "none", "--disable-hw-decoding", "--hqdn3d=ultralight",
                "--hqdn3d-neon", "--stop-at", "duration:2",
            ]
            result = subprocess.run(command, capture_output=True, text=True, timeout=300, check=False)
            log = result.stdout + result.stderr
            if result.returncode != 0 or not output.is_file() or output.stat().st_size == 0:
                print(log, file=sys.stderr)
                print("FAIL: opt-in encode did not complete", file=sys.stderr)
                return 1
            if '"HardwareDecode": 0' not in log or "Denoise (hqdn3d)" not in log:
                print(log, file=sys.stderr)
                print("FAIL: smoke encode did not verify software decode and HQDN3D selection", file=sys.stderr)
                return 1
            selected = "experimental exact NEON path enabled" in log
            fallback = "NEON path unsupported or unavailable; using CPU fallback" in log
            arm_binary = False
            if sys.platform == "darwin":
                arch_result = subprocess.run(
                    ["/usr/bin/lipo", "-archs", str(Path(cli).resolve())],
                    capture_output=True, text=True, check=False,
                )
                arm_binary = arch_result.returncode == 0 and any(
                    arch.startswith("arm") for arch in arch_result.stdout.split()
                )
            if (arm_binary and not selected) or not (selected or fallback):
                print(log, file=sys.stderr)
                print("FAIL: expected NEON selection on ARM or an explicit CPU-fallback log", file=sys.stderr)
                return 1
            print("PASS: opt-in encode completed; " + ("NEON path selected" if selected else "CPU fallback selected"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
