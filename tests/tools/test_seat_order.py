"""Check dinit ordering between the greeter and seatd."""
from pathlib import Path
import re
import unittest


TOP = Path(__file__).resolve().parents[2]
GREETER = TOP / "src/shell/greeter/greeter.service"
SEATD = TOP / "packages/seatd/seatd.service"


def values(path, key):
    """All values of a dinit directive, accepting both ':' and '=' syntax."""
    found = []
    for line in path.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        match = re.match(rf"{re.escape(key)}\s*[:=]\s*(.+)$", line)
        if match:
            found.extend(match.group(1).split())
    return found


class SeatOrder(unittest.TestCase):
    def test_greeter_hard_depends_on_seatd(self):
        self.assertIn("seatd", values(GREETER, "depends-on"))
        self.assertNotIn("seatd", values(GREETER, "waits-for"))

    def test_seatd_recovers_smoothly_after_a_crash(self):
        self.assertEqual(values(SEATD, "restart"), ["on-failure"])
        self.assertEqual(values(SEATD, "smooth-recovery"), ["yes"])


if __name__ == "__main__":
    unittest.main()
