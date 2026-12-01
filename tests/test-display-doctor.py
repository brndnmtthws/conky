#!/usr/bin/env python3
"""Check that the configured lua_load script is not invoked by --doctor."""

import pathlib
import subprocess
import sys
import tempfile


def main() -> int:
    conky = pathlib.Path(sys.argv[1])
    with tempfile.TemporaryDirectory(prefix="conky-doctor-") as tmp:
        directory = pathlib.Path(tmp)
        marker = directory / "lua-load-ran"
        hook = directory / "hook.lua"
        hook.write_text(
            f'local f = assert(io.open("{marker}", "w")); '
            'f:write("ran"); f:close()\n',
            encoding="utf-8",
        )
        config = directory / "conky.conf"
        config.write_text(
            "conky = {\n"
            "  config = { output_backend = 'console', "
            f"lua_load = '{hook}'"
            " },\n"
            "  text = 'doctor regression'\n"
            "}\n",
            encoding="utf-8",
        )
        result = subprocess.run(
            [str(conky), "--doctor", "--config", str(config)],
            check=False,
            capture_output=True,
            text=True,
            timeout=10,
        )
        if result.returncode != 0:
            raise AssertionError(
                f"doctor failed ({result.returncode}):\n{result.stdout}\n{result.stderr}"
            )
        if "requested_backend=console" not in result.stdout:
            raise AssertionError(f"doctor omitted requested backend:\n{result.stdout}")
        if "planned_backends=console" not in result.stdout:
            raise AssertionError(f"doctor omitted selected backend:\n{result.stdout}")
        if marker.exists():
            raise AssertionError("doctor executed the configured lua_load script")
        invalid_config = directory / "invalid.conf"
        invalid_config.write_text(
            "conky = { config = { output_backend = 'console', "
            "out_to_console = 'yes' }, text = 'invalid doctor regression' }\n",
            encoding="utf-8",
        )
        invalid = subprocess.run(
            [str(conky), "--doctor", "--config", str(invalid_config)],
            check=False,
            capture_output=True,
            text=True,
            timeout=10,
        )
        if invalid.returncode == 0 or "out_to_console" not in invalid.stderr:
            raise AssertionError(
                "doctor did not reject an invalid selection setting cleanly:\n"
                f"{invalid.stdout}\n{invalid.stderr}"
            )

        malformed_config = directory / "malformed.conf"
        malformed_config.write_text(
            "conky = { config = 'not a table', text = 'malformed config' }\n",
            encoding="utf-8",
        )
        malformed_args = [str(conky), "--doctor", "--config", str(malformed_config)]
        if (
            "build.x11=available" in result.stdout
            or "build.wayland=available" in result.stdout
        ):
            malformed_args.extend(["--display", "doctor-display"])
        malformed = subprocess.run(
            malformed_args,
            check=False,
            capture_output=True,
            text=True,
            timeout=10,
        )
        if malformed.returncode == 0 or "conky.config" not in malformed.stderr:
            raise AssertionError(
                "doctor did not reject a malformed config table before applying "
                f"CLI overrides:\n{malformed.stdout}\n{malformed.stderr}"
            )

        if "build.wayland=available" in result.stdout:
            invalid_wayland_config = directory / "invalid-wayland.conf"
            invalid_wayland_config.write_text(
                "conky = { config = { output_backend = 'wayland', "
                "own_window_type = 7 }, text = 'invalid wayland config' }\n",
                encoding="utf-8",
            )
            invalid_wayland = subprocess.run(
                [str(conky), "--doctor", "--config", str(invalid_wayland_config)],
                check=False,
                capture_output=True,
                text=True,
                timeout=10,
            )
            if (
                invalid_wayland.returncode == 0
                or "own_window_type" not in invalid_wayland.stderr
            ):
                raise AssertionError(
                    "doctor did not reject an invalid Wayland setting cleanly:\n"
                    f"{invalid_wayland.stdout}\n{invalid_wayland.stderr}"
                )
        invalid_conky_config = directory / "invalid-conky.conf"
        invalid_conky_config.write_text("conky = 17\n", encoding="utf-8")
        invalid_conky = subprocess.run(
            [str(conky), "--doctor", "--config", str(invalid_conky_config)],
            check=False,
            capture_output=True,
            text=True,
            timeout=10,
        )
        if (
            invalid_conky.returncode == 0
            or "missing or invalid `conky` table" not in invalid_conky.stderr
        ):
            raise AssertionError(
                "doctor did not reject a malformed conky global:\n"
                f"{invalid_conky.stdout}\n{invalid_conky.stderr}"
            )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
