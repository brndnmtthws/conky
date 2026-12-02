#!/usr/bin/env python3
"""Exercise a layer widget on a private Sway compositor with mixed scales."""

import json
import math
import os
import re
import signal
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path


@contextmanager
def process(args, env, log_path):
    with log_path.open("w") as log:
        proc = subprocess.Popen(args, env=env, stdout=log, stderr=log)
        try:
            yield proc
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=3)


def wait_for(proc, log_path, condition, description):
    deadline = time.monotonic() + 5
    while proc.poll() is None and time.monotonic() < deadline:
        if result := condition():
            return result
        time.sleep(0.03)
    raise AssertionError(f"{description}:\n{log_path.read_text()[-12000:]}")


EVENT = re.compile(r"\b(\w+)\s*[@#](\d+)\.(\w+)\((.*)\)$")


def layer_frames(trace):
    names, layers, viewport_surface, logical, buffers, frames = {}, {}, {}, {}, {}, {}
    entered = {}
    generation = 0
    for line in trace.splitlines():
        if not (match := EVENT.search(line)):
            continue
        interface, obj, event, args = match.groups()
        args = re.sub(r"\s*#", "@", args).split(", ")
        match (interface, event):
            case "wl_output", "name":
                names[obj] = args[0].strip('"')
            case "zwlr_layer_shell_v1", "get_layer_surface":
                surface = args[1].split("@")[1]
                output = args[2].split("@")[1] if "@" in args[2] else None
                generation += 1
                layer = args[0].split("@")[1]
                layers[surface] = (generation, layer, output)
                entered.pop(surface, None)
                frames.pop(surface, None)
            case "wl_surface", "enter":
                entered[obj] = args[0].split("@")[1]
            case "wp_viewporter", "get_viewport":
                viewport_surface[args[0].split("@")[1]] = args[1].split("@")[1]
            case "wp_viewport", "set_destination":
                logical[viewport_surface[obj]] = tuple(map(int, args))
            case "wl_shm_pool", "create_buffer":
                buffers[args[0].split("@")[1]] = tuple(map(int, args[2:4]))
            case "wl_surface", "attach":
                if args[0].startswith("wl_buffer@") and obj in logical:
                    frames[obj] = (logical[obj], buffers[args[0].split("@")[1]])
    for surface, (generation, layer, bound) in layers.items():
        if surface in frames and surface in entered:
            yield generation, layer, names.get(bound), names.get(entered[surface]), *frames[surface]


