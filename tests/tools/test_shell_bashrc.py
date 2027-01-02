#!/usr/bin/env python3
"""Exercise the system bashrc and the unknown-command hook without touching /etc."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
BASHRC = TOP / "packages/bash/bashrc"
BASH_RECIPE = TOP / "packages/bash/recipe.sh"
NOT_FOUND = TOP / "packages/quarry/command-not-found.sh"
QUARRY_RECIPE = TOP / "packages/quarry/recipe.sh"


class SystemBashrc(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-bashrc.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.home = self.root / "home"
        self.home.mkdir()
        self.rc_dir = self.root / "etc/bashrc.d"
        self.rc_dir.mkdir(parents=True)
        self.completion = self.root / "bash_completion"
        self.completion.write_text("COMPLETION_SOURCED=yes\n")
        self.marker = self.root / "marker"
        (self.rc_dir / "10-test.sh").write_text(
            "BASHRC_D_SOURCED=yes\nprintf 'sourced\\n' >>\"$MARKER\"\n")
        (self.rc_dir / "ignored.txt").write_text("IGNORED_SOURCED=yes\n")
        self.script = self.root / "bashrc"
        self.script.write_text(
            BASHRC.read_text(encoding="utf-8")
            .replace("/etc/bash/bashrc.d", str(self.rc_dir))
            .replace("/usr/share/bash-completion/bash_completion", str(self.completion)))

    def bash(self, code, *, term="xterm", env=None):
        environment = {
            "HOME": str(self.home),
            "PATH": os.environ["PATH"],
            "LC_ALL": "C",
            "HISTFILE": "/dev/null",
            "MARKER": str(self.marker),
        }
        if term is not None:
            environment["TERM"] = term
        if env:
            environment.update(env)
        result = subprocess.run(
            ["bash", "--noprofile", "--norc", "-ic", code, "bash", str(self.script)],
            env=environment, text=True, capture_output=True, timeout=10,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def test_interactive_setup_and_bashrc_d(self):
        out = self.bash(
            'source "$1"\n'
            'printf "histcontrol=%s\\n" "$HISTCONTROL"\n'
            'printf "histsize=%s\\n" "$HISTSIZE"\n'
            'printf "histfilesize=%s\\n" "$HISTFILESIZE"\n'
            'printf "dir=%s completion=%s ignored=%s\\n" "${BASHRC_D_SOURCED-}" '
            '"${COMPLETION_SOURCED-}" "${IGNORED_SOURCED-}"\n'
            'printf "marker=%s attr=%s ps1=%s\\n" "${_andesite_bashrc_loaded-}" '
            '"${_andesite_bashrc_loaded@a}" "$PS1"\n'
            'shopt -q checkwinsize && shopt -q histappend && shopt -q globstar && echo shopt-ok\n'
            'alias ls\n'
            'alias ll\n')
        self.assertIn("histcontrol=ignoreboth\n", out)
        self.assertIn("histsize=5000\n", out)
        self.assertIn("histfilesize=20000\n", out)
        self.assertIn("dir=yes completion=yes ignored=\n", out)
        self.assertIn("marker=yes attr= ps1=", out)
        self.assertIn("shopt-ok\n", out)
        self.assertIn("alias ls='ls --color=auto'\n", out)
        self.assertIn("alias ll='ls -lh'\n", out)
        self.assertEqual(self.marker.read_text(), "sourced\n")
        expected = "1;31" if os.geteuid() == 0 else "1;32"
        self.assertIn(expected, out)

    def test_prompt_uses_dumb_or_missing_term(self):
        code = 'source "$1"; printf "ps1=%s\\n" "$PS1"; alias ls 2>/dev/null || echo no-ls-alias\n'
        for term in ("dumb", None):
            with self.subTest(term=term):
                out = self.bash(code, term=term)
                self.assertIn("ps1=\\u@\\h:\\w\\$ \n", out)
                self.assertIn("no-ls-alias\n", out)

    def test_double_source_keeps_user_changes_and_does_not_repeat_d(self):
        out = self.bash(
            'source "$1"\n'
            'HISTSIZE=123\n'
            'alias ls="ls --color=never"\n'
            'source "$1"\n'
            'printf "histsize=%s\\n" "$HISTSIZE"\n'
            'alias ls\n')
        self.assertIn("histsize=123\n", out)
        self.assertIn("alias ls='ls --color=never'\n", out)
        self.assertEqual(self.marker.read_text(), "sourced\n")

    def test_inherited_exported_marker_does_not_skip_setup(self):
        out = self.bash('source "$1"; printf "dir=%s attr=%s\\n" "$BASHRC_D_SOURCED" '
                        '"${_andesite_bashrc_loaded@a}"\n',
                        env={"_andesite_bashrc_loaded": "yes"})
        self.assertIn("dir=yes attr=\n", out)
        self.assertEqual(self.marker.read_text(), "sourced\n")

    def test_completion_file_is_optional(self):
        self.completion.unlink()
        out = self.bash('source "$1"; printf "completion=%s dir=%s\\n" '
                        '"${COMPLETION_SOURCED-}" "$BASHRC_D_SOURCED"\n')
        self.assertIn("completion= dir=yes\n", out)

    def test_recipes_install_the_sourced_paths(self):
        bash_recipe = BASH_RECIPE.read_text(encoding="utf-8")
        self.assertIn("conffiles=(/etc/bash/bashrc)", bash_recipe)
        self.assertIn('install -Dm644 ../bashrc "$PKG/etc/bash/bashrc"', bash_recipe)
        self.assertIn("SYS_BASHRC=\\\"/etc/bash/bashrc\\\"", bash_recipe)
        self.assertIn('for _f in /etc/bash/bashrc.d/*.sh; do', BASHRC.read_text(encoding="utf-8"))
        quarry_recipe = QUARRY_RECIPE.read_text(encoding="utf-8")
        self.assertIn("conffiles=(/etc/bash/bashrc.d/command-not-found.sh ", quarry_recipe)
        self.assertIn('install -Dm 644 "$SRC/command-not-found.sh" '
                      '"$PKG/etc/bash/bashrc.d/command-not-found.sh"', quarry_recipe)


class CommandNotFound(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-command-not-found.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.log = self.root / "quarry.log"
        self.output = self.root / "quarry.out"
        quarry = self.bin / "quarry"
        quarry.write_text(
            "#!/bin/sh\n"
            'printf "%s\\n" "$*" >>"$QUARRY_LOG"\n'
            'cat "$QUARRY_OUTPUT" 2>/dev/null || true\n'
            'exit "${QUARRY_STATUS:-0}"\n')
        quarry.chmod(0o755)
        self.env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}",
                        QUARRY_LOG=str(self.log), QUARRY_OUTPUT=str(self.output))

    def run_handler(self, command, packages=b"", status="0"):
        self.output.write_bytes(packages)
        if self.log.exists():
            self.log.unlink()
        code = 'source "$1"; command_not_found_handle "$2"; printf "rc=%s\\n" "$?"'
        result = subprocess.run(
            ["bash", "--noprofile", "--norc", "-c", code, "bash", str(NOT_FOUND), command],
            env=dict(self.env, QUARRY_STATUS=status),
            text=True, capture_output=True, timeout=10,
        )
        return result, result.stderr.splitlines()

    def test_one_provider_prints_install_command(self):
        result, lines = self.run_handler("missing-tool", b"package-one\n")
        self.assertEqual(result.stdout, "rc=127\n")
        self.assertEqual(lines, [
            "missing-tool: command not found",
            "Install it with: doas quarry install package-one",
        ])
        self.assertEqual(self.log.read_text(), "--porcelain provides -- missing-tool\n")

    def test_several_providers_are_listed(self):
        result, lines = self.run_handler("missing-tool", b"alpha\nbeta\n")
        self.assertEqual(result.stdout, "rc=127\n")
        self.assertEqual(lines, [
            "missing-tool: command not found",
            "It is in these packages: alpha beta",
        ])
        self.assertEqual(self.log.read_text(), "--porcelain provides -- missing-tool\n")

    def test_no_provider_prints_no_hint(self):
        result, lines = self.run_handler("missing-tool", status="1")
        self.assertEqual(result.stdout, "rc=127\n")
        self.assertEqual(lines, ["missing-tool: command not found"])
        self.assertEqual(self.log.read_text(), "--porcelain provides -- missing-tool\n")

    def test_command_with_slash_is_not_looked_up(self):
        result, lines = self.run_handler("./missing-tool")
        self.assertEqual(result.stdout, "rc=127\n")
        self.assertEqual(lines, ["./missing-tool: command not found"])
        self.assertFalse(self.log.exists(), "quarry was called for a path command")


if __name__ == "__main__":
    unittest.main()
