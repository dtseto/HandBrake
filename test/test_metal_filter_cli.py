#!/usr/bin/env python3
#
# Copyright (c) 2003-2026 HandBrake Team
# This file is part of the HandBrake source code.
# It may be used under the terms of the GNU General Public License v2.
# For full terms see COPYING or https://www.gnu.org/licenses/old-licenses/gpl-2.0.html
"""Smoke test for opt-in Metal-filter CLI exposure."""

import subprocess
import sys


cli = sys.argv[1] if len(sys.argv) > 1 else "HandBrakeCLI"
result = subprocess.run([cli, "--help"], check=True, capture_output=True, text=True)
help_text = result.stdout + result.stderr

assert "--lapsharp-metal" in help_text, "missing opt-in Metal Lapsharp flag"
assert "--lapsharp[=string]" in help_text, "existing CPU Lapsharp option disappeared"
assert "--deblock-metal" in help_text, "missing opt-in Metal Deblock flag"
assert "slower than CPU" in help_text, "missing Metal Deblock performance notice"
assert "--hqdn3d-metal" in help_text, "missing opt-in Metal hqdn3d flag"
assert "--nlmeans[=string]" in help_text, "existing CPU NLMeans option disappeared"
assert "--nlmeans-metal" not in help_text, "unsupported Metal NLMeans flag was exposed"
