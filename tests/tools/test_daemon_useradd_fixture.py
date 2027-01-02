"""Check the generated private skeleton and -P handoff without useradd or root."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "daemon"))
from fixture_diagnostics import wrap_creation_helper
from fixture_useradd import SKELETON_CONTENT, SKELETON_FILE, write_useradd_defaults


class UseraddFixture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-skel. ' ")
        self.addCleanup(tmp.cleanup)
        self.top = Path(tmp.name)
        self.root = self.top / "root"
        self.root.mkdir()

        def put(path, text):
            target = self.root / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(text)

        write_useradd_defaults(put)

    def test_generated_private_defaults_and_skeleton(self):
        self.assertEqual((self.root / "etc/default/useradd").read_text(),
                         "SHELL=/bin/bash\nHOME=/home\nSKEL=/etc/skel\n")
        self.assertEqual(list((self.root / "etc/skel").iterdir()),
                         [self.root / "etc/skel" / SKELETON_FILE])
        self.assertEqual((self.root / "etc/skel" / SKELETON_FILE).read_text(),
                         SKELETON_CONTENT)

    def test_inert_prefixed_helper_reads_only_generated_skeleton(self):
        # Model just shadow's defaults-file and explicit SKEL prefix handling
        # with an inert program. This is not a real useradd integration test.
        # No account databases, directories outside the temp root or host
        # skeleton are read or changed.
        bindir = self.top / "bin"
        bindir.mkdir()
        helper = bindir / "useradd-fixture"
        real = self.top / "inert helper"
        real.write_text(f"#!{sys.executable}\n" + f"""from pathlib import Path
import sys
assert sys.argv[1:3] == ['-P', {str(self.root)!r}]
assert sys.argv[3:] == ['-m', '-c', 'Synthetic', '-G', 'synthetic', '--', 'demo']
root = Path(sys.argv[2])
config = dict(line.split('=', 1) for line in (root / 'etc/default/useradd').read_text().splitlines())
assert config['SKEL'] == '/etc/skel'
skel = root / config['SKEL'].lstrip('/')
assert skel.resolve().is_relative_to(root)
print((skel / {SKELETON_FILE!r}).read_text(), end='')
""")
        real.chmod(0o700)
        helper.symlink_to(real)
        markers = self.top / "markers"
        wrap_creation_helper(helper, self.root, markers)
        result = subprocess.run([helper, "-P", str(self.root), "-m", "-c", "Synthetic",
                                 "-G", "synthetic", "--", "demo"],
                                text=True, capture_output=True, timeout=3, check=True)
        self.assertEqual(result.stdout, SKELETON_CONTENT)
        self.assertTrue((markers / "started").is_dir())
        self.assertTrue((markers / "returned-ok").is_dir())
        self.assertEqual(result.stderr, "")


if __name__ == "__main__":
    unittest.main()
