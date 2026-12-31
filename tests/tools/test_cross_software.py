import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/cross"))
import software


class SoftwareTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        env = patch.dict(os.environ, HOME=folder.name, XDG_DATA_HOME=folder.name)
        env.start()
        self.addCleanup(env.stop)
        self.client = software.Backend()
        self.addCleanup(self.client.close)

    @patch("software.Catalogue")
    def test_idle_and_installed_are_offline(self, catalogue):
        self.assertEqual(self.client.request("debian", "installed", ""), ([], {}))
        self.assertEqual(self.client.request("ubuntu", "installed", ""), ([], {}))
        catalogue.assert_not_called()

    @patch("software.Catalogue")
    def test_bound_cache_and_source_switch(self, catalogue):
        self.client.request("debian", "search", "git")
        first = Path(self.client.work.name)
        self.client.request("debian", "search", "htop")
        self.assertEqual(catalogue.call_count, 1)
        self.client.request("ubuntu", "search", "htop")
        self.assertFalse(first.exists())
        self.assertIs(catalogue.call_args.args[1], software.ubuntu)
        self.client.until = 0
        self.client.request("ubuntu", "search", "git")
        self.assertEqual(catalogue.call_count, 3)

    @patch("software.change", return_value={})
    @patch("software.Catalogue")
    def test_update_refreshes_and_removal_works_offline(self, catalogue, change):
        self.client.request("debian", "search", "git")
        self.client.request("debian", "update", "git")
        self.assertEqual(catalogue.call_count, 2)
        self.client.request("debian", "remove", "git")
        self.assertEqual(catalogue.call_count, 2)
        self.assertIsNone(change.call_args.args[3])

    @patch("software.Catalogue", side_effect=ValueError("unverified"))
    @patch("software.change")
    def test_fail_closed(self, change, catalogue):
        with self.assertRaisesRegex(ValueError, "unverified"):
            self.client.request("ubuntu", "install", "git")
        change.assert_not_called()


if __name__ == "__main__":
    unittest.main()
