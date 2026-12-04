"""Exercise the exported graphical default and legacy configs with no display server."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main(binary, has_wayland):
    marker = "CONKY_BUNDLED_OUTPUT_OK"
    with tempfile.TemporaryDirectory(prefix="conky-output-") as tmp:
        config = Path(tmp) / "conky.conf"
        env = os.environ.copy()
        for name in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_SESSION_TYPE"):
            env.pop(name, None)
        env["XDG_RUNTIME_DIR"] = tmp

        def run(*args, **session):
            return subprocess.run(
                [binary, *args],
                env={**env, **session},
                capture_output=True,
                text=True,
                check=True,
                timeout=5,
            )

        config.write_text(run("--print-config").stdout, encoding="utf-8")
        wayland = {"XDG_SESSION_TYPE": "wayland", "WAYLAND_DISPLAY": "missing"}
        x11 = {"DISPLAY": "invalid-display"}
        gui = "Wayland" if has_wayland else "X11"

        def startup(session, expected):
            result = run("-D", "-c", str(config), "-t", marker, "-i", "1", **session)
            assert f"will try [{expected}]" in result.stderr, result.stderr
            assert result.stdout.splitlines() == [marker], result
            return result.stderr

        for session, expected in (
            ({}, "console"),
            (x11, "X11"),
            ({**x11, "WAYLAND_DISPLAY": "missing"}, "X11"),
            ({**x11, **wayland}, gui),
            (wayland, gui),
        ):
            log = startup(session, expected)
            assert "is deprecated" not in log, log
            assert "only a single primary" not in log, log

        # X11-only builds need an explicit opt-in to use XWayland.
        for setting, x11_only in (
            ("", "console"),
            ("output_backend = {}", "console"),
            ("out_to_x = false", "console"),
            ("out_to_x = true", "X11"),
        ):
            config.write_text(f"conky.config = {{{setting}}}\nconky.text = 'test'\n")
            log = startup(wayland, "Wayland" if has_wayland else x11_only)
            if setting.startswith("out_to_x"):
                assert "'out_to_x' is deprecated" in log, log

        config.write_text(
            "conky.config = {output_backend = {'x11', 'ncurses'}}\n"
            "conky.text = 'test'\n"
        )
        assert "only a single primary" in startup(x11, "X11")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2] == "1")
