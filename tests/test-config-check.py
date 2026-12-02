#!/usr/bin/env python3
"""Check --check-config modes without launching Conky's display or collectors."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

if len(sys.argv) != 2:
    raise SystemExit("usage: test-config-check.py /path/to/conky")
BINARY = str(Path(sys.argv[1]).resolve())
sys.argv = sys.argv[:1]


def config(config_table, text):
    return f"conky.config = {{{config_table}}};\nconky.text = [[{text}]]\n"


class ConfigCheck(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="conky-check-config-")
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / "conky.conf"
        self.environment = os.environ.copy()
        # An unusable display makes an accidental X connection visible.
        self.environment["DISPLAY"] = ":424242"
        self.environment["XDG_SESSION_TYPE"] = "x11"
        self.environment.pop("WAYLAND_DISPLAY", None)

    def check(self, source, mode="--check-config"):
        self.path.write_text(source, encoding="utf-8")
        return subprocess.run(
            [BINARY, "-c", str(self.path), mode],
            env=self.environment,
            text=True,
            capture_output=True,
            timeout=15,
        )

    def test_strict_check_accepts_valid_config_without_running_collectors(self):
        marker = Path(self.directory.name) / "collector-ran"
        settings = "output_backend = 'console'"
        if os.environ.get("CONKY_TEST_GUI") == "1":
            settings += ", font = 'MissingFontForCheck'"
        result = self.check(config(settings, f'${{exec "touch {marker}"}}'))
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertFalse(marker.exists(), "check constructed an exec collector")
        self.assertEqual(self.check(config("", "plain"), "--check-config=syntax").returncode, 0)

    @unittest.skipUnless(os.environ.get("CONKY_TEST_WINDOW_HINTS") == "1", "window hints support required")
    def test_window_hint_strings_use_their_setting_converter(self):
        valid = self.check(config(
            "output_backend = 'console', own_window_hints = 'undecorated,sticky,below,skip_taskbar,skip_pager'",
            "plain",
        ))
        self.assertEqual(valid.returncode, 0, valid.stderr)
        invalid = self.check(config(
            "output_backend = 'console', own_window_hints = 'not_a_window_hint'",
            "plain",
        ))
        self.assertNotEqual(invalid.returncode, 0)
        self.assertIn("own_window_hints", invalid.stderr)

    def test_invalid_settings_and_text_are_strict_only(self):
        for source in (
            config("output_backend = 'console', update_interval = 'bad'", "plain"),
            config("output_backend = 'console', minimum_width = 120.5", "plain"),
            config("output_backend = 'console', not_a_setting = true", "plain"),
            config("output_backend = 'console'", "${no_such_conky_object}"),
            config("output_backend = 'console'", "${color definitely_not_a_color}"),
        ):
            with self.subTest(source=source):
                self.assertNotEqual(self.check(source).returncode, 0)
                syntax = self.check(source, "--check-config=syntax")
                self.assertEqual(syntax.returncode, 0,
                                 syntax.stderr + syntax.stdout)

    def test_syntax_errors_fail_both_modes(self):
        for mode in ("--check-config", "--check-config=syntax"):
            with self.subTest(mode=mode):
                self.assertNotEqual(self.check("conky.config = {", mode).returncode, 0)

    def test_doctor_cannot_override_syntax_only_check(self):
        marker = Path(self.directory.name) / "unexpected-lua"
        self.path.write_text(
            f"io.open([[{marker}]], 'w'):close()\n" + config("", "plain"),
            encoding="utf-8",
        )
        for flags in (
            ["--doctor", "--check-config=syntax"],
            ["--check-config=syntax", "--doctor"],
        ):
            result = subprocess.run(
                [BINARY, "-c", str(self.path), *flags],
                env=self.environment,
                text=True,
                capture_output=True,
                timeout=15,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("cannot be used together", result.stderr)
            self.assertFalse(marker.exists(), "syntax check executed trusted Lua")

    def test_trusted_lua_runs_only_in_strict_check(self):
        marker = Path(self.directory.name) / "trusted-ran"
        source = (
            f"io.open([[{marker}]], 'w'):close()\n"
            + config("output_backend = 'console'", "plain")
        )
        trusted = self.check(source)
        self.assertEqual(trusted.returncode, 0, trusted.stderr + trusted.stdout)
        self.assertTrue(marker.exists(), "strict check did not evaluate trusted Lua")
        marker.unlink()
        syntax = self.check(source, "--check-config=syntax")
        self.assertEqual(syntax.returncode, 0, syntax.stderr + syntax.stdout)
        self.assertFalse(marker.exists(), "syntax check executed trusted Lua")


if __name__ == "__main__":
    unittest.main(verbosity=2)
