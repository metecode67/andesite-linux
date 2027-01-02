"""Exercise desktop-keys with stubbed fuzzel and pkill, without a session."""
import os
import re
import shlex
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest


TILING = Path(__file__).resolve().parents[2] / "packages/desktop-tiling"
KEYS = TILING / "bin/desktop-keys"
BASE_CONFIG = TILING / "etc/sway/config"


class TilingKeys(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-tiling-keys.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.home = self.root / "home"
        self.home.mkdir()
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.output = self.root / "out"
        self.stub("pkill", "exit 1")
        self.stub("fuzzel", 'cat > "$OUT"')

    def stub(self, name, body):
        path = self.bin / name
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o755)

    def write(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def run_keys(self, *, xdg=None, home=None, extra_env=None):
        env = os.environ.copy()
        env.update(HOME=str(home or self.home), PATH=f"{self.bin}:{env['PATH']}", OUT=str(self.output))
        if xdg is None:
            env.pop("XDG_CONFIG_HOME", None)
        else:
            env["XDG_CONFIG_HOME"] = str(xdg)
        env.update(extra_env or {})
        result = subprocess.run(["sh", KEYS], env=env, cwd=self.root,
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        return self.output.read_text() if self.output.exists() else ""

    def assert_row(self, out, group, action, key):
        self.assertRegex(out, rf"(?m)^{re.escape(group)}\s+{re.escape(action)}\s+{re.escape(key)}$")

    def test_user_config_reads_config_d_in_order_and_overrides(self):
        xdg = self.root / "xdg"
        config = xdg / "sway/config"
        config.parent.mkdir(parents=True)
        config.write_text(BASE_CONFIG.read_text())
        self.write(xdg / "sway/config.d/10-user.conf",
                   "#: Applications | Custom terminal\n"
                   "bindsym $mod+Return exec foot --custom\n"
                   "#: Custom | F12 middle\n"
                   "bindsym $mod+F12 exec middle\n")
        self.write(xdg / "sway/config.d/20-later.conf",
                   "#: Custom | F12 last\n"
                   "bindsym $mod+F12 exec last\n"
                   "#: Custom | F11\n"
                   "bindsym $mod+F11 exec new\n")
        out = self.run_keys(xdg=xdg)
        lines = out.splitlines()
        self.assert_row(out, "Applications", "Custom terminal", "Super + Enter")
        self.assertEqual(sum("Super + Enter" in line for line in lines), 1)
        self.assertNotIn("Applications  Terminal", out)
        self.assertNotIn("F12 middle", out)
        self.assert_row(out, "Custom", "F12 last", "Super + F12")
        self.assert_row(out, "Custom", "F11", "Super + F11")
        self.assert_row(out, "Windows", "Close window", "Super + Q")
        self.assertLess(out.index("F12 last"), out.index("Super + F11"))

    def test_empty_or_unset_xdg_config_home_uses_home_config(self):
        config_dir = self.home / ".config/sway"
        self.write(config_dir / "config",
                   "#: Applications | Terminal\n"
                   "bindsym $mod+Return exec old\n"
                   "#: Base | F1\n"
                   "bindsym $mod+F1 exec old-f1\n"
                   "include ~/.config/sway/config.d/*.conf\n"
                   "include config.d/20-relative.conf\n")
        self.write(config_dir / "config.d/10-user.conf",
                   "#: Applications | Home terminal\n"
                   "bindsym $mod+Return exec new\n"
                   "#: Home | F12\n"
                   "bindsym $mod+F12 exec home-f12\n")
        self.write(config_dir / "config.d/20-relative.conf",
                   "#: Home | F11\n"
                   "bindsym $mod+F11 exec home-f11\n")
        for xdg in (None, ""):
            with self.subTest(xdg=xdg):
                out = self.run_keys(xdg=xdg)
                lines = out.splitlines()
                self.assert_row(out, "Applications", "Home terminal", "Super + Enter")
                self.assertNotIn("Applications  Terminal", out)
                self.assert_row(out, "Home", "F12", "Super + F12")
                self.assert_row(out, "Home", "F11", "Super + F11")
                self.assert_row(out, "Base", "F1", "Super + F1")

    def test_legacy_sway_home_config_wins_over_xdg_config(self):
        self.write(self.home / ".sway/config",
                   "#: Custom | Legacy home\n"
                   "bindsym $mod+F12 exec legacy\n")
        xdg = self.root / "xdg"
        self.write(xdg / "sway/config",
                   "#: Custom | XDG config\n"
                   "bindsym $mod+F11 exec xdg\n")
        out = self.run_keys(xdg=xdg)
        self.assert_row(out, "Custom", "Legacy home", "Super + F12")
        self.assertNotIn("XDG config", out)
        self.assertNotIn("Super + F11", out)

    def test_legacy_sway_home_config_wins_when_xdg_config_home_is_empty(self):
        self.write(self.home / ".sway/config",
                   "#: Custom | Legacy home\n"
                   "bindsym $mod+F12 exec legacy\n")
        self.write(self.home / ".config/sway/config",
                   "#: Custom | Fallback XDG\n"
                   "bindsym $mod+F10 exec fallback\n")
        for xdg in (None, ""):
            with self.subTest(xdg=xdg):
                out = self.run_keys(xdg=xdg)
                self.assert_row(out, "Custom", "Legacy home", "Super + F12")
                self.assertNotIn("Fallback XDG", out)
                self.assertNotIn("Super + F10", out)

    def test_i3_config_is_used_after_sway_configs(self):
        self.write(self.home / ".i3/config",
                   "#: Custom | Legacy i3\n"
                   "bindsym $mod+F9 exec i3\n")
        out = self.run_keys(xdg=self.root / "xdg")
        self.assert_row(out, "Custom", "Legacy i3", "Super + F9")

    def test_unannotated_override_removes_previous_binding(self):
        xdg = self.root / "xdg"
        self.write(xdg / "sway/config",
                   "#: Windows | Close window\n"
                   "bindsym $mod+q kill\n"
                   "#: Apps | F12\n"
                   "bindsym $mod+F12 exec foo\n"
                   "include config.d/*.conf\n")
        self.write(xdg / "sway/config.d/10-user.conf",
                   "bindsym $mod+q exec replaced\n")
        out = self.run_keys(xdg=xdg)
        self.assertNotIn("Close window", out)
        self.assertNotIn("Super + Q", out)
        self.assert_row(out, "Apps", "F12", "Super + F12")

    def test_plain_nested_includes_need_no_parser_or_dirname_children(self):
        xdg = self.root / "xdg config"
        config = xdg / "sway"
        # Count actual invocations while still running the original tools.
        calls = self.root / "calls"
        for command in ("dirname", "awk"):
            real = shutil.which(command)
            self.assertIsNotNone(real)
            self.stub(command, f'printf "%s\\n" "{command}" >> "$CALLS"\nexec {shlex.quote(real)} "$@"')
        self.write(config / "config", "include fragments/*.conf\n")
        self.write(config / "fragments/10-first.conf", "include child/one.conf\n")
        self.write(config / "fragments/child/one.conf",
                   "#: Nested | First\nbindsym $mod+F1 exec first\n"
                   "include ../../config\n")  # recursion must still be deduplicated
        # Resolve relative includes against the same canonical symlink target.
        other = self.root / "real config"
        self.write(other / "linked.conf", "include next.conf\n")
        self.write(other / "next.conf", "#: Nested | Second\nbindsym $mod+F2 exec second\n")
        (config / "fragments/20-linked.conf").symlink_to(other / "linked.conf")
        out = self.run_keys(xdg=xdg, extra_env={"CALLS": str(calls)})
        self.assert_row(out, "Nested", "First", "Super + F1")
        self.assert_row(out, "Nested", "Second", "Super + F2")
        self.assertEqual(out.count("Super + F1"), 1)
        # The one awk pass that formats bindings is still needed.
        self.assertEqual(calls.read_text().splitlines(), ["awk"])

    def test_complex_include_words_still_handle_quotes_variables_and_comments(self):
        xdg = self.root / "xdg"
        config = xdg / "sway"
        extra = self.root / "environment path"
        absolute = self.root / "absolute.conf"
        self.write(config / "config",
                   "include \"quoted path/a.conf\" 'second path/b.conf' # a comment\n"
                   'include $EXTRA_KEYS/*.conf\n'
                   'include ~/.config/sway/home.conf\n'
                   f'include {absolute}\n'
                   'include   \n'
                   'include missing.conf\n'
                   'include "unterminated.conf\n'
                   'include $(touch sentinel)\n')
        self.write(config / "quoted path/a.conf", "#: Complex | Quoted\nbindsym $mod+F3 exec a\n")
        self.write(config / "second path/b.conf", "#: Complex | Single\nbindsym $mod+F4 exec b\n")
        self.write(extra / "env.conf", "#: Complex | Expanded\nbindsym $mod+F5 exec env\n")
        self.write(config / "home.conf", "#: Complex | Home\nbindsym $mod+F6 exec home\n")
        self.write(absolute, "#: Complex | Absolute\nbindsym $mod+F7 exec absolute\n")
        self.write(config / "unterminated.conf", "#: Complex | Malformed\nbindsym $mod+F8 exec malformed\n")
        out = self.run_keys(xdg=xdg, extra_env={"EXTRA_KEYS": str(extra)})
        for action, key in (("Quoted", "F3"), ("Single", "F4"), ("Expanded", "F5"), ("Home", "F6"),
                            ("Absolute", "F7"), ("Malformed", "F8")):
            self.assert_row(out, "Complex", action, "Super + " + key)
        self.assertFalse((self.root / "sentinel").exists())

    def test_include_globs_preserve_spaces_in_xdg_and_home_paths(self):
        xdg = self.root / "xdg config"
        config_dir = xdg / "sway"
        self.write(config_dir / "config",
                   "#: Applications | Terminal\n"
                   "bindsym $mod+Return exec old\n"
                   "include config.d/*.conf\n"
                   'include "extra configs/*.conf"\n')
        self.write(config_dir / "config.d/10-user.conf",
                   "#: Applications | XDG spaced terminal\n"
                   "bindsym $mod+Return exec xdg-new\n"
                   "#: Spaced | F12\n"
                   "bindsym $mod+F12 exec spaced-f12\n")
        self.write(config_dir / "extra configs/20-extra.conf",
                   "#: Spaced | F11\n"
                   "bindsym $mod+F11 exec spaced-f11\n")
        out = self.run_keys(xdg=xdg)
        self.assert_row(out, "Applications", "XDG spaced terminal", "Super + Enter")
        self.assertNotIn("Applications  Terminal", out)
        self.assert_row(out, "Spaced", "F12", "Super + F12")
        self.assert_row(out, "Spaced", "F11", "Super + F11")

        home = self.root / "home with space"
        home_config = home / ".config/sway"
        self.write(home_config / "config",
                   "#: Applications | Terminal\n"
                   "bindsym $mod+Return exec old\n"
                   "include ~/.config/sway/config.d/*.conf\n")
        self.write(home_config / "config.d/10-user.conf",
                   "#: Applications | Home spaced terminal\n"
                   "bindsym $mod+Return exec home-new\n")
        out = self.run_keys(home=home)
        self.assert_row(out, "Applications", "Home spaced terminal", "Super + Enter")
        self.assertNotIn("Applications  Terminal", out)


if __name__ == "__main__":
    unittest.main()
