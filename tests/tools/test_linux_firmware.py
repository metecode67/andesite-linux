"""Exercise the actual linux-firmware packaging recipe on a tiny WHENCE fixture."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
RECIPE = TOP / "packages/linux-firmware/recipe.sh"


class Firmware(unittest.TestCase):
    def test_compressor_failure_before_last_file_is_not_lost(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg, binpath = (root / p for p in ("src", "pkg", "bin"))
            src.mkdir()
            binpath.mkdir()
            # Sorted into one xargs batch, with a valid input after the error.
            (src / "WHENCE").write_text("File: first.bin\nFile: second.bin\n")
            for name in ("first.bin", "second.bin"):
                (src / name).write_bytes(b"firmware fixture")
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            zstd = binpath / "zstd"
            zstd.write_text(
                '#!/bin/sh\nfor arg do\n'
                '    if [ "$arg" = first.bin ]; then\n'
                '        echo "injected first.bin failure" >&2; exit 7\n'
                '    fi\ndone\nexec "$REAL_ZSTD" "$@"\n')
            zstd.chmod(0o755)
            real_zstd = shutil.which("zstd")
            self.assertIsNotNone(real_zstd, "test requires zstd")
            env = dict(os.environ, SRC=str(src), PKG=str(pkg), JOBS="1",
                       REAL_ZSTD=real_zstd,
                       PATH=str(binpath) + os.pathsep + os.environ["PATH"])
            result = subprocess.run(
                ["bash", "-ec", '. "$1"; package', "firmware", str(RECIPE)],
                env=env, cwd=src, capture_output=True, text=True, timeout=15)
            self.assertIn("injected first.bin failure", result.stderr)
            self.assertNotEqual(result.returncode, 0, "packaging reported success after zstd failed")

    def test_link_whitespace(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg, subpkg = (root / p for p in ("src", "pkg", "nvidia"))
            source = src / "nvidia/gm200/acr/bl.bin"
            source.parent.mkdir(parents=True)
            source.write_bytes(b"firmware fixture")
            # This double-space separator occurs verbatim in WHENCE 20261224.
            # Also preserve ordinary and escaped-space link names, as used by
            # other WHENCE entries.
            (src / "WHENCE").write_text(
                "File: nvidia/gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/bl.bin  -> ../../gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/control.bin -> ../../gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/escaped\\ name.bin -> ../../gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/tab.bin\t->\t../../gm200/acr/bl.bin\n"
            )
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            env = dict(os.environ, SRC=str(src), PKG=str(pkg),
                       SUBPKG=str(subpkg), JOBS="2")
            subprocess.run(
                ["bash", "-ec", '. "$1"; package; package_linux_firmware_nvidia',
                 "firmware", str(RECIPE)], env=env, cwd=src, check=True, timeout=15)
            firmware = subpkg / "usr/lib/firmware/nvidia"
            actual = firmware / "gm206/acr"
            self.assertEqual(
                {p.name for p in actual.iterdir()},
                {"bl.bin.zst", "control.bin.zst", "escaped name.bin.zst", "tab.bin.zst"})
            for link in actual.iterdir():
                with self.subTest(link=link.name):
                    self.assertTrue(link.is_symlink())
                    self.assertEqual(link.resolve(strict=True), firmware / "gm200/acr/bl.bin.zst")
                    self.assertEqual(
                        subprocess.check_output(["zstd", "-qdc", str(link.resolve(strict=True))]),
                        source.read_bytes())

    def test_nvidia_directory_aliases_are_not_compressed_names(self):
        # WHENCE has aliases for a whole chipset or only its gsp/ directory.
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg, subpkg = (root / p for p in ("src", "pkg", "nvidia"))
            paths = {
                "nvidia/ga104/gsp": ("../ga102/gsp", "booter_load-535.113.01.bin"),
                "nvidia/ad103": ("ad102", "gsp/booter_load-535.113.01.bin"),
            }
            lines = []
            for link, (target, child) in paths.items():
                payload = ((src / link).parent / target / child).resolve()
                payload.parent.mkdir(parents=True, exist_ok=True)
                payload.write_bytes(link.encode())
                lines.extend([f"File: {payload.relative_to(src)}", f"Link: {link} -> {target}"])
            (src / "WHENCE").write_text("\n".join(lines) + "\n")
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            env = dict(os.environ, SRC=str(src), PKG=str(pkg), SUBPKG=str(subpkg), JOBS="2")
            subprocess.run(["bash", "-ec", '. "$1"; package; package_linux_firmware_nvidia',
                            "firmware", str(RECIPE)], env=env, cwd=src, check=True, timeout=15)
            for link, (target, child) in paths.items():
                with self.subTest(link=link):
                    alias = subpkg / "usr/lib/firmware" / link
                    self.assertTrue(alias.is_symlink())
                    self.assertEqual(os.readlink(alias), target)
                    self.assertFalse(os.path.lexists(str(alias) + ".zst"))
                    self.assertEqual(subprocess.check_output(["zstd", "-qdc", alias / (child + ".zst")]),
                                     link.encode())

    def test_oem_sensor_hub_aliases_survive_split(self):
        # WHENCE 20261224: the kernel requests intel/ish/... names, but the
        # actual ThinkPad and Dell payloads live in separate vendor trees.
        targets = {
            "intel/ish/ish_lnlm_53c4ffad_a672a235.bin":
                "LENOVO/ish/ish_lnlm_lenovo_X9-14_2025_5.8.36.09092.bin",
            "intel/ish/ish_lnlm_39ceeaf8.bin":
                "dell/ish/ish_lnlm_39ceeaf8_58.7727.0.bin",
        }
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg, subpkg = (root / p for p in ("src", "pkg", "intel"))
            lines = []
            for path in (*targets.values(), "i915/fixture.bin", "dell/other.bin"):
                payload = src / path
                payload.parent.mkdir(parents=True, exist_ok=True)
                payload.write_bytes(path.encode())
                lines.append(f"File: {path}")
            for link, target in targets.items():
                lines.append(f"Link: {link} -> ../../{target}")
            (src / "WHENCE").write_text("\n".join(lines) + "\n")
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            env = dict(os.environ, SRC=str(src), PKG=str(pkg),
                       SUBPKG=str(subpkg), JOBS="2")
            subprocess.run(
                ["bash", "-ec", '. "$1"; package; package_linux_firmware_intel',
                 "firmware", str(RECIPE)], env=env, cwd=src, check=True, timeout=15)
            fw = pkg / "usr/lib/firmware"
            for link, target in targets.items():
                with self.subTest(link=link):
                    alias = fw / (link + ".zst")
                    self.assertTrue(alias.is_symlink())
                    self.assertEqual(alias.resolve(strict=True), fw / (target + ".zst"))
                    self.assertEqual(subprocess.check_output(["zstd", "-qdc", alias.resolve(strict=True)]),
                                     (src / target).read_bytes())
            self.assertFalse((fw / "dell/other.bin.zst").exists())
            self.assertTrue((subpkg / "usr/lib/firmware/i915/fixture.bin.zst").is_file())

    def test_intel_ipu_aliases_follow_their_target_package(self):
        # WHENCE 20261224: both aliases live directly under intel/, but point
        # at payloads under intel/ipu/, which belongs to linux-firmware-intel.
        target = "intel/ipu/irci_irci_ecr-master_20161208_0213_20170112_1500.bin"
        links = {
            "intel/ipu3-fw.bin": "ipu/irci_irci_ecr-master_20161208_0213_20170112_1500.bin",
            "intel/irci_irci_ecr-master_20161208_0213_20170112_1500.bin":
                "ipu/irci_irci_ecr-master_20161208_0213_20170112_1500.bin",
        }
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg, subpkg = (root / p for p in ("src", "pkg", "intel"))
            payload = src / target
            payload.parent.mkdir(parents=True)
            payload.write_bytes(b"camera firmware fixture")
            lines = [f"File: {target}"]
            for link, target_path in links.items():
                lines.append(f"Link: {link} -> {target_path}")
            (src / "WHENCE").write_text("\n".join(lines) + "\n")
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            env = dict(os.environ, SRC=str(src), PKG=str(pkg),
                       SUBPKG=str(subpkg), JOBS="2")
            subprocess.run(
                ["bash", "-ec", '. "$1"; package; package_linux_firmware_intel',
                 "firmware", str(RECIPE)], env=env, cwd=src, check=True, timeout=15)
            main_fw = pkg / "usr/lib/firmware"
            intel_fw = subpkg / "usr/lib/firmware"
            target_zst = intel_fw / (target + ".zst")
            self.assertTrue(target_zst.is_file(), "the IPU payload must be in linux-firmware-intel")
            for link in links:
                with self.subTest(link=link):
                    self.assertFalse((main_fw / (link + ".zst")).exists(),
                                     "main must not keep a dangling IPU alias")
                    self.assertFalse((main_fw / (link + ".zst")).is_symlink())
                    alias = intel_fw / (link + ".zst")
                    self.assertTrue(alias.is_symlink())
                    self.assertEqual(alias.resolve(strict=True), target_zst)
                    self.assertEqual(subprocess.check_output(["zstd", "-qdc", str(alias.resolve(strict=True))]),
                                     payload.read_bytes())

    def test_ti_audio_firmware_kept(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg = root / "src", root / "pkg"
            source = src / "ti/audio/tas2781/TAS2XXX0C94.bin"
            source.parent.mkdir(parents=True)
            source.write_bytes(b"amplifier firmware")
            arm = src / "ti/vpdma-1b8.bin"
            arm.write_bytes(b"arm board firmware")
            (src / "WHENCE").write_text(
                "File: ti/audio/tas2781/TAS2XXX0C94.bin\n"
                "Link: TAS2XXX0C94.bin -> ti/audio/tas2781/TAS2XXX0C94.bin\n"
                "File: ti/vpdma-1b8.bin\n"
            )
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            env = dict(os.environ, SRC=str(src), PKG=str(pkg), JOBS="2")
            subprocess.run(
                ["bash", "-ec", '. "$1"; package', "firmware", str(RECIPE)],
                env=env, cwd=src, check=True, timeout=15)
            firmware = pkg / "usr/lib/firmware"
            target = firmware / "ti/audio/tas2781/TAS2XXX0C94.bin.zst"
            self.assertTrue(target.is_file())
            link = firmware / "TAS2XXX0C94.bin.zst"
            self.assertTrue(link.is_symlink())
            self.assertEqual(link.resolve(strict=True), target)
            self.assertEqual(
                subprocess.check_output(["zstd", "-qdc", str(target)]),
                source.read_bytes())
            self.assertFalse((firmware / "ti/vpdma-1b8.bin.zst").exists())

    def test_server_network_and_storage_adapters_are_split(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg, subpkg = (root / p for p in ("src", "pkg", "server"))
            server = {
                "bnx2/bnx2-mips-06-6.2.3.fw": b"bnx2 firmware",
                "adaptec/starfire_rx.bin": b"adaptec firmware",
                "advansys/mcode.bin": b"advansys firmware",
                "isci/isci_firmware.bin": b"isci firmware",
            }
            for path, data in server.items():
                payload = src / path
                payload.parent.mkdir(parents=True, exist_ok=True)
                payload.write_bytes(data)
            main_payload = src / "e100/e100-1.bin"
            main_payload.parent.mkdir(parents=True)
            main_payload.write_bytes(b"desktop network firmware")
            (src / "WHENCE").write_text(
                "\n".join(f"File: {path}" for path in server) + "\n"
                "Link: bnx2/bnx2-mips-06-6.2.3.alias -> bnx2-mips-06-6.2.3.fw\n"
                "File: e100/e100-1.bin\n"
            )
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            env = dict(os.environ, SRC=str(src), PKG=str(pkg),
                       SUBPKG=str(subpkg), JOBS="2")
            subprocess.run(
                ["bash", "-ec", '. "$1"; package; package_linux_firmware_server',
                 "firmware", str(RECIPE)], env=env, cwd=src, check=True, timeout=15)
            main_fw = pkg / "usr/lib/firmware"
            server_fw = subpkg / "usr/lib/firmware"
            for path, data in server.items():
                with self.subTest(path=path):
                    self.assertFalse((main_fw / (path + ".zst")).exists(),
                                     "server firmware must not stay in main")
                    target = server_fw / (path + ".zst")
                    self.assertTrue(target.is_file())
                    self.assertEqual(
                        subprocess.check_output(["zstd", "-qdc", str(target)]), data)
            alias = server_fw / "bnx2/bnx2-mips-06-6.2.3.alias.zst"
            self.assertTrue(alias.is_symlink())
            self.assertEqual(alias.resolve(strict=True),
                             server_fw / "bnx2/bnx2-mips-06-6.2.3.fw.zst")
            self.assertFalse((main_fw / "bnx2/bnx2-mips-06-6.2.3.alias.zst").exists())
            self.assertTrue((main_fw / "e100/e100-1.bin.zst").is_file())
            self.assertFalse((server_fw / "e100/e100-1.bin.zst").exists())


if __name__ == "__main__":
    unittest.main()
