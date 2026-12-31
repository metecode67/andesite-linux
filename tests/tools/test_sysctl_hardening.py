"""Check the kernel hardening settings shipped by andesite-base."""
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]
SYSCTL = TOP / "packages/andesite-base/files/sysctl-hardening.conf"


def settings():
    values = {}
    for lineno, raw in enumerate(SYSCTL.read_text().splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if "=" not in line:
            raise AssertionError(f"{SYSCTL}:{lineno}: expected KEY = VALUE")
        key, value = line.split("=", 1)
        key = key.strip()
        value = " ".join(value.split())
        if key in values:
            raise AssertionError(f"{SYSCTL}:{lineno}: duplicate setting {key}")
        values[key] = value
    return values


class SysctlHardening(unittest.TestCase):
    def test_source_routing_is_disabled_for_new_interfaces(self):
        values = settings()
        required = (
            "net.ipv4.conf.all.accept_source_route",
            "net.ipv4.conf.default.accept_source_route",
            "net.ipv6.conf.all.accept_source_route",
            "net.ipv6.conf.default.accept_source_route",
        )
        for key in required:
            with self.subTest(key=key):
                self.assertEqual(
                    values.get(key), "0",
                    f"{key} must be 0 so interfaces created after boot inherit the setting")
        for key, value in values.items():
            if key.endswith(".accept_source_route"):
                with self.subTest(override=key):
                    self.assertEqual(value, "0", f"{key} re-enables source routing")


if __name__ == "__main__":
    unittest.main()