def main(conky, sway, swaymsg):
    if os.getuid() == 0:
        return 77  # Sway must not run as root.
    with tempfile.TemporaryDirectory(prefix="conky-wayland-topology-") as directory:
        path = Path(directory)
        env = dict(
            os.environ,
            XDG_RUNTIME_DIR=directory,
            XDG_SESSION_TYPE="wayland",
            WLR_BACKENDS="headless",
            WLR_HEADLESS_OUTPUTS="2",
            WLR_RENDERER="pixman",
        )
        for name in ("WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DISPLAY", "SWAYSOCK", "WAYLAND_DEBUG"):
            env.pop(name, None)
        sway_config = path / "sway.conf"
        sway_config.write_text("xwayland disable\n")
        compositor_log = path / "sway.log"
        with process([sway, "-c", str(sway_config)], env, compositor_log) as compositor:
            socket = wait_for(compositor, compositor_log, lambda: next(path.glob("sway-ipc.*.sock"), None), "Sway IPC did not start")
            env["SWAYSOCK"] = str(socket)

            def ipc(*args):
                return json.loads(subprocess.check_output([swaymsg, "-r", *args], env=env, timeout=3))

            fallback, target = sorted(output["name"] for output in ipc("-t", "get_outputs"))
            version = ipc("-t", "get_version")
            if (version["major"], version["minor"]) < (1, 9):
                return 77  # This check requires the fractional scale protocol.

            assert ipc("output", target, "scale", "1.5")[0]["success"]
            assert ipc("output", fallback, "scale", "1")[0]["success"]
            wayland_socket = wait_for(compositor, compositor_log, lambda: next((sock for sock in path.glob("wayland-*") if sock.is_socket()), None), "Wayland socket did not start")
            env.update(WAYLAND_DISPLAY=wayland_socket.name, WAYLAND_DEBUG="client")
            one_shot_config = path / "one-shot.lua"
            one_shot_config.write_text(
                "conky.config = {output_backend={'wayland', 'console'}, "
                "own_window=true, own_window_type='panel', total_run_times=1, "
                f"display='{target}'}};\n"
                "conky.text = [[One-shot text]];\n"
            )
            doctor = subprocess.run(
                [conky, "--doctor", "-c", str(one_shot_config)],
                env=env,
                capture_output=True,
                text=True,
                timeout=5,
                check=True,
            )
            assert "wayland_probe=complete" in doctor.stdout, doctor
            assert "wayland.planned_shell=layer-shell" in doctor.stdout, doctor
            assert ".create_surface(" not in doctor.stderr, doctor.stderr
            one_shot = subprocess.run(
                [conky, "-c", str(one_shot_config)],
                env=env,
                capture_output=True,
                text=True,
                timeout=5,
                check=True,
            )
            assert ".get_layer_surface(" in one_shot.stderr, one_shot.stderr
            assert one_shot.stdout.splitlines().count("One-shot text") == 1, one_shot

            conky_config = path / "conky.lua"
            conky_config.write_text(
                "conky.config = {output_backend='wayland', own_window=true, "
                "own_window_type='panel', alignment='top_left', "
                "font='DejaVu Sans Mono:size=10', disable_auto_reload=true, "
                f"display='{target}', update_interval=1, minimum_width=200}};\n"
                "conky.text = [[Monitor test]];\n"
            )
            trace_path = path / "conky.log"
            with process([conky, "-c", str(conky_config)], env, trace_path) as widget:
                def wait_frame(bound, output, scale, after=0, min_width=200):
                    def rendered():
                        for generation, layer, requested, mapped, logical, pixels in layer_frames(trace_path.read_text()):
                            if (
                                generation > after
                                and requested == bound
                                and mapped == output
                                and logical[0] >= min_width
                                and pixels == tuple(math.ceil(size * scale) for size in logical)
                            ):
                                return generation, layer
                        return None

                    return wait_for(widget, trace_path, rendered, f"no frame on {output} at scale {scale}")

                first, _ = wait_frame(target, target, 1.5)
                initial_config = conky_config.read_text()
                # Reject an unreachable replacement compositor without
                # disturbing the existing surface, then adopt a valid reload.
                conky_config.write_text(
                    initial_config.replace(
                        f"display='{target}'",
                        f"display='{path / 'missing-socket'}'",
                    )
                )
                widget.send_signal(signal.SIGUSR1)
                wait_for(
                    widget,
                    trace_path,
                    lambda: "keeping the active configuration" in trace_path.read_text(),
                    "Conky did not reject the unreachable display",
                )
                assert widget.poll() is None
                conky_config.write_text(initial_config.replace("minimum_width=200", "minimum_width=320"))
                widget.send_signal(signal.SIGUSR1)
                first, _ = wait_frame(target, target, 1.5, first, min_width=320)
                # The replacement must choose its own role in both
                # directions, and hints alone can switch a normal window
                # back to a layer surface.
                offset = trace_path.stat().st_size
                normal = initial_config.replace("own_window_type='panel'", "own_window_type='normal'")
                conky_config.write_text(normal)
                widget.send_signal(signal.SIGUSR1)

                def rendered_toplevel():
                    trace = trace_path.read_bytes()[offset:]
                    role = trace.find(b".get_toplevel(")
                    return role >= 0 and re.search(
                        rb"wl_surface\s*[@#]\d+\.attach\(wl_buffer", trace[role:]
                    )

                wait_for(widget, trace_path, rendered_toplevel, "no frame on the replacement xdg toplevel")
                conky_config.write_text(
                    normal.replace("own_window_type='normal'", "own_window_type='normal', own_window_hints='below'")
                    .replace("minimum_width=200", "minimum_width=320")
                )
                widget.send_signal(signal.SIGUSR1)
                first, _ = wait_frame(target, target, 1.5, first, min_width=320)

                assert ipc("output", target, "disable")[0]["success"]
                second, _ = wait_frame(None, fallback, 1, first)
                assert ipc("output", target, "enable")[0]["success"]
                third, layer = wait_frame(target, target, 1.5, second)

                # Some compositors remove the output without sending closed.
                # Verify that Conky destroys the layer it actually rendered on.
                layer_destroyed = re.compile(
                    rb"->\s+zwlr_layer_surface_v1\s*[@#]"
                    + layer.encode()
                    + rb"\.destroy\(\)"
                )
                offset = trace_path.stat().st_size
                assert ipc("output", fallback, "disable")[0]["success"]
                assert ipc("output", target, "disable")[0]["success"]
                wait_for(
                    widget,
                    trace_path,
                    lambda: layer_destroyed.search(trace_path.read_bytes()[offset:]),
                    "Conky did not destroy its layer surface after losing all outputs",
                )
                assert ipc("output", target, "enable")[0]["success"]
                wait_frame(target, target, 1.5, third)
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
