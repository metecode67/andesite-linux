"""Boot harness checks that need neither a built distribution nor root."""
import concurrent.futures
import os
import shlex
from pathlib import Path
import runpy
import shutil
import socket
import subprocess
import sys
import tempfile
import unittest
from contextlib import nullcontext, redirect_stdout
from io import StringIO
from types import SimpleNamespace
from unittest.mock import Mock, call, patch

import vm as vm_module
from vm import Failure, VM

HERE = Path(__file__).resolve().parent
RUNNER = HERE / "run"
LAUNCHER = HERE.parents[1] / "image/run"
boot = runpy.run_path(str(RUNNER))


def network_repo(repo, package="bc"):
    repo.mkdir(exist_ok=True)
    (repo / "andesite.db.sig").write_bytes(b"fixture")
    with (repo / "andesite.db").open("w") as db:
        for name in ("linux", package):
            filename = f"{name}-1-1.x86_64.qpk"
            (repo / filename).write_bytes(b"fixture")
            db.write(f"name = {name}\nversion = 1-1\nfile = {filename}\n\n")


class Harness(unittest.TestCase):
    def probe(self, data):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        vm = VM.__new__(VM)
        vm.name, vm.dir = "display", Path(tmp.name)
        vm.command = lambda cmd, filename: Path(filename).write_bytes(data)
        return vm

    def test_probe_pixel_boundaries(self):
        # The first colour starts with whitespace. It is part of the image.
        data = bytearray(b"\n\x20\x40" * 98)
        data[-3:] = b"\n\x20\x41"
        vm = self.probe(b"P6\n98 1\n255\n" + data)
        self.assertEqual(vm.colors("probe"), 2)
        self.assertEqual(list(vm.dir.iterdir()), [])

    def test_scaled_screen_probes(self):
        w, h = 640, 480
        data = bytearray(w * h * 3)
        for y in (105, 451 + 14):
            offset = ((h * y // 800) * w + w // 2) * 3
            data[offset:offset + 3] = bytes([244, 128, 45])
        vm = self.probe(b"P6\n640 480\n255\n" + data)
        self.assertTrue(vm.is_splash())
        self.assertTrue(vm.accent_at(640, 451))
        self.assertFalse(vm.accent_at(650, 451))
        self.assertEqual(list(vm.dir.iterdir()), [])

    def test_text_console_sparse_palette_and_rejection(self):
        w, h = 1280, 800
        pixels = bytearray(w * h * 3)
        header = f"P6\n{w} {h}\n255\n".encode()

        def rect(x0, y0, color):
            for y in range(y0, y0 + 10):
                for x in range(x0, x0 + 40):
                    off = (y * w + x) * 3
                    pixels[off:off + 3] = color

        # Reproduce build #19's black console, sparse gray and green text,
        # and a rare blue pixel missed by the old 97-pixel sampling stride.
        rect(8, 20, b"\xaa\xaa\xaa")
        rect(8, 40, b"U\xffU")
        pixels[3:6] = b"UU\xff"
        vm = self.probe(header + pixels)
        self.assertEqual(vm.colors("probe"), 3)
        self.assertTrue(vm.is_text_console())
        # A monochrome VT is also valid.
        rect(8, 40, b"\xaa\xaa\xaa")
        pixels[3:6] = b"\0\0\0"
        vm = self.probe(header + pixels)
        self.assertEqual(vm.colors("probe"), 2)
        self.assertTrue(vm.is_text_console())

        # A splash can also have a small palette and contrasting strokes.
        # The known logo sample must reject it on the same captured frame.
        rect(w // 2 - 10, h * 105 // 800 - 3, bytes((244, 128, 45)))
        vm = self.probe(header + pixels)
        self.assertTrue(vm.is_splash())
        vm.command = Mock(wraps=vm.command)
        self.assertFalse(vm.is_text_console())
        vm.command.assert_called_once()

        # Blank, one stray pixel, low-contrast and high-palette splash-like
        # images must not satisfy the visual console check.
        small = b"P6\n32 32\n255\n"
        cases = (b"\0" * 3072,
                 b"\xff\xff\xff" + b"\0" * 3069,
                 b"\x01\x01\x01" * 32 + b"\0" * (3072 - 96),
                 b"".join(bytes((i, i * 3, 255 - i)) for i in range(32)) + b"\0" * (3072 - 96))
        for data in cases:
            with self.subTest(data=data[:12]):
                self.assertFalse(self.probe(small + data).is_text_console())

    def test_text_console_wait_is_bounded(self):
        w, h = 640, 480
        header = f"P6\n{w} {h}\n255\n".encode()
        blank = bytes(w * h * 3)
        def rect(x0, y0, color):
            pixels = bytearray(blank)
            for y in range(y0, y0 + 10):
                for x in range(x0, x0 + 40):
                    off = (y * w + x) * 3
                    pixels[off:off + 3] = color
            return header + pixels
        splash = rect(w // 2 - 10, h * 105 // 800 - 3, bytes((244, 128, 45)))
        text = rect(8, 20, b"\xaa\xaa\xaa")
        blank = header + blank

        vm = self.probe(b"")
        vm.proc = SimpleNamespace(poll=lambda: None)
        frames = iter((blank, splash, text))
        vm.command = Mock(side_effect=lambda cmd, filename: Path(filename).write_bytes(next(frames)))
        vm.screenshot, vm.log = Mock(), Mock()
        with patch("vm.SLOW", 1), patch("vm.time.monotonic", side_effect=[0, 0.5, 1.5, 2.5]), \
             patch("vm.time.sleep"):
            evidence = vm.wait_text_console("console", 3)
        self.assertEqual(vm.command.call_count, 3)
        self.assertEqual(evidence, vm.dir / "console.ppm")
        self.assertEqual(evidence.read_bytes(), text)
        self.assertEqual(list(vm.dir.iterdir()), [evidence])
        vm.screenshot.assert_not_called()  # no racing second capture
        vm.log.assert_called_once_with(f"{vm.name}: screenshot {evidence}")

        for name, invalid in (("blank", blank), ("stuck splash", splash)):
            with self.subTest(name=name):
                vm = self.probe(invalid)
                vm.proc = SimpleNamespace(poll=lambda: None)
                vm.command = Mock(wraps=vm.command)
                vm.screenshot = Mock()
                with patch("vm.SLOW", 1), patch("vm.time.monotonic", side_effect=[0, 0.5, 1.5, 3]), \
                     patch("vm.time.sleep"):
                    with self.assertRaisesRegex(Failure, "text console"):
                        vm.wait_text_console("console", 3)
                self.assertEqual(vm.command.call_count, 2)
                vm.screenshot.assert_called_once_with("console-timeout")
                self.assertEqual(list(vm.dir.iterdir()), [])

    def test_live_splash_checks_keyboard_marker_before_shutdown(self):
        for case, problem in (
            ("success", None), ("no console", "no visible console"),
            ("no response", "no keyboard response"), ("shutdown fails", "shutdown failed"),
            ("no splash", "splash did not stay"),
        ):
            with self.subTest(case=case):
                vm = Mock()
                vm.colors.return_value = 0 if case == "no splash" else 250
                if case == "no console":
                    vm.wait_text_console.side_effect = Failure(problem)
                if case == "no response":
                    vm.expect.side_effect = Failure(problem)
                ctx = Mock()
                ctx.vm.return_value = nullcontext(vm)
                poweroff = Mock()
                if case == "shutdown fails":
                    poweroff.side_effect = Failure(problem)
                token = "0123456789abcdef"
                with patch.dict(boot["live_splash"].__globals__,
                                {"SLOW": 1, "time": Mock(), "power_off_seen": poweroff,
                                 "secrets": SimpleNamespace(token_hex=lambda n: token)}):
                    if problem is None:
                        boot["live_splash"](ctx, HERE)
                    else:
                        with self.assertRaisesRegex(Failure, problem):
                            boot["live_splash"](ctx, HERE)
                if case == "no splash":
                    vm.wait_text_console.assert_not_called()
                    vm.screenshot.assert_not_called()
                else:
                    vm.wait_text_console.assert_called_once_with("console", 3)
                    self.assertEqual(vm.screenshot.call_count, 9)
                if case in ("no console", "no splash"):
                    vm.type.assert_not_called()
                    vm.expect.assert_not_called()
                else:
                    self.assertIn("echo splash-shell-" + token, vm.type.call_args.args[0])
                    vm.expect.assert_called_once_with("^splash-shell-" + token + "$", 30)
                if case in ("success", "shutdown fails"):
                    poweroff.assert_called_once_with(vm)
                else:
                    poweroff.assert_not_called()

    def test_bad_screendump(self):
        for data in (b"", b"P6\n0 0\n255\n", b"P6\n800 600\n255\nabc"):
            vm = self.probe(data)
            with self.subTest(data=data), self.assertRaisesRegex(Failure, "display.*screendump"):
                vm.is_splash()
            self.assertEqual(list(vm.dir.iterdir()), [])

    @staticmethod
    def picture_fixture(w, h, count, logo=None):
        pixels = bytearray(w * h * 3)
        # Exactly count colours including black at the sampled 97-pixel
        # stride. Logo samples may be deliberately outside that stride.
        for i in range(1, count):
            offset = i * 97 * 3
            pixels[offset:offset + 3] = i.to_bytes(3, "big")
        if logo is not None:
            offset = (h * logo // 800 * w + w // 2) * 3
            pixels[offset:offset + 3] = bytes((244, 128, 45))
        return f"P6\n{w} {h}\n255\n".encode() + pixels

    def test_picture_probe_matches_existing_predicates_on_one_capture(self):
        for w, h in ((640, 480), (1280, 800)):
            for count, logo in ((1, None), (3, None), (199, None),
                                (200, None), (250, None), (250, 105), (250, 268)):
                data = self.picture_fixture(w, h, count, logo)
                vm = self.probe(data)
                colors, splash = vm.colors("probe"), vm.is_splash()
                self.assertEqual(colors, count)
                self.assertEqual(splash, logo is not None)
                vm.command = Mock(wraps=vm.command)
                for minimum, skip in ((3, False), (3, True), (200, False), (200, True)):
                    with self.subTest(w=w, h=h, count=count, logo=logo, minimum=minimum, skip=skip):
                        vm.command.reset_mock()
                        expected = colors >= minimum and not (skip and splash)
                        self.assertEqual(vm.picture_ready(minimum, skip), expected)
                        vm.command.assert_called_once()
                        self.assertEqual(list(vm.dir.iterdir()), [])

    def test_picture_wait_rejects_changing_splash_then_blank(self):
        frames = iter(self.picture_fixture(640, 480, n, logo)
                      for n, logo in ((250, 105), (1, None), (250, None)))
        vm = self.probe(b"")
        vm.proc = SimpleNamespace(poll=lambda: None)
        vm.command = Mock(side_effect=lambda cmd, filename: Path(filename).write_bytes(next(frames)))
        evidence = vm.dir / "console.png"
        vm.screenshot = Mock(return_value=evidence)
        with patch("vm.SLOW", 1), patch("vm.time.monotonic", side_effect=[0, 1, 2, 3]), \
             patch("vm.time.sleep") as sleep:
            self.assertEqual(vm.wait_picture("console", 90, at_least=3, skip_splash=True), evidence)
        # The old two-capture check could combine the first frame's richness
        # with the second frame's lack of logo and accept a blank screen.
        self.assertEqual(vm.command.call_count, 3)
        self.assertEqual(sleep.call_args_list, [call(1)] * 2)
        vm.screenshot.assert_called_once_with("console")

    def test_picture_wait_allows_splash_when_requested(self):
        vm = self.probe(self.picture_fixture(640, 480, 250, 268))
        vm.proc = SimpleNamespace(poll=lambda: None)
        vm.command = Mock(wraps=vm.command)
        evidence = vm.dir / "grub.png"
        vm.screenshot = Mock(return_value=evidence)
        with patch("vm.SLOW", 1), patch("vm.time.monotonic", side_effect=[0, 1]), \
             patch("vm.time.sleep") as sleep:
            self.assertEqual(vm.wait_picture("grub", 90), evidence)
        vm.command.assert_called_once()
        sleep.assert_not_called()
        vm.screenshot.assert_called_once_with("grub")

    def test_console_wait_times_out_on_a_stuck_splash(self):
        for data in (self.picture_fixture(640, 480, 250, 105),
                     self.picture_fixture(640, 480, 1)):
            with self.subTest(data=data[:24]):
                vm = self.probe(data)
                vm.proc = SimpleNamespace(poll=lambda: None)
                vm.command = Mock(wraps=vm.command)
                vm.screenshot = Mock()
                with patch("vm.SLOW", 1), patch("vm.time.monotonic", side_effect=[0, 1, 90]), \
                     patch("vm.time.sleep") as sleep:
                    with self.assertRaisesRegex(Failure, "console"):
                        vm.wait_picture("console", 90, at_least=3, skip_splash=True)
                vm.command.assert_called_once()
                sleep.assert_called_once_with(1)
                vm.screenshot.assert_called_once_with("console-timeout")
                self.assertEqual(list(vm.dir.iterdir()), [])

    def test_picture_wait_ended_machine_has_no_probe_or_evidence(self):
        vm = self.probe(b"")
        vm.proc = SimpleNamespace(poll=lambda: 1)
        vm.command, vm.screenshot = Mock(), Mock()
        with patch("vm.SLOW", 1), patch("vm.time.monotonic", side_effect=[0, 1]), \
             patch("vm.time.sleep") as sleep:
            with self.assertRaisesRegex(Failure, "machine ended"):
                vm.wait_picture("console", 90, skip_splash=True)
        vm.command.assert_not_called()
        vm.screenshot.assert_not_called()
        sleep.assert_not_called()

    def test_wait_desktop_keeps_settle_and_timeout_evidence(self):
        for ready in (True, False):
            with self.subTest(ready=ready):
                # A changing splash and blank must not satisfy the desktop
                # check. A rich non-splash frame can succeed after settling.
                frames = iter(self.picture_fixture(640, 480, n, logo)
                              for n, logo in ((250, 268), (1, None), (250, None) if ready else (1, None)))
                vm = self.probe(b"")
                vm.command = Mock(side_effect=lambda cmd, filename: Path(filename).write_bytes(next(frames)))
                vm._read = Mock()
                evidence = vm.dir / "welcome.png"
                vm.screenshot = Mock(return_value=evidence)
                clock = Mock()
                clock.time.side_effect = [0, 1, 3, 5, 90]
                with patch.dict(boot["wait_desktop"].__globals__, {"SLOW": 1, "time": clock}):
                    if ready:
                        self.assertEqual(boot["wait_desktop"](vm, "welcome", 90), evidence)
                    else:
                        with self.assertRaisesRegex(Failure, "no graphical session"):
                            boot["wait_desktop"](vm, "welcome", 90)
                self.assertEqual(vm.command.call_count, 3)
                self.assertEqual(vm._read.call_args_list, [call(0.1)] * 3)
                self.assertEqual(clock.sleep.call_args_list,
                                 [call(2)] * 3 + ([call(4)] if ready else []))
                vm.screenshot.assert_called_once_with("welcome" if ready else "welcome-timeout")

    def test_selection(self):
        def run(*args):
            return subprocess.run([sys.executable, RUNNER, *args], capture_output=True, text=True)
        self.assertEqual(run("--list", "-k", "live_bios").stdout, "live_bios\n")
        for args in (("-k", "typo"), ("-j", "0"), ("--package", "two names"), ("--vm-size", "typo")):
            self.assertEqual(run(*args).returncode, 2)
        self.assertIn("no such image", run(HERE / "missing.iso").stderr)

    def test_parallel_cases_start_long_first_but_report_in_declaration_order(self):
        # Exercise main with its real registry, selection and result handling.
        # A deterministic executor records submission order and calls each
        # submitted worker synchronously; no QEMU or host networking is needed.
        names = list(boot["TESTS"])
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            iso = root / "test.iso"
            iso.touch()
            network_repo(root / "repo")
            for desktop, prefix, workers, require_all in (
                (True, "", 2, True), (False, "", 2, False),
                (True, "install", 2, True), (True, "install", 1, True),
                (False, "screen_reader", 2, True),
            ):
                with self.subTest(desktop=desktop, prefix=prefix, workers=workers, require_all=require_all):
                    ran = []
                    selected = [n for n in names if prefix in n]
                    skipped = {n for n in selected if "desktop" in boot["TESTS"][n][1] and not desktop}
                    def fixture(name):
                        def case(ctx, work):
                            ran.append(name)
                            if name == "install_interactive":
                                raise Failure("fixture failure")
                        return case
                    tests = {n: (fixture(n), boot["TESTS"][n][1]) for n in names}
                    listing = "/iwd-1.qpk\n" + ("/andesite-shell-1.qpk\n" if desktop else "")
                    args = [str(RUNNER), "-k", prefix, "-j", str(workers), "--expect-profile",
                            "desktop" if desktop else "standard", str(iso)]
                    if require_all:
                        args.append("--require-all")
                    with patch.object(sys, "argv", args), patch("shutil.which", return_value="/fixture"), \
                         patch("subprocess.run", return_value=SimpleNamespace(returncode=0, stdout=listing)), \
                         patch("http.server.ThreadingHTTPServer", return_value=Mock(server_port=1)), \
                         patch("concurrent.futures.ThreadPoolExecutor") as executor, \
                         patch.dict(boot["main"].__globals__, {"BUILD": root, "OUT": root / "out", "TESTS": tests}), \
                         redirect_stdout(StringIO()) as log:
                        pool = executor.return_value.__enter__.return_value
                        pool.map.side_effect = lambda fn, order: list(map(fn, order))
                        if require_all and skipped:
                            with patch("sys.stderr", new_callable=StringIO):
                                self.assertEqual(boot["main"](), 1)
                            executor.assert_not_called()
                            self.assertEqual(ran, [])
                            continue
                        self.assertEqual(boot["main"](), "install_interactive" in selected)
                    executor.assert_called_once_with(workers)
                    pool.map.assert_called_once()
                    submitted = pool.map.call_args.args[1]
                    self.assertCountEqual(submitted, selected)
                    self.assertEqual(ran, [n for n in submitted if n not in skipped])
                    if workers > 1:
                        self.assertEqual(submitted[0], "first_start" if not prefix else "install_graphical")
                        # Standard skips first_start and graphical install, but
                        # its longest actual case must still run first.
                        if not desktop:
                            self.assertEqual(ran[0], "install_interactive")
                    else:
                        self.assertEqual(submitted, selected)
                    summary = [line.rsplit("  ", 2)[:2] for line in log.getvalue().split("\n\n")[-1].splitlines()]
                    self.assertEqual(summary, [
                        ["skip (no desktop on the image)" if n in skipped else
                         "FAIL" if n == "install_interactive" else "PASS", n] for n in selected
                    ])

    def test_vm_size_reaches_qemu_and_preserves_case_defaults(self):
        # Run the actual CLI, ISO selection, case and VM constructor; stop
        # at exec. No host network, guest, display or KVM access is needed.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            iso = root / "desktop.iso"
            iso.touch()
            listing = SimpleNamespace(returncode=0, stdout="/iwd-1.qpk\n/andesite-shell-1.qpk\n")
            server = Mock(server_port=1)
            for case, vm_name, default_ram in (
                ("live_bios", "live-bios", 2048), ("live_desktop_std_vga", "live-std-vga", 3072)
            ):
                for size, cpus, mib in ((None, 2, default_ram), ("2cpu-4g", 2, 4096), ("8cpu-16g", 8, 16384)):
                    with self.subTest(case=case, size=size):
                        args = [str(RUNNER), "-k", case, "--expect-profile", "desktop", "--require-all", str(iso)]
                        if size:
                            args += ["--vm-size", size]
                        with patch.object(sys, "argv", args), patch("shutil.which", return_value="/fixture"), \
                             patch("subprocess.run", return_value=listing), \
                             patch("concurrent.futures.ThreadPoolExecutor", wraps=concurrent.futures.ThreadPoolExecutor) as pool, \
                             patch("http.server.ThreadingHTTPServer", return_value=server), \
                             patch("subprocess.Popen", side_effect=Failure("stopped at QEMU launch")) as launch, \
                             patch.dict(boot["main"].__globals__, {"OUT": root / "out"}), redirect_stdout(StringIO()) as log:
                            self.assertEqual(boot["main"](), 1)
                        pool.assert_called_once_with(1 if size else 2)
                        launch.assert_called_once()
                        argv = launch.call_args.args[0]
                        self.assertEqual(argv[0], "qemu-system-x86_64")
                        self.assertEqual(argv[argv.index("-smp") + 1], str(cpus))
                        self.assertEqual(argv[argv.index("-m") + 1], str(mib))
                        command = (root / "out" / case / vm_name / "command").read_text()
                        self.assertEqual(shlex.split(command), argv)
                        if size:
                            self.assertIn(f"{cpus} vCPUs, {mib} MiB; at most 1 concurrent", log.getvalue())
                        self.assertNotIn("QEMU launch to live serial prompt", log.getvalue())

    def test_serial_prompt_sample_excludes_shell_setup_and_later_checks(self):
        # Use a fake clock: reaching the first prompt and making a test-ready
        # shell are different endpoints. Never substitute total test time.
        vm = Mock(buf="Linux version", launch_time=100.0)
        vm.run.return_value = "squashfs"
        guest = Mock()
        guest.__enter__ = Mock(return_value=vm)
        guest.__exit__ = Mock(return_value=False)
        ctx = SimpleNamespace(vm=Mock(return_value=guest), iso="test.iso", text="minimal", port=1)
        for size in (None, "2cpu-4g"):
            ctx.vm_size = size
            clock, say = Mock(), Mock()
            clock.monotonic.return_value = 108.375
            clock.time.return_value = 0
            def prepare():
                clock.monotonic.return_value = 140.0
            vm.prepare_shell.side_effect = prepare
            with patch.dict(boot["live_bios"].__globals__, {"time": clock, "say": say, "check_services": Mock(),
                            "check_network": Mock(), "check_defaults": Mock(), "power_off": Mock()}):
                boot["live_bios"](ctx, Path("."))
            if size:
                say.assert_called_once_with("live_bios: QEMU launch to live serial prompt: 8.375 s")
            else:
                say.assert_not_called()

    def test_required_cases_must_run_on_the_selected_profile(self):
        # The release wrapper names the image and chooses strictness; keep the
        # real selection, skip, summary and exit paths, but never boot a VM.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            images = root / "build/images"
            images.mkdir(parents=True)
            (root / "distro.conf").write_text("DISTRO_VERSION=test\n")
            desktop = images / "andesite-test-x86_64.iso"
            standard = images / "andesite-test-standard-x86_64.iso"
            listing = "'/andesite/repo/iwd-3.12-1.x86_64.qpk'\n"
            for iso in (desktop, standard):
                iso.write_text(listing)
            # Stand-in for xorriso's listing; the image profiles and actual
            # registered tests are otherwise interpreted by the normal runner.
            (root / "xorriso").write_text('#!/bin/sh\ncat "$2"\n')
            (root / "xorriso").chmod(0o755)
            for name in ("qemu-img", "qemu-system-x86_64"):
                (root / name).symlink_to("/bin/false")
            runner = root / "tests/boot/run"
            runner.parent.mkdir(parents=True)
            runner.write_text(f"""#!{sys.executable}
import runpy, sys
from unittest.mock import Mock, patch
boot = runpy.run_path({str(RUNNER)!r})
for name, (_, needs) in boot["TESTS"].items():
    boot["TESTS"][name] = (lambda ctx, work: None, needs)
with patch("http.server.ThreadingHTTPServer", return_value=Mock(server_port=1)):
    sys.exit(boot["main"]())
""")
            runner.chmod(0o755)
            env = dict(os.environ, PATH=tmp + os.pathsep + os.environ["PATH"],
                       ANDESITE_BUILD=str(root / "build"))
            wrapper = HERE.parents[1] / ".github/scripts/boot-image.sh"

            def run(*args):
                return subprocess.run(args, cwd=root, env=env, text=True, capture_output=True, timeout=10)

            result = run(wrapper, "desktop")
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("require a desktop image", result.stderr)
            self.assertIn("screen_reader", result.stderr)
            self.assertNotIn("PASS", result.stdout)
            # A missing host repository must not cost an installation or
            # erase a previous log. Live tests need only the ISO.
            previous = root / "build/test/boot/install_bios/serial.log"
            previous.parent.mkdir(parents=True)
            previous.write_text("previous result")
            result = run(runner, "-k", "install_bios", standard)
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertIn("andesite.db", result.stderr)
            self.assertNotIn("testing ", result.stdout)
            self.assertEqual(previous.read_text(), "previous result")
            result = run(runner, "-k", "live_bios", standard)
            self.assertEqual(result.returncode, 0, result.stderr)

            network_repo(root / "build/repo")
            result = run(wrapper, "standard")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("PASS  live_bios ", result.stdout)
            self.assertIn("skip (no desktop on the image)  screen_reader ", result.stdout)
            result = run(runner, "--require-all", "-k", "screen_reader", standard)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("screen_reader", result.stderr)
            result = run(runner, "--require-all", "-k", "live_bios", standard)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("PASS  live_bios ", result.stdout)
            desktop.write_text(listing + "'/andesite/repo/andesite-shell-1.0-82.x86_64.qpk'\n")
            result = run(wrapper, "desktop")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("PASS  screen_reader ", result.stdout)
            self.assertIn("PASS  first_start ", result.stdout)
            self.assertNotIn("skip (", result.stdout)

            # A standard release slot must not accept the desktop image twice,
            # or silently downgrade a missing standard repository to minimal.
            standard.write_bytes(desktop.read_bytes())
            result = run(wrapper, "standard")
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("expected standard", result.stderr)
            self.assertNotIn("PASS", result.stdout)
            standard.write_text("'/andesite/repo/musl-1.2.6-1.x86_64.qpk'\n")
            result = run(wrapper, "standard")
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("expected standard", result.stderr)
            self.assertNotIn("PASS", result.stdout)

            # In an ad hoc run against minimal media, ordinary optional skips
            # still apply. The developer didn't ask for a specific profile.
            result = run(runner, "-k", "live_bios", standard)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("PASS  live_bios ", result.stdout)

            # Both release profiles carry the standard text install target.
            desktop.write_text("'/andesite/repo/andesite-shell-1.0-82.x86_64.qpk'\n")
            result = run(wrapper, "desktop")
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("expected desktop", result.stderr)
            self.assertNotIn("PASS", result.stdout)

    def test_network_repository_uses_the_requested_package_and_indexed_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            network_repo(repo, "sonic")
            check = boot["check_network_repo"]
            check(repo, "sonic")
            with self.assertRaisesRegex(Failure, "--package"):
                check(repo, "bc")
            for name in ("andesite.db.sig", "linux-1-1.x86_64.qpk", "sonic-1-1.x86_64.qpk"):
                with self.subTest(name=name):
                    path = repo / name
                    path.unlink()
                    with self.assertRaisesRegex(Failure, name):
                        check(repo, "sonic")
                    path.touch()
                    with self.assertRaisesRegex(Failure, name):
                        check(repo, "sonic")
                    path.write_bytes(b"fixture")

    def test_unreadable_repository(self):
        with patch("subprocess.run", return_value=SimpleNamespace(returncode=1, stderr="bad image")):
            with self.assertRaisesRegex(Failure, "bad image"):
                boot["Context"]("broken.iso")

    def test_boot_requires_started_services_by_exact_name(self):
        vm = Mock()
        vm.name = "guest"
        status = ("[[+]     ] boot\n[{+}     ] sysinit\n[{+}     ] udevd (pid: 181)\n"
                  "[{+}     ] syslogd (pid: 334)\n[{+}     ] dhcpcd (pid: 336)")
        for row in ("[     {-}] dhcpcd", "[{s}     ] dhcpcd", "[{+}     ] dhcpcd-helper"):
            vm.run.side_effect = [status.replace("[{+}     ] dhcpcd (pid: 336)", row), ""]
            with self.subTest(row=row), self.assertRaisesRegex(Failure, "dhcpcd"):
                boot["check_services"](vm)
        vm.run.side_effect = [status + "\n[     {X}] chronyd (exit status: 1)"]
        with self.assertRaisesRegex(Failure, "chronyd"):
            boot["check_services"](vm)

        # An explicitly started service has an inner pair of brackets.
        vm.run.side_effect = [status + "\n[     {-}] optional-X11", ""]
        boot["check_services"](vm)
        self.assertEqual(vm.run.call_args_list[-2], call("doas dinitctl list"))

    def test_boot_waits_for_transitions_and_fails_on_timeout(self):
        vm = Mock()
        vm.name = "guest"
        ready = "\n".join(f"[{{+}}     ] {s}" for s in ("sysinit", "udevd", "syslogd", "dhcpcd", "boot"))
        starting = ready.replace("[{+}     ] boot", "[{ }<<   ] boot")
        clock = SimpleNamespace(monotonic=Mock(), sleep=Mock())
        with patch.dict(boot["check_services"].__globals__, time=clock, SLOW=1, say=Mock()):
            clock.monotonic.side_effect = [0, 1]
            vm.run.side_effect = [starting, ready, ""]
            boot["check_services"](vm)
            clock.sleep.assert_called_once_with(3)
            for marker in ("<<", ">>"):
                clock.monotonic.side_effect = [0, 61]
                vm.run.side_effect = [starting.replace("<<", marker), ""]
                with self.subTest(marker=marker), self.assertRaisesRegex(Failure, "still changing: boot"):
                    boot["check_services"](vm)

    @patch("time.sleep")
    def test_only_a_temporary_chrony_client_can_delay_the_port_check(self, sleep):
        vm = Mock()
        vm.name = "installed"
        normal = ("udp UNCONN 0 0 127.0.0.1:323 0.0.0.0:*\n"
                  "udp UNCONN 0 0 [::1]:323 [::]:*\n"
                  "udp UNCONN 0 0 0.0.0.0:68 0.0.0.0:*\n"
                  "udp UNCONN 0 0 *:546 *:*\n")
        client = 'udp UNCONN 0 0 0.0.0.0:58148 0.0.0.0:* users:(("chronyd",pid=341,fd=9))'
        vm.run.side_effect = [normal]
        boot["check_ports"](vm)
        sleep.assert_not_called()
        for transient in (client, client.replace("0.0.0.0", "[::]")):
            with self.subTest(transient=transient):
                sleep.reset_mock()
                vm.run.side_effect = [normal + transient, normal]
                boot["check_ports"](vm)
                sleep.assert_called_once_with(2)
        sleep.reset_mock()
        vm.run.side_effect = [client] * 4
        with self.assertRaisesRegex(Failure, "58148"):
            boot["check_ports"](vm)
        self.assertEqual(sleep.call_count, 3)
        for line in (client.replace("58148", "123"), client.replace("chronyd", "other"),
                     client.replace("fd=9))", 'fd=9),("other",pid=342,fd=3))'),
                     client.replace("0.0.0.0:*", "192.0.2.10:123"),
                     client.replace("58148", "99999"),
                     client.split(" users:")[0],
                     "tcp LISTEN 0 5 0.0.0.0:68 0.0.0.0:*",
                     "tcp LISTEN 0 5 [::]:546 [::]:*"):
            sleep.reset_mock()
            vm.run.side_effect = [normal + client + "\n" + line]
            with self.subTest(line=line), self.assertRaisesRegex(Failure, "open port"):
                boot["check_ports"](vm)
            sleep.assert_not_called()

    def test_boot_defaults_require_a_successful_package_check(self):
        vm = Mock()
        vm.name = "live"
        modes = "\n".join(f"{mode} root file" for mode in ("600", "600", "600", "750", "640", "640"))
        summary = ":: 101 packages checked, 0 problems"
        failed_command = None

        def run(cmd, *args, check=True, **kwargs):
            if cmd == failed_command and check:
                raise Failure("guest command failed")
            if cmd.startswith("doas stat"):
                return modes
            if cmd == "man -k reboot":
                return "reboot(8)"
            if cmd.startswith("doas quarry verify"):
                return summary
            return ""

        vm.run.side_effect = run
        for summary in (":: 101 packages checked, 10 problems", ":: 0 packages checked, 0 problems", "",
                        "not a verification summary: :: 101 packages checked, 0 problems",
                        ":: -1 packages checked, 0 problems"):
            with self.subTest(summary=summary), self.assertRaises(Failure):
                boot["check_defaults"](vm)
        summary = "base: /etc/hosts: contents differ (configuration file)\n:: 101 packages checked, 0 problems"
        vm.run.reset_mock(side_effect=False)
        boot["check_defaults"](vm)
        commands = [call.args[0] for call in vm.run.call_args_list]
        self.assertIn("&& doas find /usr /etc", commands[0])
        self.assertTrue(any("set -o pipefail; man 1 ls" in cmd for cmd in commands))
        self.assertTrue(any("set -o pipefail; bash -lic 'alias ls'" in cmd for cmd in commands))
        self.assertIn('command -v "$EDITOR"', commands)
        self.assertIn("doas quarry verify", commands)
        # All checks, including an apparently good Quarry summary paired with a
        # failed exit status, must reject the failed command immediately.
        for failed_command in commands:
            with self.subTest(command=failed_command):
                subprocess.run(["bash", "-n", "-c", failed_command], check=True)
                with self.assertRaisesRegex(Failure, "guest command failed"):
                    boot["check_defaults"](vm)

    def test_network_package(self):
        ctx = SimpleNamespace(package="bc", port=1234)
        vm = Mock()
        vm.name = "guest"
        vm.run.side_effect = ["base\ntree", "", "BAD SIGNATURE", "does not match",
                              "base\nbc\ntree", "", "", "base\ntree"]
        boot["check_package"](ctx, vm)
        self.assertIn("install bc", vm.run.call_args_list[1].args[0])
        self.assertIn("/badindex", vm.run.call_args_list[2].args[0])
        self.assertIn("/badpackage", vm.run.call_args_list[3].args[0])
        self.assertIn("remove bc", vm.run.call_args_list[6].args[0])
        vm.run.reset_mock()
        vm.run.side_effect = ["base\nbc\ntree"]
        with self.assertRaisesRegex(Failure, "already installed"):
            boot["check_package"](ctx, vm)
        vm.run.assert_called_once()

    def test_first_start_does_not_type_on_a_stale_page(self):
        # Build #21 saw a pre-wizard frame, then had a page of lag all the
        # way to Time zone. Space in "Grace Hopper" activated Next.
        w, h = 640, 400
        def frame(page, sliding=False):
            # The form moves even though the footer already names its destination.
            px = bytearray([12 if sliding else 0]) * (w * h * 3)
            for i, x in enumerate(range(598, 683, 14), 1):
                offset = (342 * w + x // 2) * 3
                if page:
                    px[offset:offset + 3] = b"\xd9\x69\x1f" if i <= page else b"\x39\x3c\x42"
            return w, h, px

        frames = {n: frame(n) for n in range(1, 6)}
        vm = Mock(name="guest")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        vm.dir = Path(tmp.name)
        requested, visible, settled, stable_reads = 1, 0, False, 0
        vm.proc.poll.return_value = None
        def screen(_name):
            nonlocal visible, settled, stable_reads
            if visible != requested:
                old, visible, settled, stable_reads = visible, requested, False, 0
                return frames[old] if old else frame(0)
            if not settled:
                settled = True
                return frame(visible, sliding=True)
            stable_reads += 1
            return frames[visible]
        vm._screen.side_effect = screen

        def next_page(x, y, *args, **kwargs):
            nonlocal requested
            self.assertEqual((x, y), (973, 684))
            self.assertEqual(visible, requested, "click before setup was ready")
            self.assertGreaterEqual(stable_reads, 2, "form still sliding")
            path = next(vm.dir.glob(f"{visible}-*.ppm"))
            self.assertEqual(path.read_bytes().split(b"\n", 3)[-1], frames[visible][2],
                             "unstable wizard frame accepted")
            requested += 1

        class ReachedAccount(Exception):
            pass
        def enter_name(value):
            self.assertGreaterEqual(stable_reads, 2)
            self.assertEqual((value, visible), ("Grace Hopper", 5))
            raise ReachedAccount
        vm.type.side_effect = enter_name
        ctx = Mock()
        ctx.vm.return_value = nullcontext(vm)
        with patch.dict(boot["first_start"].__globals__, {
            "install": Mock(), "wait_desktop": Mock(),
            "clicker": lambda _: next_page, "time": Mock(monotonic=Mock(side_effect=range(1000))),
        }), self.assertRaises(ReachedAccount):
            boot["first_start"](ctx, HERE)
        self.assertEqual(sorted(p.name for p in vm.dir.iterdir()),
                         ["1-language.ppm", "2-keyboard.ppm", "3-network.ppm", "4-time-zone.ppm", "5-account.ppm"])
        vm.screenshot.assert_not_called()  # the saved frame was the validated one

    def test_first_start_waits_for_both_desktop_styles(self):
        # A slow guest can draw the sixth dot while the Account form stays
        # still for several probes. The Look buttons have not appeared yet.
        w, h = 640, 400

        def frame(left, right):
            px = bytearray([20]) * (w * h * 3)
            for i, x in enumerate(range(598, 683, 14), 1):
                pos = (342 * w + x // 2) * 3
                px[pos:pos + 3] = b"\xd9\x69\x1f" if i <= 6 else b"\x39\x3c\x42"
            # Two adjacent 170-pixel buttons at half resolution.
            buttons = bytes([left]) * (85 * 3) + bytes([right]) * (85 * 3)
            for y in range(250, 266):
                pos = (y * w + 235) * 3
                px[pos:pos + len(buttons)] = buttons
            return w, h, px

        empty, partial, flat, ready = frame(20, 20), frame(82, 20), frame(51, 51), frame(82, 51)
        probes = [empty, empty, partial, partial, flat, flat, ready, empty, ready, ready]
        vm = Mock()
        vm.proc.poll.return_value = None
        vm._screen.side_effect = probes
        clock = Mock(monotonic=Mock(side_effect=range(100)))
        with tempfile.TemporaryDirectory() as work, patch.dict(
                boot["first_start_page"].__globals__, {"time": clock, "SLOW": 1}):
            vm.dir = Path(work)
            path = boot["first_start_page"](vm, 6, "6-look", 20)
            self.assertEqual(vm._screen.call_count, len(probes))
            self.assertEqual(path.read_bytes().split(b"\n", 3)[-1], ready[2])

    def test_first_start_wrong_page_times_out_without_clicking(self):
        vm = Mock()
        vm.proc.poll.return_value = None
        # A broad accent band across the footer is not a row of progress dots.
        vm._screen.return_value = (1, 1, b"\xd9\x69\x1f")
        clock = Mock(monotonic=Mock(side_effect=[0, 0.5, 1.5, 3]))
        with patch.dict(boot["first_start_page"].__globals__, {"SLOW": 1, "time": clock}), \
             self.assertRaisesRegex(Failure, "5-account"):
            boot["first_start_page"](vm, 5, "5-account", 3)
        self.assertEqual(vm._screen.call_count, 2)
        vm.screenshot.assert_called_once_with("5-account-timeout")
        vm.click.assert_not_called()
        vm.type.assert_not_called()

    def test_first_start_desktop(self):
        output = ("grace-pc\nuid=1000(grace) gid=1000(grace) groups=1000(grace),10(wheel)\n"
                  "'dock'\n/usr/share/zoneinfo/America/New_York\norca-running\nscreen-reader=true\n"
                  "setup-complete\n")
        vm = Mock()
        vm.name = "first-start"
        vm._read.return_value = None
        vm.expect.side_effect = lambda pattern, timeout: VM.expect(vm, pattern, timeout)

        def check_session(text):
            vm.buf = text
            with patch("time.sleep"):
                boot["check_first_start_desktop"](vm)

        check_session(output)
        command = vm.type.call_args_list[0].args[0]
        self.assertIn("pgrep -u $(id -u) -f '/usr/bin/[o]rca([[:space:]]|$)'", command)
        self.assertIn("2>&1 | doas tee /dev/ttyS0 >/dev/null", command)
        subprocess.run(["bash", "-n", "-c", command], check=True)
        for before, after in (("'dock'", "'taskbar'"), ("uid=1000(grace)", "uid=1001(tess)"),
                              (",10(wheel)", ""), ("New_York", "Istanbul"), ("setup-complete", ""),
                              ("orca-running", ""), ("orca-running", "not-orca-running"),
                              ("screen-reader=true", "screen-reader=false"), ("screen-reader=true", "")):
            with self.subTest(before=before), self.assertRaises(Failure):
                check_session(output.replace(before, after))

    def test_connect_waits_without_kvm_and_reports_qemu_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            vm = VM.__new__(VM)
            vm.name = "slow"
            vm.dir = Path(tmp)
            (vm.dir / "qemu.err").write_text("qemu: display could not start\n")
            vm.proc = SimpleNamespace(poll=lambda: None)
            elapsed = 0.0

            class RefusingSocket:
                def connect(self, path):
                    raise OSError("not ready")

                def close(self):
                    pass

            def sleep(seconds):
                nonlocal elapsed
                elapsed += seconds

            with patch.object(vm_module, "SLOW", 6), \
                    patch.object(vm_module.socket, "socket", return_value=RefusingSocket()), \
                    patch.object(vm_module.time, "sleep", side_effect=sleep), \
                    patch.object(vm_module.time, "time", side_effect=lambda: elapsed):
                with self.assertRaisesRegex(Failure, "no connection to qemu") as caught:
                    vm._connect(Path(tmp) / "monitor.sock")
            self.assertGreaterEqual(elapsed, 60)
            self.assertIn("display could not start", str(caught.exception))

    def exited_vm(self, ending):
        # A real child exit, stderr file and serial stream, without a guest image.
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        vm = VM.__new__(VM)
        vm.name, vm.dir, vm.buf = "fixture", Path(tmp.name), ""
        vm.ser, peer = socket.socketpair()
        self.addCleanup(vm.ser.close)
        vm.serial_log = (vm.dir / "serial.log").open("ab")
        self.addCleanup(vm.serial_log.close)
        with peer, (vm.dir / "qemu.err").open("wb") as err:
            vm.proc = subprocess.Popen(["sh", "-c", "echo 'last serial line'; echo 'fixture diagnostic' >&2; " + ending],
                                       stdout=peer, stderr=err)
            vm.proc.wait(timeout=5)
        return vm

    def test_poweroff_checks_qemu_exit_and_drains_serial(self):
        for action in ("power_off", "power_off_seen"):
            for ending, reason in (("exit 0", ""), ("exit 17", "status 17"), ("kill -TERM $$", "signal 15")):
                with self.subTest(action=action, ending=ending):
                    vm = self.exited_vm(ending)
                    vm.send, vm.type = Mock(), Mock()
                    vm.screenshot = Mock(side_effect=Failure("monitor closed"))
                    report = Mock()
                    with patch.dict(boot[action].__globals__, {"time": Mock(), "say": report}):
                        if reason:
                            with self.assertRaisesRegex(Failure, f"fixture: qemu.*{reason}.*fixture diagnostic"):
                                boot[action](vm)
                            report.assert_not_called()
                        else:
                            boot[action](vm)
                            if action == "power_off":
                                report.assert_called_once_with("fixture: turned off cleanly")
                    self.assertEqual((vm.dir / "serial.log").read_text(), "last serial line\n")

    def test_shutdown_timeout_does_not_turn_forced_cleanup_into_a_failure(self):
        vm = VM.__new__(VM)
        vm.name, vm.buf, vm._read, vm.screenshot = "running", "last line", Mock(return_value=False), Mock()
        vm.proc = subprocess.Popen(["sleep", "60"])
        try:
            with patch("vm.time.time", side_effect=[0, 0, 1000]):
                with self.assertRaisesRegex(Failure, "did not turn off"):
                    vm.wait_off(1)
            vm.screenshot.assert_called_once_with("not-off")
        finally:
            vm._stop()
        self.assertIsNotNone(vm.proc.poll())

    def test_installer_restarts_reject_a_failed_emulator(self):
        ctx = SimpleNamespace(iso="fixture.iso", disk=lambda *_: "fixture.qcow2")
        for action in ("install_interactive", "install_graphical"):
            with self.subTest(action=action):
                vm = self.exited_vm("exit 17")
                for method in ("key", "type", "wait_picture", "screenshot", "close"):
                    setattr(vm, method, Mock())
                start = Mock(side_effect=[vm, AssertionError("continued to the disk-only boot")])
                clock = SimpleNamespace(time=lambda: 0, sleep=lambda _: None)
                ctx.vm = start
                with patch.dict(boot[action].__globals__, {"time": clock, "wait_desktop": Mock(),
                                                          "clicker": Mock(return_value=Mock())}):
                    with self.assertRaisesRegex(Failure, "fixture: qemu.*status 17.*fixture diagnostic"):
                        boot[action](ctx, vm.dir)
                start.assert_called_once()

    def test_failed_qemu_startup_releases_resources(self):
        with tempfile.TemporaryDirectory() as tmp, patch("subprocess.Popen") as popen:
            proc = popen.return_value
            proc.poll.return_value = None
            with patch.object(VM, "_connect", side_effect=Failure("no monitor")) as connect:
                with self.assertRaisesRegex(Failure, "no monitor"):
                    VM(tmp, "failed", disks=["disk, 1.qcow2"])
            self.assertTrue(any("file=disk,, 1.qcow2," in arg for arg in popen.call_args.args[0]))
            self.assertFalse(connect.call_args.args[0].parent.exists())
            self.assertTrue(popen.call_args.kwargs["stderr"].closed)
            proc.terminate.assert_called_once()
            proc.wait.assert_called_once()

    def test_launcher(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            qemu = d / "qemu-system-x86_64"
            qemu.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            qemu.chmod(0o755)
            create = d / "qemu-img"
            create.write_text('#!/bin/sh\ntest "$1 $2 $3 $4 $6" = "create -f qcow2 -- 12G" && touch -- "$5"\n')
            create.chmod(0o755)
            env = dict(os.environ, ANDESITE_BUILD=".", ANDESITE_NO_KVM="1", PATH=tmp + os.pathsep + os.environ["PATH"])

            def launch(*args):
                return subprocess.run([LAUNCHER, "-s", *args], cwd=d, env=env, capture_output=True, text=True, timeout=10)

            self.assertEqual(launch("-h").returncode, 0)
            self.assertIn("no image", launch().stderr)
            self.assertIn("no image", launch("-d", "new.qcow2").stderr)
            self.assertFalse((d / "new.qcow2").exists())
            self.assertIn("cannot find", launch(d / "missing.iso").stderr)
            disk = d / "installed disk.qcow2"
            disk.touch()
            result = launch("-d", disk)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(f"file={disk},if=virtio", result.stdout)
            self.assertIn("hostfwd=tcp:127.0.0.1:2222-:22", result.stdout)
            self.assertNotIn("-cdrom", result.stdout)
            (d / "images").mkdir()
            old = d / "images/old.iso"
            new = d / "images/new image.iso"
            old.touch()
            new.touch()
            os.utime(old, (1, 1))
            result = launch("--", "-name", "my guest")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("./images/new image.iso", result.stdout.splitlines())
            self.assertEqual(result.stdout.splitlines()[-2:], ["-name", "my guest"])
            self.assertNotIn("-enable-kvm", result.stdout)
            self.assertIn(str(old), launch(old).stdout.splitlines())
            disk = "new disk,1.qcow2"
            self.assertEqual(launch("-D", "-d", disk).returncode, 2)
            self.assertEqual(launch("-d", "images").returncode, 2)
            self.assertEqual(launch("-d", new).returncode, 2)
            (d / "broken").symlink_to(disk)
            self.assertEqual(launch("-d", "broken").returncode, 2)
            self.assertFalse((d / disk).exists())
            result = launch("-d", disk, "images/old.iso", "--", "-snapshot")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue((d / disk).is_file())
            self.assertIn("file=new disk,,1.qcow2,if=virtio", result.stdout)
            self.assertIn("once=d", result.stdout)
            self.assertIn("images/old.iso", result.stdout.splitlines())
            self.assertEqual(result.stdout.splitlines()[-1], "-snapshot")
            self.assertEqual(launch("-D", "-d", disk, old).returncode, 2)
            result = launch("-D", "-d", disk, "--", "-snapshot")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertNotIn("-cdrom", result.stdout)
            self.assertIn("-drive", result.stdout)
            self.assertEqual(result.stdout.splitlines()[-1], "-snapshot")

    @unittest.skipUnless(shutil.which("qemu-system-x86_64"), "needs QEMU and OVMF")
    def test_control_sockets_in_long_checkout(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp) / ("nested, " * 18)
            work.mkdir()
            image = work / "live, test.iso"
            image.write_bytes(bytes(1024 * 1024))
            for uefi in (False, True):
                with self.subTest(uefi=uefi):
                    with VM(work, "uefi" if uefi else "bios", iso=None if uefi else image,
                            usb=image if uefi else None, uefi=uefi, memory=256, extra=["-S"]) as vm:
                        path = Path(vm.qmp.getpeername())
                        self.assertTrue(path.is_socket())
                        self.assertFalse(vm.command("query-status")["running"])
                        self.assertIn(str(image), [b["inserted"]["file"] for b in vm.command("query-block") if "inserted" in b])
                    self.assertFalse(path.exists())
                    self.assertIsNotNone(vm.proc.poll())
                    self.assertTrue(vm.qmp_file.closed)


if __name__ == "__main__":
    unittest.main()
