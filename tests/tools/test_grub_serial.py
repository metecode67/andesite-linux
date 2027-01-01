"""Check the live GRUB menu enables serial output without losing graphics."""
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


class GrubSerial(unittest.TestCase):
    def test_serial_and_graphical_output_are_enabled_conditionally(self):
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                cfg = render(desktop)
                self.assertNotRegex(cfg, r"@(?:LABEL|NAME|DESKTOP|DESKTOPARG)@")
                serial = re.search(r"(?ms)^if serial[^\n]*; then\n(.*?)^fi\n", cfg)
                self.assertIsNotNone(serial, "serial initialization block is missing")
                self.assertRegex(serial.group(1), r"(?m)^\s*terminal_input console serial$")
                self.assertRegex(serial.group(1), r"(?m)^\s*terminal_output console serial$")
                self.assertRegex(serial.group(1), r"(?m)^\s*set serial_console=yes$")

                loadfont = re.search(r"(?ms)^if loadfont [^\n]*; then\n(.*?)^fi\n", cfg)
                self.assertIsNotNone(loadfont, "font/theme block is missing")
                body = loadfont.group(1)
                self.assertIn("gfxterm serial", body)
                self.assertRegex(body, r"(?m)^\s*if .*serial.*;\s*then$")
                self.assertRegex(body, r"(?m)^\s*terminal_output gfxterm serial$")
                self.assertRegex(body, r"(?m)^\s*terminal_output gfxterm$")

    def test_serial_entry_stays_in_text_mode(self):
        # sessiond and getty only stay off the desktop when the command line
        # says "text"; the serial entry sets a text gfxpayload and must pass it.
        serial = re.search(r'(?ms)^menuentry "Serial console[^\n]*\{\n(.*?)^\}', render(True))
        self.assertIsNotNone(serial, "serial console menu entry is missing")
        self.assertRegex(serial.group(1), r"(?m)^\s*set gfxpayload=text$")
        self.assertRegex(serial.group(1), r"(?m)^\s*start text console=tty0 console=ttyS0,115200$")

    @unittest.skipUnless(shutil.which("grub-script-check"), "needs grub-script-check")
    def test_generated_configs_pass_grub_script_check(self):
        with tempfile.TemporaryDirectory(prefix="grub-serial.") as tmp:
            for desktop in (True, False):
                with self.subTest(desktop=desktop):
                    path = Path(tmp) / ("desktop.cfg" if desktop else "standard.cfg")
                    path.write_text(render(desktop))
                    result = subprocess.run(["grub-script-check", str(path)],
                                            capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
