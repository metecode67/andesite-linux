"""libpciaccess reads its PCI database from a path that must be installed at runtime."""
from pathlib import Path
import re
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402

PCI_IDS = "/usr/share/hwdata"


class PciIdsDependency(unittest.TestCase):
    def test_hwdata_is_a_runtime_dependency_for_the_configured_pci_ids_path(self):
        recipe = andesite.Recipe("libpciaccess")
        text = (TOP / "packages/libpciaccess/recipe.sh").read_text()
        self.assertEqual(re.findall(r"-Dpci-ids=(\S+)", text), [PCI_IDS])
        self.assertIn("hwdata", recipe.depends)
        hwdata = (TOP / "packages/hwdata/recipe.sh").read_text()
        self.assertIn("--datadir=/usr/share", hwdata)


if __name__ == "__main__":
    unittest.main()
