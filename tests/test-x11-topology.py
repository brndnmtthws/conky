#!/usr/bin/env python3
"""Exercise a RandR output disappearing and returning on an isolated Xvfb."""

import json
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def main(conky, probe, xrandr):
    display = os.environ.get("CONKY_TEST_X11_DISPLAY")
    if not display:
        return 77
    env = dict(os.environ, DISPLAY=display, XDG_SESSION_TYPE="x11", LC_ALL="C")
    env.pop("WAYLAND_DISPLAY", None)

    def randr(*args):
        return subprocess.check_output([xrandr, *args], env=env, text=True, timeout=3)

    versions = subprocess.run(
        [xrandr, "--version"], env=env, timeout=3, capture_output=True, text=True
    )
    version = re.search(r"Server reports RandR version (\d+)\.(\d+)", versions.stdout)
    if not version or tuple(map(int, version.groups())) < (1, 5):
        return 77

    query = randr("--query")
    root = re.search(r"current (\d+) x (\d+)", query)
    assert root, query
    width, height = map(int, root.groups())
    # This test intentionally changes the only native output of its Xvfb.
    native = re.search(r"^(screen) connected (?:primary )?(\d+x\d+)\+0\+0", query, re.M)
    if native is None:
        return 77
    output, mode = native.groups()
    fb = f"{width}x{height}"
    fallback_width = width // 2
    fallback = "CONKY-TOPOLOGY-FALLBACK"

    def wait_panel(proc, log_path, edge, xid=None):
        deadline = time.monotonic() + 4
        sample = None
        while proc.poll() is None and time.monotonic() < deadline:
            windows = json.loads(subprocess.check_output([probe], env=env, timeout=3))["windows"]
            if len(windows) == 1:
                sample = windows[0]
                x, y = sample["root_x"], sample["root_y"]
                if (
                    sample["text"]
                    and (xid is None or sample["id"] == xid)
                    and x + sample["width"] == edge
                    and sample["strut_partial"][8:10] == [x, x + sample["width"]]
                    and sample["strut_area"] == [x, 0, sample["width"], y + sample["height"]]
                ):
                    return sample["id"]
            time.sleep(0.03)
        raise AssertionError(f"panel not on edge {edge}: {sample}\n{log_path.read_text()}")

    randr("--setmonitor", fallback, f"{fallback_width}/100x{height}/120+0+0", "none")
    try:
        monitors = randr("--listactivemonitors")
        index = re.search(rf"^\s*(\d+):.*\s{output}$", monitors, re.M)
        fallback_index = re.search(rf"^\s*(\d+):.*\s{fallback}$", monitors, re.M)
        if index is None or fallback_index is None:
            return 77

        with tempfile.TemporaryDirectory(prefix="conky-x11-topology-") as directory:
            config = Path(directory) / "conky.lua"
            config.write_text(
                "conky.config = {output_backend='x11', own_window=true, "
                "own_window_type='panel', own_window_title='ConkyReloadTest', "
                "alignment='top_right', gap_x=0, gap_y=8, use_xft=false, "
                "font='fixed', border_inner_margin=0, border_outer_margin=0, "
                "border_width=0, "
                "disable_auto_reload=true, update_interval=4, minimum_width=160, "
                f"xinerama_head={fallback_index[1]}}};\nconky.text = [[Monitor test]];\n"
            )
            log_path = Path(directory) / "conky.log"
            with log_path.open("w") as log:
                proc = subprocess.Popen(
                    [conky, "-c", str(config), "--xinerama-head", index[1]],
                    env=env, stdout=log, stderr=log,
                )
                try:
                    xid = wait_panel(proc, log_path, width)
                    randr("--fb", fb, "--output", output, "--off")
                    assert output not in randr("--listactivemonitors"), query
                    wait_panel(proc, log_path, fallback_width, xid)
                    randr("--fb", fb, "--output", output, "--mode", mode)
                    wait_panel(proc, log_path, width, xid)
                finally:
                    proc.terminate()
                    proc.wait(timeout=3)
    finally:
        randr("--fb", fb, "--output", output, "--mode", mode)
        randr("--delmonitor", fallback)
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
