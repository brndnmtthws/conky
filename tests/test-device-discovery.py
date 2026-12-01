#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> None:
    conky, linux, nvml = sys.argv[1:]
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    with tempfile.TemporaryDirectory() as directory:
        config = Path(directory) / "conky.conf"
        config.write_text('error("device discovery executed the config")\n')
        result = subprocess.run(
            [conky, "--config", str(config), "--list-devices"],
            check=False,
            capture_output=True,
            env=env,
            text=True,
            timeout=10,
        )

    assert result.returncode == 0, result.stderr
    assert "device discovery executed the config" not in result.stderr
    if linux == "1":
        assert "Linux hwmon:\n" in result.stdout, result.stdout
    if nvml == "1":
        assert "NVIDIA (NVML):\n" in result.stdout, result.stdout
    if linux != "1" and nvml != "1":
        assert "No hardware discovery providers" in result.stdout, result.stdout

    if linux == "1":
        with tempfile.TemporaryDirectory() as directory:
            device = f"drivetemp@/dev/disk/by-id/{Path(directory).name}-unavailable-disk-identifier"
            gpu_text = ""
            expected = "sensor=N/A;bar=;"
            if nvml == "1":
                gpu_text = (
                    "bad-gpu=${nvidia gputemp GPU-invalid};"
                    "gpu=${nvidia gputemp GPU-00000000-0000-0000-0000-000000000000};"
                    "gpu-bar=${nvidiabar gpuutil GPU-invalid};"
                )
                expected += "bad-gpu=N/A;gpu=N/A;gpu-bar=;"
            config = Path(directory) / "conky.conf"
            config.write_text(
                "conky.config = {output_backend = 'console', "
                "out_to_console = true, total_run_times = 1, "
                "console_bar_fill = '=', console_bar_unfill = '-'};\n"
                f"conky.text = [[sensor=${{hwmon {device} temp 1}};"
                f"bar=${{hwmonbar {device} temp 1}};{gpu_text}"
                "control=${membar 1,6};]];\n"
            )
            result = subprocess.run(
                [conky, "--config", str(config)],
                check=False,
                capture_output=True,
                env=env,
                text=True,
                timeout=10,
            )
        assert result.returncode == 0, result.stderr
        assert re.search(
            rf"^{re.escape(expected)}control=[=-]{{6}};$", result.stdout, re.MULTILINE
        ), (result.stdout, result.stderr)


if __name__ == "__main__":
    main()
