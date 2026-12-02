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

    def test_lua_load_resolves_paths_without_executing_scripts(self):
        root = Path(self.directory.name)
        home = root / "home"
        xdg = home / ".config" / "conky"
        config_dir = root / "config"
        modules = root / "modules"
        for directory in (xdg, config_dir, modules):
            directory.mkdir(parents=True)
        self.path = config_dir / "conky.conf"
        self.environment["HOME"] = str(home)
        self.environment["LUA_PATH"] = str(modules / "?.lua")
        for version in ("5_1", "5_2", "5_3", "5_4", "5_5"):
            self.environment.pop(f"LUA_PATH_{version}", None)

        marker = root / "script-ran"
        scripts = (
            (home / "home script.lua", "~/home script.lua"),
            (xdg / "xdg.lua", "xdg.lua"),
            (config_dir / "adjacent.lua", "adjacent.lua"),
            (modules / "module.lua", "module.lua"),
        )
        for path, setting in scripts:
            path.write_text(f"io.open([[{marker}]], 'w'):close()\n", encoding="utf-8")
            with self.subTest(path=setting):
                # Force the semicolon delimiter so a path may contain spaces.
                source = config(f"output_backend='console', lua_load=[[{setting};]]", "plain")
                result = self.check(source)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertFalse(marker.exists(), "config check executed a Lua script")

        # The same script set should execute when running Conky normally.
        names = ";".join(setting for _, setting in scripts)
        source = config(
            f"output_backend='console', total_run_times=1, lua_load=[[{names}]]",
            "plain",
        )
        self.path.write_text(source, encoding="utf-8")
        runtime = subprocess.run(
            [BINARY, "-c", str(self.path)],
            cwd=root,
            env=self.environment,
            text=True,
            capture_output=True,
            timeout=15,
        )
        self.assertEqual(runtime.returncode, 0, runtime.stderr)
        self.assertNotIn("lua script", runtime.stderr)
        self.assertNotIn("lua load error", runtime.stderr)
        self.assertTrue(marker.exists(), "normal startup did not load scripts")

        scripts[-1][0].write_text("local = invalid\n", encoding="utf-8")
        invalid = self.check(config("output_backend='console', lua_load='module.lua'", "plain"))
        self.assertNotEqual(invalid.returncode, 0)
        self.assertIn("lua_load 'module.lua'", invalid.stderr)
        self.assertNotIn("script not found", invalid.stderr)

    def test_lua_load_path_expansion_does_not_run_shell_commands(self):
        marker = Path(self.directory.name) / "shell-ran"
        invalid = self.check(config(
            f"output_backend='console', lua_load=[[$(touch${{IFS}}{marker});]]", "plain"
        ))
        self.assertNotEqual(invalid.returncode, 0)
        self.assertFalse(marker.exists(), "script path expansion ran a shell command")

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
