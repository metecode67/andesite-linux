"""End-to-end checks for image/build planning and failure cleanup."""
import importlib.machinery
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import tempfile
import types
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
PROFILES = TOP / "src/installer/profiles"


class ImagePlanTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name) / "build"
        (self.build / "repo").mkdir(parents=True)
        self.db = self.build / "repo/andesite.db"
        names = {"andesite-installer", "andesite-live"}
        for p in ("minimal", "standard", "desktop"):
            for line in (PROFILES / p).read_text().splitlines():
                names.update(line.partition("#")[0].split())
        self.deps = {name: [] for name in names}

    def plan(self, *args):
        entries = [f"name = {name}\nversion = 1-1\n" + "".join(f"depend = {d}\n" for d in deps)
                   for name, deps in sorted(self.deps.items())]
        self.db.write_text("\n".join(entries))
        return subprocess.run([TOP / "image/build", "--plan", *args], capture_output=True, text=True,
                              env=dict(os.environ, ANDESITE_BUILD=str(self.build)))

    def fields(self, *args):
        run = self.plan(*args)
        self.assertEqual(run.returncode, 0, run.stderr)
        return {k: v.split() for k, v in (line.split(": ", 1) for line in run.stdout.splitlines())}

    def test_complete_desktop_and_separate_live_and_offline_packages(self):
        self.deps.update({"addon": ["helper"], "helper": [], "linux-firmware-amd": [], "linux-firmware-nvidia": []})
        plan = self.fields("--add", "addon")
        self.assertEqual(plan["profile"], ["desktop"])
        self.assertIn("andesite-live", plan["live targets"])
        self.assertNotIn("andesite-live", plan["offline packages"])
        self.assertIn("linux-firmware-amd", plan["live targets"])
        self.assertNotIn("linux-firmware-nvidia", plan["live targets"])
        self.assertIn("linux-firmware-nvidia", plan["offline packages"])
        self.assertIn("addon", plan["live targets"])
        self.assertIn("helper", plan["offline packages"])
        self.assertCountEqual(list(self.build.rglob("*")), [self.db.parent, self.db])

    def test_missing_desktop_live_dependency(self):
        self.deps["andesite-live"] = ["absent"]
        self.assertEqual(self.fields()["profile"], ["standard"])
        run = self.plan("--profile", "desktop")
        self.assertEqual(run.returncode, 1)
        self.assertIn("absent (for andesite-live)", run.stderr)
        self.assertIn("desktop", run.stderr)

    def test_offline_only_dependency_matters(self):
        self.deps["linux-firmware-nvidia"] = ["absent"]
        self.assertEqual(self.fields()["profile"], ["minimal"])
        run = self.plan("--profile", "standard")
        self.assertEqual(run.returncode, 1)
        self.assertIn("absent (for linux-firmware-nvidia)", run.stderr)

    def test_missing_requested_addition_or_installer_rejects_all_profiles(self):
        for missing in ("extra", "andesite-installer"):
            with self.subTest(missing=missing):
                self.deps.pop(missing, None)
                run = self.plan("--add", "extra") if missing == "extra" else self.plan()
                self.assertEqual(run.returncode, 1)
                self.assertIn(f"{missing} (for the image)", run.stderr)
                self.assertFalse(run.stdout)


class ImageBuildTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        loader = importlib.machinery.SourceFileLoader("andesite_image_build", str(TOP / "image/build"))
        spec = importlib.util.spec_from_loader(loader.name, loader)
        cls.mod = importlib.util.module_from_spec(spec)
        loader.exec_module(cls.mod)

    def image(self, tmp, keep=False):
        img = object.__new__(self.mod.Image)
        img.root, img.iso = tmp / "work/image/root", tmp / "work/image/iso"
        img.a = types.SimpleNamespace(keep=keep, level="19", output=None)
        img.version, img.profile, img.desktop = "1", "minimal", False
        img.conf = {"DISTRO_ARCH": "x86_64", "DISTRO_NAME": "Andesite"}
        img.label, img.epoch, img.env = "ANDESITE_1", 0, {"SOURCE_DATE_EPOCH": "0"}
        return img

    def test_failed_build_removes_work_tree(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            work = tmp / "work/image"
            def made():
                img.root.mkdir(parents=True)
                (img.root / "installed").write_text("root")
            def fail():
                img.iso.mkdir(parents=True)
                (img.iso / "partial").write_text("iso")
                raise self.mod.Error("failed halfway")
            img.make_root, img.make_live = made, fail
            with mock.patch.object(self.mod, "WORK", work), mock.patch.object(self.mod, "unmount") as unmount:
                with self.assertRaises(self.mod.Error):
                    img.build()
                self.assertFalse(work.exists())
                self.assertGreaterEqual(unmount.call_count, 2)

    def test_keep_keeps_work_tree_after_failure(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp, keep=True)
            work = tmp / "work/image"
            def made():
                img.root.mkdir(parents=True)
                (img.root / "installed").write_text("root")
            def fail():
                raise self.mod.Error("failed halfway")
            img.make_root, img.make_live = made, fail
            with mock.patch.object(self.mod, "WORK", work), mock.patch.object(self.mod, "unmount"):
                with self.assertRaises(self.mod.Error):
                    img.build()
                self.assertEqual((img.root / "installed").read_text(), "root")

    def test_pack_drops_root_before_xorriso_and_removes_partial_iso(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            img.a.output = str(tmp / "out/andesite.iso")
            (img.iso / "andesite").mkdir(parents=True)
            img.root.mkdir(parents=True)
            (img.root / "installed").write_text("root")
            def fake_sh(*cmd, **kw):
                name = Path(str(cmd[0])).name
                if name == "mksquashfs":
                    Path(cmd[2]).write_bytes(b"squashfs")
                elif name == "xorriso":
                    assert not img.root.exists(), "root tree still holds disk space"
                    Path(cmd[cmd.index("-o") + 1]).write_bytes(b"partial")
                    raise self.mod.Error("xorriso failed")
                return None
            with mock.patch.object(self.mod, "sh", fake_sh), mock.patch.object(self.mod, "say"):
                with self.assertRaises(self.mod.Error):
                    img.pack()
            self.assertFalse(img.root.exists())
            self.assertFalse(img.a.output and Path(img.a.output).exists())
            self.assertFalse((tmp / "out/.andesite.iso.new").exists())

    def test_make_repo_copies_packages_in_batches(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            names = [f"p{i}" for i in range(450)]
            img.repo_packages = names
            img.index = types.SimpleNamespace(pkgs={n: {"file": [f"{n}.qpk"]} for n in names})
            calls = []
            def fake_sh(*cmd, **kw):
                calls.append([str(c) for c in cmd])
                return None
            ctx = mock.MagicMock()
            ctx.__enter__.return_value = None
            with mock.patch.object(self.mod, "REPO", tmp / "repo"), mock.patch.object(self.mod, "sh", fake_sh), \
                    mock.patch.object(self.mod.andesite, "lock", return_value=ctx), \
                    mock.patch.object(self.mod.andesite, "update_index", return_value=(450, True)), \
                    mock.patch.object(self.mod, "say"):
                img.make_repo()
            cp_calls = [c for c in calls if Path(c[0]).name == "cp"]
            self.assertEqual(len(cp_calls), 3)
            copied = [a for c in cp_calls for a in c if a.endswith(".qpk")]
            self.assertEqual(len(copied), 450)
            self.assertTrue(all(Path(c[0]).name == "cp" and c[1] == "--reflink=auto" and c[2] == "-t" for c in cp_calls))

    def test_unmount_handles_escaped_paths_and_order(self):
        mounts = ("a /run/x/one proc rw 0 0\n"
                  "b /run/x/with\\040space proc rw 0 0\n"
                  "c /run/x/one/sub proc rw 0 0\n"
                  "d /run/x proc rw 0 0\n"
                  "e /run/x-other proc rw 0 0\n")
        with mock.patch("builtins.open", side_effect=[io.StringIO(mounts), io.StringIO("")]), \
                mock.patch.object(self.mod, "local_tree", return_value=Path("/run/x")), \
                mock.patch.object(self.mod.subprocess, "run", return_value=types.SimpleNamespace(returncode=0)) as run:
            self.mod.unmount("/run/x")
        self.assertEqual([c.args[0] for c in run.call_args_list], [
            ["umount", "--", "/run/x/with space"],
            ["umount", "--", "/run/x/one/sub"],
            ["umount", "--", "/run/x/one"],
            ["umount", "--", "/run/x"],
        ])

    def test_failed_unmount_preserves_work_and_does_not_delete(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            work = img.root.parent
            img.root.mkdir(parents=True)
            marker = img.root / "keep"
            marker.touch()
            with mock.patch.object(self.mod, "WORK", work), \
                    mock.patch.object(self.mod, "mounts_under", return_value=[str(img.root)]) as lookup, \
                    mock.patch.object(self.mod.subprocess, "run", return_value=types.SimpleNamespace(returncode=1)), \
                    mock.patch.object(self.mod.shutil, "rmtree") as delete:
                with self.assertRaisesRegex(self.mod.Error, "cannot unmount"):
                    img.clean_work()
                delete.assert_not_called()
                self.assertEqual(lookup.call_args_list, [mock.call(work), mock.call(img.root)])
            self.assertTrue(marker.exists())

    def test_still_mounted_after_unmount_preserves_tree(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            work = img.root.parent
            img.root.mkdir(parents=True)
            marker = img.root / "keep"
            marker.touch()
            # Even a successful exit from umount cannot substitute for
            # verifying that no mount remains (such as a stacked mount).
            with mock.patch.object(self.mod, "WORK", work), \
                    mock.patch.object(self.mod, "mounts_under", return_value=[str(img.root)]), \
                    mock.patch.object(self.mod.subprocess, "run", return_value=types.SimpleNamespace(returncode=0)), \
                    mock.patch.object(self.mod.shutil, "rmtree") as delete:
                with self.assertRaisesRegex(self.mod.Error, "still mounted"):
                    img.clean_work()
                delete.assert_not_called()
            self.assertTrue(marker.exists())

    def test_mount_elsewhere_in_work_is_not_unmounted_or_deleted(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            work = img.root.parent
            img.root.mkdir(parents=True)
            marker = work / "keep"
            marker.touch()
            for mounted in (work, img.iso):
                with self.subTest(mounted=mounted), \
                        mock.patch.object(self.mod, "WORK", work), \
                        mock.patch.object(self.mod, "mounts_under",
                                          return_value=[str(img.root / "dev"), str(mounted)]) as lookup, \
                        mock.patch.object(self.mod.subprocess, "run") as run, \
                        mock.patch.object(self.mod.shutil, "rmtree") as delete:
                    with self.assertRaisesRegex(self.mod.Error, "unexpected mount"):
                        img.clean_work()
                    lookup.assert_called_once_with(work)
                    run.assert_not_called()
                    delete.assert_not_called()
                self.assertTrue(marker.exists())

    def test_mount_appearing_after_work_preflight_preserves_tree(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            work = img.root.parent
            img.root.mkdir(parents=True)
            (work / "keep").touch()
            with mock.patch.object(self.mod, "WORK", work), \
                    mock.patch.object(self.mod, "mounts_under",
                                      side_effect=[[], [], [], [str(img.iso)]]), \
                    mock.patch.object(self.mod.subprocess, "run") as run, \
                    mock.patch.object(self.mod.shutil, "rmtree") as delete:
                with self.assertRaisesRegex(self.mod.Error, "still mounted"):
                    img.clean_work()
                run.assert_not_called()
                delete.assert_not_called()
            self.assertTrue((work / "keep").exists())

    def test_unreadable_mount_table_never_allows_recursive_removal(self):
        with tempfile.TemporaryDirectory() as t:
            root = Path(t)
            (root / "keep").touch()
            with mock.patch("builtins.open", side_effect=OSError("cannot read")), \
                    mock.patch.object(self.mod.shutil, "rmtree") as delete:
                with self.assertRaisesRegex(self.mod.Error, "cannot inspect mount table"):
                    self.mod.remove_tree(root)
                delete.assert_not_called()
            self.assertTrue((root / "keep").exists())

    def test_pack_does_not_touch_a_mounted_root(self):
        with tempfile.TemporaryDirectory() as t:
            img = self.image(Path(t))
            img.root.mkdir(parents=True)
            with mock.patch.object(self.mod, "mounts_under", return_value=[str(img.root / "dev")]), \
                    mock.patch.object(self.mod, "sh") as sh, \
                    mock.patch.object(self.mod.shutil, "rmtree") as delete:
                with self.assertRaisesRegex(self.mod.Error, "still mounted"):
                    img.pack()
                sh.assert_not_called()
                delete.assert_not_called()
            self.assertTrue(img.root.exists())

    def test_cleanup_failure_does_not_hide_the_original_build_failure(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp)
            work = img.root.parent
            def made():
                img.root.mkdir(parents=True)
                (img.root / "keep").touch()
            def fail():
                raise self.mod.Error("build failed")
            img.make_root, img.make_live = made, fail
            with mock.patch.object(self.mod, "WORK", work), \
                    mock.patch.object(self.mod, "mounts_under",
                                      side_effect=[[], [], [], [], [str(img.root / "dev")], [str(img.root / "dev")]]), \
                    mock.patch.object(self.mod.subprocess, "run", return_value=types.SimpleNamespace(returncode=1)), \
                    mock.patch.object(self.mod.andesite, "warn") as warn:
                with self.assertRaisesRegex(self.mod.Error, "^build failed$"):
                    img.build()
                warn.assert_called_once()
                self.assertIn("keeping", warn.call_args.args[0])
            self.assertTrue((img.root / "keep").exists())

    def test_keep_preserves_work_after_success(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            img = self.image(tmp, keep=True)
            work = img.root.parent
            def made():
                img.root.mkdir(parents=True)
                (img.root / "keep").touch()
            img.make_root = made
            img.make_live = img.make_boot = img.make_repo = img.pack = lambda: None
            with mock.patch.object(self.mod, "WORK", work), \
                    mock.patch.object(self.mod, "mounts_under", return_value=[]):
                img.build()
            self.assertTrue((img.root / "keep").exists())

    def test_pack_rechecks_for_mounts_before_freeing_root(self):
        with tempfile.TemporaryDirectory() as t:
            img = self.image(Path(t))
            img.root.mkdir(parents=True)
            (img.root / "keep").touch()
            with mock.patch.object(self.mod, "mounts_under",
                                   side_effect=[[], [str(img.root / "dev")]]), \
                    mock.patch.object(self.mod, "sh") as sh, \
                    mock.patch.object(self.mod.shutil, "rmtree") as delete:
                with self.assertRaisesRegex(self.mod.Error, "still mounted"):
                    img.pack()
                self.assertEqual(sh.call_count, 1)  # only compression; no xorriso
                self.assertEqual(sh.call_args.args[0], "mksquashfs")
                delete.assert_not_called()
            self.assertTrue((img.root / "keep").exists())

    def test_recursive_cleanup_rejects_symlink_ancestors(self):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            target = tmp / "outside"
            (target / "sub").mkdir(parents=True)
            marker = target / "sub/keep"
            marker.touch()
            link = tmp / "linked"
            link.symlink_to(target, target_is_directory=True)
            with mock.patch.object(self.mod.shutil, "rmtree") as delete:
                with self.assertRaisesRegex(self.mod.Error, "symlink path"):
                    self.mod.remove_tree(link / "sub")
                delete.assert_not_called()
            self.assertTrue(marker.exists())

    def test_path_resolve_errors_are_project_errors(self):
        with tempfile.TemporaryDirectory() as t:
            for problem in (RuntimeError("symlink loop"), OSError("cannot resolve")):
                with self.subTest(problem=problem), \
                        mock.patch.object(self.mod.Path, "resolve", side_effect=problem):
                    with self.assertRaisesRegex(self.mod.Error, "cannot resolve image work path"):
                        self.mod.local_tree(Path(t))

    def test_symlink_loop_remains_after_failed_build_without_masking_error(self):
        with tempfile.TemporaryDirectory() as t:
            img = self.image(Path(t))
            work = img.root.parent
            def made():
                # Do not follow or remove the loop. The original build error
                # should remain the reported failure.
                img.root.symlink_to(img.root, target_is_directory=True)
                (work / "keep").touch()
            def fail():
                raise self.mod.Error("build failed")
            img.make_root, img.make_live = made, fail
            with mock.patch.object(self.mod, "WORK", work), \
                    mock.patch.object(self.mod, "mounts_under", return_value=[]), \
                    mock.patch.object(self.mod.subprocess, "run") as run, \
                    mock.patch.object(self.mod.andesite, "warn") as warn:
                with self.assertRaisesRegex(self.mod.Error, "^build failed$"):
                    img.build()
                run.assert_not_called()
                warn.assert_called_once()
                self.assertIn("symlink path", warn.call_args.args[0])
            self.assertTrue((work / "keep").exists())
            self.assertTrue(img.root.is_symlink())


if __name__ == "__main__":
    unittest.main()
