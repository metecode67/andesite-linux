"""Check the greeter dinit service contract and its splash dependency."""
import re
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
GREETER_SERVICE = TOP / "src/shell/greeter/greeter.service"
SPLASH_SERVICE = TOP / "packages/andesite-splash/splash"
SPLASH_SCRIPT = TOP / "packages/andesite-init/scripts/splash"
INIT = TOP / "packages/andesite-init"


def parse_service(path):
    """Return (fields, meta lines), accepting both ':' and '=' directives."""
    fields, meta = {}, []
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        if line.startswith("@meta "):
            meta.append(line)
            continue
        match = re.fullmatch(r"([A-Za-z0-9_-]+)\s*[:=]\s*(.*?)\s*", line)
        if not match:
            raise AssertionError(f"{path.name}: not a service setting: {line!r}")
        fields.setdefault(match.group(1), []).append(match.group(2))
    return fields, meta


class GreeterService(unittest.TestCase):
    def setUp(self):
        self.fields, self.meta = parse_service(GREETER_SERVICE)

    def test_process_contract(self):
        self.assertEqual(self.fields.get("description"), ["Graphical login"])
        self.assertEqual(self.fields.get("type"), ["process"])
        self.assertEqual(self.fields.get("command"), ["/usr/bin/andesite-sessiond tty1"])
        self.assertEqual(self.fields.get("log-type"), ["buffer"])
        self.assertEqual(self.fields.get("restart"), ["false"])

    def test_boot_dependencies_and_waits(self):
        depends = self.fields.get("depends-on", [])
        waits = self.fields.get("waits-for", [])
        self.assertEqual(len(depends), len(set(depends)), "duplicate depends-on entry")
        self.assertEqual(len(waits), len(set(waits)), "duplicate waits-for entry")
        # The greeter needs early boot, the splash handover and seatd before it starts.
        self.assertEqual(set(depends), {"sysinit", "splash", "seatd"})
        # dbus and andesited may start late; the greeter waits for them without
        # making them a hard dependency of login.
        self.assertEqual(set(waits), {"dbus", "andesited"})
        self.assertFalse(set(depends) & set(waits))

    def test_login_hook_and_splash_command_are_installed(self):
        self.assertEqual(self.meta, ["@meta enable-via login"])
        self.assertTrue((INIT / "services/login").is_file(),
                        "greeter hooks into a login service that does not exist")

        splash_fields, _ = parse_service(SPLASH_SERVICE)
        for key in ("command", "stop-command"):
            self.assertEqual(splash_fields.get(key), [f"/usr/lib/andesite/boot/splash {'start' if key == 'command' else 'stop'}"])
        self.assertTrue(SPLASH_SCRIPT.is_file())
        init_recipe = (INIT / "recipe.sh").read_text(encoding="utf-8")
        self.assertRegex(
            init_recipe,
            r'install\b[^\n]*"\$PKG/usr/lib/andesite/boot"[^\n]*scripts/\*',
        )


if __name__ == "__main__":
    unittest.main()
