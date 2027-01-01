"""The seat daemon outlives the graphical session, and a crash of it does not end the login screen."""
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]


class SeatOrder(unittest.TestCase):
    def test_greeter_keeps_seatd(self):
        """dinit stops a service after those that depend on it, but does not wait for a waits-for."""
        self.assertIn("\ndepends-on: seatd\n", (TOP / "src/shell/greeter/greeter.service").read_text())

    def test_seatd_recovers_in_place(self):
        """Otherwise its crash would stop the greeter, which dinit does not start again."""
        seatd = (TOP / "packages/seatd/seatd.service").read_text()
        self.assertIn("\nrestart = on-failure\n", seatd)
        self.assertIn("\nsmooth-recovery = yes\n", seatd)


if __name__ == "__main__":
    unittest.main()
