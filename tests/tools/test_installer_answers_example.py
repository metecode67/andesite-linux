"""Every answer key the installer accepts is discoverable in answers.example."""
from pathlib import Path
import re
import unittest


TOP = Path(__file__).resolve().parents[2]


class InstallerAnswersExample(unittest.TestCase):
    def test_template_documents_every_answer_key(self):
        installer = (TOP / "src/installer/andesite-install").read_text()
        match = re.search(r'^ANSWER_KEYS="([^"]*)"', installer, re.M)
        self.assertIsNotNone(match)
        keys = match[1].split()
        template = (TOP / "src/installer/answers.example").read_text()
        documented = set(re.findall(r"^\s*#?\s*([A-Z][A-Z0-9_]*)=", template, re.M))
        missing = [key for key in keys if key not in documented]
        self.assertEqual(missing, [], "answers.example is missing: " + ", ".join(missing))


if __name__ == "__main__":
    unittest.main()
