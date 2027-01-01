"""The system log has one clock, whichever C library a program uses."""
from pathlib import Path
import unittest


class SyslogClock(unittest.TestCase):
    def test_time_of_arrival(self):
        """musl's syslog() sends UTC without saying so; -T takes the local time of arrival instead."""
        service = Path(__file__).resolve().parents[2] / "packages/sysklogd/syslogd"
        self.assertRegex(service.read_text(), r"(?m)^command = /usr/bin/syslogd .*-T\b")


if __name__ == "__main__":
    unittest.main()
