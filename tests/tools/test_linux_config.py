"""Check invariants in the Linux kernel config fragments that scripts cannot see."""
import unittest
from pathlib import Path

TOP = Path(__file__).resolve().parents[2]
CONFIG_DIR = TOP / "packages/linux/config"


def merged_config():
    """Read the fragments in merge order, where a later line replaces an earlier one."""
    values = {}
    for path in sorted(CONFIG_DIR.glob("*.config")):
        for raw in path.read_text().splitlines():
            line = raw.strip()
            if line.startswith("# CONFIG_") and line.endswith(" is not set"):
                values[line[2:].split()[0]] = "n"
            elif line.startswith("CONFIG_") and "=" in line:
                key, value = line.split("=", 1)
                values[key] = value
    return values


class LinuxConfig(unittest.TestCase):
    def test_legacy_via_pata_has_a_native_driver(self):
        config = merged_config()
        self.assertIn(config.get("CONFIG_PATA_VIA"), ("y", "m"),
                      "the default generic ATA driver does not claim ordinary VIA IDE controllers")

    def test_lsm_list_enables_configured_security_modules(self):
        config = merged_config()
        self.assertEqual(config.get("CONFIG_SECURITY_APPARMOR"), "y")
        lsm = [entry.strip() for entry in config.get("CONFIG_LSM", "").strip('"').split(",") if entry.strip()]
        self.assertIn("apparmor", lsm, "CONFIG_SECURITY_APPARMOR=y is ignored unless apparmor is in CONFIG_LSM")
        if "bpf" in lsm:
            self.assertEqual(config.get("CONFIG_BPF_LSM"), "y",
                             "CONFIG_LSM names bpf while CONFIG_BPF_LSM is off")

    def test_bluetooth_uart_driver_has_a_transport(self):
        config = merged_config()
        if config.get("CONFIG_BT_HCIUART") not in ("y", "m"):
            self.skipTest("BT_HCIUART is not enabled")
        self.assertEqual(config.get("CONFIG_SERIAL_DEV_BUS"), "y",
                         "UART Bluetooth needs SERIAL_DEV_BUS for its serdev transports")
        self.assertEqual(config.get("CONFIG_SERIAL_DEV_CTRL_TTYPORT"), "y")
        self.assertEqual(config.get("CONFIG_BT_HCIUART_H4"), "y",
                         "hci_uart without H4 has no serial protocol at all")
        for protocol in ("INTEL", "BCM", "RTL", "QCA"):
            with self.subTest(protocol=protocol):
                self.assertEqual(config.get(f"CONFIG_BT_HCIUART_{protocol}"), "y")


if __name__ == "__main__":
    unittest.main()
