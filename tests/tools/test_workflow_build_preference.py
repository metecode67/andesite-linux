"""Run the real workflow build-slice shell with inert tar/worker stubs.

The opt-in is only a ready-worker preference in the self-host pass; the
base-devel pass, shared deadline, cache readiness and return status stay put.
"""
from itertools import product
import os
from pathlib import Path
import re
import subprocess
import tempfile
import textwrap
import unittest


TOP = Path(__file__).resolve().parents[2]
WORKFLOW = TOP / ".github/workflows/build.yml"

# No real sudo, tar, package worker, host load query or cache operation.
# This function logs the exact argv and changes the shell's SECONDS only
# to model a base-devel pass consuming the same slice's time budget.
STUB = r'''
SECONDS=0
sudo() {
  if [ "$1" = tar ]; then
    [ "$*" = 'tar -C build -I zstd -xf stage1.tar.zst' ] || return 91
    printf 'tar\n' >> "$COMMANDS"
    return 0
  fi
  [ "$1" = --preserve-env=ANDESITE_UNSIGNED,ANDESITE_JOBS ] || return 92
  [ "$2" = tools/buildall ] && [ "$3" = --time-limit ] || return 93
  local left=$4
  shift 4
  {
    printf '%s' "$left"
    printf '\t%s' "$@"
    printf '\n'
  } >> "$COMMANDS"
  case "$*" in
    base-devel)
      SECONDS=$AFTER_BASE
      return "$BASE_RC"
      ;;
    '--self-host'|'--self-host --prefer llvm')
      return "$SELF_RC"
      ;;
    *) return 94 ;;
  esac
}
'''


class WorkflowBuildPreference(unittest.TestCase):
    def setUp(self):
        self.workflow = WORKFLOW.read_text()
        packages = self.workflow.split("\n  packages:\n", 1)[1].split("\n  image:\n", 1)[0]
        steps = re.split(r"(?m)^      - ", packages)
        matches = [s for s in steps if s.startswith("name: Build packages\n")]
        self.assertEqual(len(matches), 1)
        self.step = matches[0]
        self.script = textwrap.dedent(self.step.split("        run: |\n", 1)[1]).rstrip() + "\n"

    def run_slice(self, flag=None, base=0, self_host=0, after_base=0):
        with tempfile.TemporaryDirectory(prefix="build-preference-fixture-") as tmp:
            root = Path(tmp)
            (root / "build").mkdir()
            # The workflow removes this generated sentinel after the stub tar.
            (root / "stage1.tar.zst").write_bytes(b"not an archive")
            log = root / "commands"
            env = dict(PATH=os.defpath, HOME=tmp, LANG="C", COMMANDS=str(log),
                       BASE_RC=str(base), SELF_RC=str(self_host), AFTER_BASE=str(after_base))
            if flag is not None:
                env["PREFER_LLVM"] = flag
            p = subprocess.run(["/bin/bash", "-eo", "pipefail", "-c", STUB + self.script],
                               cwd=root, env=env, capture_output=True, text=True, timeout=10)
            self.assertTrue(log.exists(), p.stdout + p.stderr)
            records = log.read_text().splitlines()
            self.assertEqual(records[0], "tar", p.stdout + p.stderr)
            self.assertFalse((root / "stage1.tar.zst").exists())
            calls = []
            for line in records[1:]:
                time, *argv = line.split("\t")
                calls.append((int(time), argv))
            return p.returncode, calls

    def test_input_default_off_and_trial_only(self):
        self.assertRegex(self.workflow, r"(?m)^      prefer-llvm:\n"
                         r"        description: [^\n]+\n"
                         r"        type: boolean\n        default: false$")
        self.assertIn("if: steps.plan.outputs.ready != 'true'", self.step)
        route = "PREFER_LLVM: ${{ !inputs.publish && inputs.prefer-llvm }}"
        self.assertIn(route, self.step)
        self.assertEqual(len(re.findall(r"(?m)^\s+PREFER_LLVM:", self.workflow)), 1)
        self.assertEqual(self.workflow.count("--prefer llvm"), 1)

        # The exact boolean expression above supplies this four-case truth
        # table to the existing shell step (not the user's arbitrary text).
        for publish, prefer in product((False, True), repeat=2):
            with self.subTest(publish=publish, prefer=prefer):
                enabled = prefer and not publish
                rc, calls = self.run_slice(str(enabled).lower())
                expected = ["--self-host"] + (["--prefer", "llvm"] if enabled else [])
                self.assertEqual(rc, 0)
                self.assertEqual([argv for _, argv in calls], [["base-devel"], expected])
                self.assertTrue(all(109 <= left <= 110 for left, _ in calls))

    def test_only_explicit_true_enables_preference(self):
        for flag in (None, "", "false", "TRUE", "1", "yes"):
            with self.subTest(flag=flag):
                rc, calls = self.run_slice(flag)
                self.assertEqual(rc, 0)
                self.assertEqual([argv for _, argv in calls], [["base-devel"], ["--self-host"]])

    def test_shared_budget_and_base_devel_first(self):
        for flag in ("false", "true"):
            with self.subTest(flag=flag):
                rc, calls = self.run_slice(flag, after_base=3600)
                self.assertEqual(rc, 0)
                self.assertEqual(calls[0][1], ["base-devel"])
                self.assertTrue(49 <= calls[1][0] <= 50)  # not a fresh 110 minutes
                # 59 seconds left rounds down to zero: do not launch again.
                rc, calls = self.run_slice(flag, after_base=6541)
                self.assertEqual((rc, [a for _, a in calls]), (0, [["base-devel"]]))
                rc, calls = self.run_slice(flag, after_base=6600)
                self.assertEqual((rc, [a for _, a in calls]), (0, [["base-devel"]]))

    def test_failure_and_timeout_status_not_masked(self):
        for flag in ("false", "true"):
            with self.subTest(flag=flag):
                rc, calls = self.run_slice(flag, base=3)
                self.assertEqual((rc, [a for _, a in calls]), (0, [["base-devel"]]))
                rc, calls = self.run_slice(flag, base=7)
                self.assertEqual((rc, [a for _, a in calls]), (7, [["base-devel"]]))
                for status, expected in ((0, 0), (3, 0), (7, 7)):
                    rc, calls = self.run_slice(flag, self_host=status)
                    self.assertEqual(rc, expected)
                    self.assertEqual(len(calls), 2)
                    self.assertEqual(calls[0][1], ["base-devel"])


if __name__ == "__main__":
    unittest.main()
