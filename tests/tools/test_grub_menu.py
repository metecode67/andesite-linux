"""Check the live GRUB menu's entries, arguments, defaults and hotkeys."""
import re
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]
TEMPLATE = TOP / "image/grub/grub.cfg"
NAME = "Andesite 1.0"
LABEL = "ANDESITE_1_0"


def render(desktop, text=None):
    entry = (f'menuentry "{NAME}" --hotkey=d --class andesite {{\n'
             '\tstart quiet splash loglevel=3\n}') if desktop else ""
    cfg = TEMPLATE.read_text() if text is None else text
    for key, value in {"LABEL": LABEL, "NAME": NAME, "DESKTOP": entry,
                       "DESKTOPARG": "" if desktop else "text"}.items():
        cfg = cfg.replace(f"@{key}@", value)
    return cfg


def entries(cfg):
    """(label, hotkey, body) for every menuentry, including indented ones."""
    found = []
    for match in re.finditer(r'(?ms)^[ \t]*menuentry "([^"]*)"([^\n{]*)\{(.*?)\}', cfg):
        hotkey = re.search(r"--hotkey=(\S+)", match.group(2))
        found.append((match.group(1), hotkey.group(1) if hotkey else None, match.group(3)))
    return found


def by_hotkey(cfg, hotkey):
    matches = [(label, body) for label, key, body in entries(cfg) if key == hotkey]
    if len(matches) != 1:
        raise AssertionError(f"expected one menu entry with --hotkey={hotkey}, got {matches!r}")
    return matches[0]


def words(body):
    return body.split()


class GrubMenu(unittest.TestCase):
    def test_all_placeholders_are_replaced(self):
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                cfg = render(desktop)
                self.assertEqual(re.findall(r"@[A-Z_]+@", cfg), [])
                self.assertNotIn("@DESKTOP@", cfg)
                self.assertNotIn("@DESKTOPARG@", cfg)
                self.assertIn(LABEL, cfg)
                self.assertIn(NAME, cfg)

    def test_default_zero_selects_desktop_or_text_mode(self):
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                cfg = render(desktop)
                self.assertEqual(re.findall(r"(?m)^set default=0$", cfg), ["set default=0"])
                label, hotkey, body = entries(cfg)[0]
                if desktop:
                    self.assertEqual((label, hotkey), (NAME, "d"))
                    self.assertEqual(words(body), ["start", "quiet", "splash", "loglevel=3"])
                else:
                    self.assertEqual((label, hotkey), (f"{NAME}, text mode", "t"))
                    self.assertEqual(words(body),
                                     ["start", "text", "quiet", "splash", "loglevel=3"])

    def test_copy_to_memory_passes_text_only_without_desktop(self):
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                _, body = by_hotkey(render(desktop), "m")
                args = words(body)
                self.assertEqual(args[:2], ["start", "copytoram"])
                self.assertEqual("text" in args, not desktop)
                self.assertIn("splash", args)
                self.assertIn("loglevel=3", args)

    def test_safe_graphics_and_serial_pass_text_kernel_options(self):
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                cfg = render(desktop)
                _, safe = by_hotkey(cfg, "g")
                self.assertRegex(safe, r"(?m)^\s*set gfxpayload=text\s*$")
                safe_args = words(safe)
                self.assertEqual(safe_args[safe_args.index("start"):], ["start", "nomodeset"])
                _, serial = by_hotkey(cfg, "s")
                self.assertRegex(serial, r"(?m)^\s*set gfxpayload=text\s*$")
                self.assertEqual(words(serial)[words(serial).index("start"):],
                                 ["start", "text", "console=tty0", "console=ttyS0,115200"])

    def test_hotkeys_are_unique_and_match_expected_entries(self):
        expected = {
            "t": f"{NAME}, text mode",
            "m": "Copy to memory, then the medium can be removed",
            "g": "Safe graphics and all messages",
            "s": "Serial console (ttyS0, 115200)",
            "f": "Firmware settings",
            "h": "Start from the first hard disk",
        }
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                entries_now = entries(render(desktop))
                hotkeys = [hotkey for _, hotkey, _ in entries_now]
                self.assertTrue(all(hotkeys), f"menu entry without a hotkey: {entries_now!r}")
                self.assertEqual(len(hotkeys), len(set(hotkeys)), f"duplicate hotkeys: {hotkeys}")
                wanted = dict(expected)
                if desktop:
                    wanted["d"] = NAME
                self.assertEqual({key: label for label, key, _ in entries_now}, wanted)

    def test_fwsetup_stays_guarded_in_efi_branch(self):
        for desktop in (True, False):
            with self.subTest(desktop=desktop):
                cfg = render(desktop)
                platform = re.search(
                    r'(?ms)^if \[ "\$grub_platform" = efi \]; then\n(.*?)^else\n(.*?)^fi\n', cfg)
                self.assertIsNotNone(platform, "EFI/BIOS platform block is missing")
                efi, bios = platform.group(1), platform.group(2)
                guard = re.search(
                    r'(?ms)^[ \t]+if fwsetup --is-supported;\s*then\n(.*?)^[ \t]+fi\n', efi)
                self.assertIsNotNone(guard, "Firmware settings is not guarded by fwsetup --is-supported")
                self.assertRegex(
                    guard.group(1),
                    r'(?ms)^\s*menuentry "Firmware settings" --hotkey=f\s*\{\s*fwsetup\s*\}')
                self.assertEqual(len(re.findall(r"\bfwsetup\b", efi)), 2,
                                 "every fwsetup call must be the check or its guarded entry")
                self.assertNotIn("Firmware settings", efi[:guard.start()] + efi[guard.end():])
                self.assertRegex(bios, r'(?m)^\s*menuentry "Start from the first hard disk" --hotkey=h')
                self.assertRegex(bios, r"(?m)^\s*chainloader \+1$")


if __name__ == "__main__":
    unittest.main()
