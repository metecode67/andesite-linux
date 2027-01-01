"""Screen-reader boot probes: check the recording window without a VM or an ISO."""
import io
from pathlib import Path
import runpy
import shlex
import struct
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

boot = runpy.run_path(str(Path(__file__).with_name("run")))
g = boot["first_start"].__globals__


class Guest:
    """Only the payload of a QEMU capture is simulated; run the real test cases."""
    def __init__(self, work, name, events, audible, **options):
        self.name, self.events, self.audible = name, events, audible
        self.capture = None
        self.events.append(("machine", name, options))
        if name == "screen-reader":
            # An old check using a whole-VM recording would count this boot sound.
            (Path(work) / "speech.wav").write_bytes(b"\0" * 44 + struct.pack("<h", 30000))

    def __enter__(self):
        return self

    def __exit__(self, *_):
        pass

    def command(self, name, **args):
        assert name == "human-monitor-command"
        cmd = shlex.split(args["command-line"])
        if cmd[0] == "wavcapture":
            assert cmd[2:] == ["reader", "44100", "16", "2"] and self.capture is None
            self.capture = Path(cmd[1])
            self.out = self.capture.open("wb")
            # Emulate a buffered loud sample arriving before the reader action.
            self.out.write(b"\0" * 44 + struct.pack("<h", 24000))
            self.out.flush()
            self.events.append(("start", self.name))
        else:
            assert cmd == ["stopcapture", "0"] and self.capture is not None
            self.events.append(("retained", self.name, self.capture.exists()))
            self.out.close()
            self.capture = None
            self.events.append(("stop", self.name))
        return ""

    def key(self, *keys):
        self.events.append(("key", self.name, keys, self.capture is not None))
        if self.capture and self.audible and keys in (("tab",), ("insert", "t")):
            self.out.write(struct.pack("<h", -4096))
            self.out.flush()

    def type(self, *_):
        self.events.append(("type", self.name, self.capture is not None))

    def wait_picture(self, *_):
        pass

    def screenshot(self, *_):
        pass

    def expect(self, *_):
        pass


