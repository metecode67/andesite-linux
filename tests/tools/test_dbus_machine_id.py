"""Check that the D-Bus system bus gets a machine id before it starts."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
DBUS = TOP / "packages/dbus"


def settings(name):
    """Read the key/value and key: value settings of a dinit service file."""
    values = {}
    for raw in (DBUS / name).read_text().splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if "=" in line:
            key, value = line.split("=", 1)
        elif ":" in line:
            key, value = line.split(":", 1)
        else:
            continue
        values.setdefault(key.strip(), []).append(value.strip())
    return values


class DbusMachineId(unittest.TestCase):
    def test_system_bus_waits_for_the_machine_id_unit(self):
        unit = settings("dbus-machine-id")
        self.assertEqual(unit.get("type"), ["scripted"])
        self.assertEqual(unit.get("command"),
                         ["/usr/bin/dbus-uuidgen --ensure=/etc/machine-id"])
        self.assertIn("sysinit", unit.get("depends-on", []))

        bus = settings("dbus")
        # The bus runs without an id, and the desktop does not run without the bus. So it waits for
        # the id, but an empty or damaged /etc/machine-id, which dbus-uuidgen refuses, must not stop it.
        self.assertIn("dbus-machine-id", bus.get("waits-for", []))
        self.assertNotIn("dbus-machine-id", bus.get("depends-on", []))

        recipe = (DBUS / "recipe.sh").read_text()
        self.assertIn('"$RECIPE/dbus-machine-id"', recipe)
        self.assertIn('"$PKG/usr/lib/dinit.d/dbus-machine-id"', recipe)

    @unittest.skipUnless(shutil.which("dbus-uuidgen"), "needs dbus-uuidgen")
    def test_ensure_creates_and_keeps_a_machine_id(self):
        with tempfile.TemporaryDirectory(prefix="andesite-machine-id.") as tmp:
            path = Path(tmp) / "machine-id"
            first = subprocess.run(["dbus-uuidgen", f"--ensure={path}"],
                                   capture_output=True, text=True, timeout=10)
            self.assertEqual(first.returncode, 0, first.stderr)
            created = path.read_text()
            self.assertRegex(created, r"^[0-9a-f]{32}\n$")

            again = subprocess.run(["dbus-uuidgen", f"--ensure={path}"],
                                   capture_output=True, text=True, timeout=10)
            self.assertEqual(again.returncode, 0, again.stderr)
            self.assertEqual(path.read_text(), created)


if __name__ == "__main__":
    unittest.main()
