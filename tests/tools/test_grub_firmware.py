"""The live GRUB firmware-settings entry is only shown when firmware supports it."""
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
TEMPLATE = TOP / "image/grub/grub.cfg"


def render(desktop):
    name = "Andesite 1.0"
    entry = (f'menuentry "{name}" --hotkey=d --class andesite {{\n'
             '\tstart quiet splash loglevel=3\n}') if desktop else ""
    cfg = TEMPLATE.read_text()
    for key, value in {"LABEL": "ANDESITE_1_0", "NAME": name, "DESKTOP": entry,
                       "DESKTOPARG": "" if desktop else "text"}.items():
        cfg = cfg.replace(f"@{key}@", value)
    return cfg


class GrubFirmware(unittest.TestCase):
    def test_efi_firmware_entry_is_guarded_by_fwsetup_support(self):
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                cfg = render(desktop)
                self.assertNotRegex(cfg, r"@(?:LABEL|NAME|DESKTOP|DESKTOPARG)@")
                platform = re.search(
                    r'(?ms)^if \[ "\$grub_platform" = efi \]; then\n(.*?)^else\n(.*?)^fi\n', cfg)
                self.assertIsNotNone(platform, "EFI/BIOS platform block is missing")
                efi = platform.group(1)
                guard = re.search(r"(?ms)^[ \t]+if fwsetup --is-supported;\s*then\n(.*?)^[ \t]+fi\n", efi)
                self.assertIsNotNone(guard, "Firmware settings is not guarded by fwsetup --is-supported")
                self.assertRegex(
                    guard.group(1),
                    r'(?ms)^\s*menuentry "Firmware settings"[^\n]*\{\s*fwsetup\s*\}')
                self.assertEqual(len(re.findall(r"\bfwsetup\b", efi)), 2,
                                 "every fwsetup call must be the check or its guarded entry")
                self.assertNotIn("Firmware settings", efi[:guard.start()] + efi[guard.end():])
                self.assertRegex(platform.group(2), r"(?m)^\s*menuentry \"Start from the first hard disk\"")
                self.assertRegex(platform.group(2), r"(?m)^\s*chainloader \+1$")

    @unittest.skipUnless(shutil.which("grub-script-check"), "needs grub-script-check")
    def test_generated_configs_pass_grub_script_check(self):
        with tempfile.TemporaryDirectory(prefix="grub-firmware.") as tmp:
            for desktop in (True, False):
                with self.subTest(desktop=desktop):
                    path = Path(tmp) / ("desktop.cfg" if desktop else "standard.cfg")
                    path.write_text(render(desktop))
                    result = subprocess.run(["grub-script-check", str(path)],
                                            capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