class ReaderOutput(unittest.TestCase):
    def exercise(self, name, audible):
        events = []
        clock = 0
        def sleep(delay):
            nonlocal clock
            clock += delay

        def user_check(vm):
            vm.type("synthetic doas input")
            events.append(("checked", vm.name))

        with tempfile.TemporaryDirectory(prefix="reader probe ") as tmp, patch.dict(g, {
            "SLOW": 1, "time": SimpleNamespace(monotonic=lambda: clock, time=lambda: clock, sleep=sleep),
            "wait_desktop": Mock(), "first_start_page": Mock(),
            "clicker": Mock(return_value=Mock()), "install": Mock(),
            "check_first_start_desktop": user_check, "power_off_seen": Mock(), "say": Mock(),
        }):
            ctx = SimpleNamespace(iso="desktop.iso", disk=lambda *_: "disk",
                                  vm=lambda work, name, **kw: Guest(work, name, events, audible, **kw))
            if audible:
                boot[name](ctx, Path(tmp))
            else:
                with self.assertRaisesRegex(boot["Failure"], "no sound"):
                    boot[name](ctx, Path(tmp))
        return events

    def test_live_boot_sound_cannot_pass_a_silent_reader(self):
        for audible in (False, True):
            with self.subTest(audible=audible):
                events = self.exercise("screen_reader", audible)
                self.assertIn(("key", "screen-reader", ("meta_l", "alt", "s"), True), events)
                self.assertIn(("stop", "screen-reader"), events)

    def test_installed_probe_is_only_after_login_and_user_check(self):
        for audible in (False, True):
            with self.subTest(audible=audible):
                events = self.exercise("first_start", audible)
                self.assertEqual([v for v in events if v[0] == "start"], [("start", "first-start-reboot")])
                self.assertLess(events.index(("checked", "first-start-reboot")), events.index(("start", "first-start-reboot")))
                self.assertIn(("key", "first-start-reboot", ("insert", "t"), True), events)
                self.assertFalse(any(v[2] for v in events if v[0] == "type"), "typed into a recording")
                self.assertIn(("stop", "first-start-reboot"), events)
                self.assertIn(("retained", "first-start-reboot", False), events)

    def test_new_pcm_is_scanned_in_bounded_reads(self):
        class Bounded(io.BytesIO):
            def read(self, size=-1):
                if not 0 < size <= 65536:
                    raise AssertionError("unbounded read")
                return super().read(size)
        data = Bounded(b"\0" * 131072 + b"\x01")
        self.assertEqual(boot["audio_peak"](data), 0)
        self.assertEqual(data.tell(), 131072)
        data.seek(0, 2)
        data.write(b"\xf0")  # the other half of a signed sample
        data.seek(131072)
        self.assertEqual(boot["audio_peak"](data), 4095)
        self.assertEqual(boot["audio_peak"](data), 0)  # no rescanning old audio

    def test_late_quiet_baseline_still_gets_a_full_response_window(self):
        with tempfile.TemporaryDirectory() as tmp:
            events, clock, cue = [], 0.0, []
            vm = Guest(Path(tmp), "probe", events, False)
            responded = False

            def sleep(delay):
                nonlocal clock, responded
                clock += delay
                # Sound queued before the cue takes a while to settle.
                if not cue and clock <= 56:
                    vm.out.write(struct.pack("<h", 24000))
                    vm.out.flush()
                # The reader does respond, but not within what is left of the
                # baseline's original 60-second deadline.
                if cue and clock >= cue[0] + 6 and not responded:
                    vm.out.write(struct.pack("<h", 4096))
                    vm.out.flush()
                    responded = True

            with patch.dict(g, {"SLOW": 1, "time": SimpleNamespace(monotonic=lambda: clock, sleep=sleep),
                                "say": Mock()}):
                boot["check_reader_output"](vm, Path(tmp) / "probe.wav",
                                            lambda: cue.append(clock), lambda: None, discard=True)
            self.assertEqual(cue, [58])
            self.assertTrue(responded)
            self.assertIn(("stop", "probe"), events)
            self.assertIn(("retained", "probe", False), events)

    def test_baseline_that_never_settles_has_its_own_timeout(self):
        with tempfile.TemporaryDirectory() as tmp:
            clock, events = 0.0, []
            vm = Guest(Path(tmp), "probe", events, False)
            start = Mock()

            def sleep(delay):
                nonlocal clock
                clock += delay
                vm.out.write(struct.pack("<h", 24000))
                vm.out.flush()

            with patch.dict(g, {"SLOW": 1, "time": SimpleNamespace(monotonic=lambda: clock, sleep=sleep),
                                "say": Mock()}):
                with self.assertRaisesRegex(boot["Failure"], "audio did not settle"):
                    boot["check_reader_output"](vm, Path(tmp) / "probe.wav", start, Mock(), discard=True)
            start.assert_not_called()
            self.assertEqual(clock, 60)
            self.assertIn(("stop", "probe"), events)

    def test_capture_stop_failure_does_not_mask_original_probe_failure(self):
        class StopFailure(Guest):
            def command(self, name, **args):
                reply = super().command(name, **args)
                if args["command-line"] == "stopcapture 0":
                    return "fixture failed to stop capture"
                return reply

        for audible in (False, True):
            with self.subTest(audible=audible), tempfile.TemporaryDirectory() as tmp:
                clock, events = 0.0, []
                vm = StopFailure(Path(tmp), "probe", events, audible)

                def sleep(delay):
                    nonlocal clock
                    clock += delay

                report = Mock()
                with patch.dict(g, {"SLOW": 1, "time": SimpleNamespace(monotonic=lambda: clock, sleep=sleep),
                                    "say": report}):
                    expected = "fixture failed to stop capture" if audible else "no sound after the reader action"
                    with self.assertRaisesRegex(boot["Failure"], expected):
                        boot["check_reader_output"](vm, Path(tmp) / "probe.wav",
                                                    lambda: vm.key("tab"), lambda: None, discard=True)
                self.assertIn(("stop", "probe"), events)
                self.assertIn(("retained", "probe", False), events)
                if not audible:
                    self.assertTrue(any("fixture failed to stop capture" in call.args[0]
                                        for call in report.call_args_list))


if __name__ == "__main__":
    unittest.main()
