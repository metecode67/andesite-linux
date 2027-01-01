"""Offline regression for the reducer + byte-exact two-layer #21/724 harness."""
import ast
import contextlib
import hashlib
import io
import re
import runpy
import shlex
import subprocess as sp
import sys
import tempfile
import unittest as ut
from pathlib import Path
from unittest.mock import MagicMock, patch

import guest

P = Path(__file__).resolve().parent
REPO = P.parents[3]
BASE = runpy.run_path(str(P / "prepare"))["BASE"]


def obj(t, id, props=None, **k):
    return {"type": "PipeWire:Interface:" + t, "id": id, "info": {"props": props or {}, **k}}


class Reduction(ut.TestCase):
    def test_real_schema_filters_out_other_clients_links_and_virtual_sink(self):
        n = [obj("Core", 0), obj("Device", 20, {"device.api": "alsa"}),
             obj("Node", 30, {"media.class": "Audio/Sink", "device.id": 20}),
             obj("Node", 40, {"media.class": "Stream/Output/Audio", "media.role": "Accessibility"}, state="running"),
             obj("Node", 41, {"media.class": "Stream/Output/Audio", "node.name": "private-title"}, state="running"),
             obj("Node", 42, {"media.class": "Audio/Sink", "node.name": "a-null-sink"}),
             obj("Node", 43, {"media.class": "Stream/Input/Audio", "media.role": "Accessibility"}, state="running")]
        def link(i, a, b, state):
            return obj("Link", i, **{"output-node-id": a, "input-node-id": b, "state": state})
        self.assertEqual(guest.counts(n), (1, 1, 0, 0, 0))
        self.assertEqual(guest.counts(n + [link(50,40,30,"active"),link(51,40,30,"paused"),
                                           link(52,41,30,"active"),link(53,40,42,"active"),
                                           link(54,43,30,"active")]), (1, 1, 3, 2, 1))
        n[3]["info"]["state"] = "idle"
        self.assertEqual(guest.counts(n), (1, 0, 0, 0, 0))

    def test_missing_graph_and_unavailable_command_do_not_become_healthy(self):
        for empty in ([], {}, [obj("Node", 1)]):
            with self.assertRaises(ValueError):
                guest.counts(empty)
        with patch.object(guest, "owner", return_value="unknown"), patch.object(guest, "observe"), patch.object(guest, "baseline", return_value="unknown"), \
             patch.object(guest.sp, "Popen", side_effect=FileNotFoundError), contextlib.redirect_stdout(io.StringIO()) as out:
            guest.main()
        self.assertIn("direct samples=0 errors=1 ", out.getvalue())
        self.assertIn("request=unavailable", out.getvalue())

    def test_baseline_requires_actual_quiet_not_timed_out_graph_or_lingering_source(self):
        t = [0.0]
        def advance(interval): t[0] += interval
        idle = (1, 0, 2, 0, 0, 0)  # known idle source, paused links are okay
        busy = (1, 1, 2, 2, 2, 1)
        with patch.object(guest.time, "monotonic", side_effect=lambda: t[0]), \
             patch.object(guest.time, "sleep", side_effect=advance):
            for state, expected in ((idle,"quiet"),(busy,"busy")):
                with patch.object(guest, "snapshot", return_value=state):
                    self.assertEqual(guest.baseline(), expected)
            with patch.object(guest, "snapshot", side_effect=ValueError()):
                self.assertEqual(guest.baseline(), "unknown")

    def test_pcm_only_first_playback_state_is_disclosed(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            for name, first in [("pcm0p", "state: RUNNING"),("pcm1p", "closed"),("pcm2c", "state: RUNNING")]:
                f = base / "card0" / name / "sub0/status"
                f.parent.mkdir(parents=True); f.write_text(first + "\nowner_pid: 31337\n")
            self.assertEqual(guest.pcm_running(base), 1)


class Host(ut.TestCase):
    @classmethod
    def setUpClass(cls):
        t = tempfile.TemporaryDirectory(); cls.addClassCleanup(t.cleanup)
        target = Path(t.name) / "trial"
        sp.run(["git", "init", "-q", target], check=True)
        objects = sp.check_output(["git", "-C", REPO, "rev-parse", "--path-format=absolute", "--git-path", "objects"], text=True).strip()
        (target/".git/objects/info/alternates").write_text(objects + "\n")
        sp.run(["git", "-C", target, "checkout", "-q", "--detach", BASE], check=True)
        sp.run(["git", "-C", target, "apply", REPO / ".github/diagnostics/build21-live-reader.patch"], check=True)
        cls.target = target; run = target / "tests/boot/run"; cls.before = run.read_text()
        assert hashlib.sha256(run.read_bytes()).hexdigest() == runpy.run_path(str(P/"prepare"))["OLD"]
        sp.run([sys.executable, P/"prepare", target], check=True, stdout=sp.DEVNULL)
        cls.ns = runpy.run_path(str(run)); cls.after = run.read_text()

    def test_exact_original_audio_and_installed_gate_unchanged(self):
        def funcs(source):
            return {n.name: ast.get_source_segment(source, n) for n in ast.parse(source).body
                    if isinstance(n, ast.FunctionDef) and n.name in {"audio_peak","check_reader_output","first_start"}}
        self.assertEqual(len(funcs(self.before)), 3)
        self.assertEqual(funcs(self.before), funcs(self.after))
        # Reapplying or replacing preexisting helper is refused; source unchanged.
        self.assertNotEqual(sp.run([sys.executable, P/"prepare", self.target], capture_output=True).returncode, 0)
        self.assertEqual((self.target/"tests/boot/run").read_text(), self.after)

    def test_no_capture_unknown_or_wrong_guest_never_gets_control(self):
        status = self.ns["reader_route_status"]
        for name, reply in (("screen-reader", "[0]: wav"), ("screen-reader", "unknown"), ("screen-reader", "\n"), ("first-start-reboot", "")):
            vm = MagicMock(); vm.name = name; vm.command.return_value = reply
            with contextlib.redirect_stdout(io.StringIO()):
                status(vm, 65530)
            vm.type.assert_not_called(); vm.key.assert_not_called()

    def test_original_failure_remains_authoritative_on_diagnostic_error(self):
        fn = self.ns["live_reader_probe"]; ns = fn.__globals__
        original = self.ns["Failure"]("screen-reader: no sound after the reader action")
        for reason in (original, self.ns["Failure"]("screen-reader: audio did not settle before the reader action"), ValueError("other")):
            vm = MagicMock(); vm.name = "screen-reader"; vm.expect.return_value = ("", "safe")
            v2 = MagicMock(side_effect=RuntimeError("must not replace original")); vm.command.return_value = ""
            with tempfile.TemporaryDirectory() as d, patch.dict(ns, check_reader_output=MagicMock(side_effect=reason), reader_route_status=v2, say=lambda _:None), patch.object(ns["time"], "sleep"), self.assertRaises(type(reason)) as caught:
                fn(vm, Path(d)/"disposable.wav", 4242)
            self.assertIs(caught.exception, reason)
            self.assertEqual(v2.call_count, int(reason is original))
        vm = MagicMock(); vm.name="screen-reader"
        with tempfile.TemporaryDirectory() as d, patch.dict(ns, check_reader_output=lambda *a: None, reader_route_status=v2):
            v2.reset_mock(); fn(vm, Path(d)/"nothing", 4242); v2.assert_not_called(); vm.key.assert_not_called()

    def test_allowlisted_status_and_hash_before_execution(self):
        status = self.ns["reader_route_status"]; ns=status.__globals__
        rows=["reader-v2 ready manager=yes client=no baseline=quiet"]
        values="samples=5 errors=1 sources=1 running=1 links=2 active=2 active_alsa=0 pcm_running=0"
        rows.extend([f"reader-v2 orca {values}", "reader-v2 direct-base=busy", f"reader-v2 direct {values}"]); rows.append("reader-v2 end request=ok")
        vm=MagicMock(); vm.name="screen-reader"; vm.command.return_value=""; vm.expect.side_effect=lambda pattern,_: re.fullmatch(pattern, rows.pop(0))
        program=b'print("verified-program")\n'; digest=hashlib.sha256(program).hexdigest()
        with patch.dict(ns, READER_STATUS_SHA=digest, READER_STATUS_URL="/reader-status-"+digest, say=lambda _:None):
            status(vm, 4242)
        vm.key.assert_called_once_with("insert","t"); vm.command.assert_called_once_with("human-monitor-command", **{"command-line":"info capture"})
        argv=shlex.split(vm.type.call_args.args[0]); code=argv[argv.index("-c")+1]
        def run(data): return sp.run([sys.executable,"-I","-c",code],input=data,capture_output=True,check=True).stdout
        self.assertEqual(run(program),b'verified-program\n'); self.assertEqual(run(b'print("wrong")'),b'')
        self.assertEqual(run(program+b' '*20000),b''); self.assertNotIn("wavcapture",argv)


if __name__ == "__main__":
    ut.main()
