"""Generated regular files only; no ISO, signer, upload/download or cache service."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
HELPER = TOP / ".github/scripts/trial-handoff.py"
DESKTOP = "andesite-1.0-x86_64.iso"
STANDARD = "andesite-1.0-standard-x86_64.iso"
MANIFEST = "trial-manifest.json"
IDENTITY = ["--version", "1.0", "--commit", "a" * 40, "--run", "123", "--attempt", "2"]
IDS = ["--desktop-id", "100", "--desktop-digest", "sha256:" + "b" * 64,
       "--standard-id", "101", "--standard-digest", "c" * 64,
       "--repo-id", "102", "--repo-digest", "d" * 64]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def dump(path, obj):
    path.write_text(json.dumps(obj, separators=(",", ":"), sort_keys=True) + "\n")


class TrialHandoff(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="trial-handoff-test-")
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.build = self.tmp / "build"
        (self.build / "images").mkdir(parents=True)
        (self.build / "repo").mkdir()
        for n in (DESKTOP, STANDARD):
            data = ("generated ISO placeholder " + n).encode()
            (self.build / "images" / n).write_bytes(data)
            (self.build / "images" / (n + ".sha256")).write_text(f"{sha(data)}  {n}\n")
        blocks = []
        for name in ("bc", "linux"):
            data = ("generated archive " + name).encode()
            archive = f"{name}-1.0-1.x86_64.qpk"
            (self.build / "repo" / archive).write_bytes(data)
            blocks.append(f"name = {name}\nversion = 1.0-1\nfile = {archive}\ncsize = {len(data)}\nsha256 = {sha(data)}\n")
        (self.build / "repo" / "andesite.db").write_text("serial = 1\n\n" + "\n".join(blocks))
        (self.build / "repo" / "andesite.db.sig").write_bytes(b"generated signature placeholder, not a signature")
        # Match legacy artifact behavior: preserve all regular .qpk, including
        # an unreferenced old archive, but never upload builder-only metadata.
        (self.build / "repo" / "bc-0.9-1.x86_64.qpk").write_bytes(b"older generated package")
        (self.build / "repo" / ".seed-built").write_bytes(b"")
        (self.build / "repo" / ".cache.json").write_text("{}")

    def run_helper(self, command, *args, good=True):
        p = subprocess.run([sys.executable, str(HELPER), command, *(str(v) for v in args)],
                           capture_output=True, text=True, timeout=10)
        if good:
            self.assertEqual(p.returncode, 0, p.stderr)
        else:
            self.assertNotEqual(p.returncode, 0, p.stdout + p.stderr)
        return p

    def create(self, good=True):
        self.run_helper("create", *IDENTITY, "--root", self.build,
                        "--output", self.build / MANIFEST, good=good)
        if good:
            self.manifest = json.loads((self.build / MANIFEST).read_text())
            self.manifest_sha = sha((self.build / MANIFEST).read_bytes())
            self.binding = [*IDENTITY, "--manifest-sha256", self.manifest_sha, *IDS]

    def download(self, profile, name=None):
        dst = self.tmp / (name or profile)
        dst.mkdir()
        shutil.copyfile(self.build / MANIFEST, dst / MANIFEST)
        for rel in self.manifest["files"]:
            wanted = (profile == "all" or (profile == "repo" and rel.startswith("repo/")) or
                      (profile == "desktop" and rel in ("images/" + DESKTOP, "images/" + DESKTOP + ".sha256")) or
                      (profile == "standard" and rel in ("images/" + STANDARD, "images/" + STANDARD + ".sha256")))
            if wanted:
                (dst / rel).parent.mkdir(exist_ok=True)
                shutil.copyfile(self.build / rel, dst / rel)
        return dst

    def verify(self, dst, profile, good=True, expected=None, identity=IDENTITY):
        return self.run_helper("verify", *identity, "--root", dst, "--manifest", dst / MANIFEST,
                               "--manifest-sha256", expected or self.manifest_sha,
                               "--profile", profile, good=good)

    def make_receipt(self, profile, attempt="2", name=None, binding=None, good=True):
        path = self.tmp / (name or profile + ".json")
        self.run_helper("receipt", *(binding or self.binding), "--profile", profile,
                        "--boot-attempt", attempt, "--output", path, good=good)
        return path

    def provenance(self, d, s, attempt="3", name="verification.json", good=True):
        path = self.tmp / name
        self.run_helper("verify-receipts", *self.binding, "--desktop-receipt", d,
                        "--standard-receipt", s, "--verification-attempt", attempt,
                        "--output", path, good=good)
        return path

    def test_exact_payload_and_role_subsets(self):
        self.create()
        self.assertNotIn("repo/.seed-built", self.manifest["files"])
        self.assertNotIn("repo/.cache.json", self.manifest["files"])
        self.assertIn("repo/bc-0.9-1.x86_64.qpk", self.manifest["files"])
        for role in ("desktop", "standard", "repo", "all"):
            with self.subTest(role=role):
                self.verify(self.download(role), role)

    def test_missing_extra_and_wrong_role_payload_refused(self):
        self.create()
        dst = self.download("desktop")
        self.verify(dst, "standard", good=False)
        (dst / "images" / (DESKTOP + ".sha256")).unlink()
        self.verify(dst, "desktop", good=False)
        dst = self.download("repo")
        (dst / "repo" / "private.sec").write_bytes(b"generated sentinel not a key")
        self.verify(dst, "repo", good=False)
        dst = self.download("standard")
        (dst / "keys").mkdir()
        self.verify(dst, "standard", good=False)

    def test_same_size_corruption_and_manifest_identity_refused(self):
        self.create()
        dst = self.download("desktop")
        f = dst / "images" / DESKTOP
        data = bytearray(f.read_bytes()); data[0] ^= 1; f.write_bytes(data)
        self.verify(dst, "desktop", good=False)
        dst = self.download("repo")
        f = dst / "repo" / "bc-1.0-1.x86_64.qpk"
        data = bytearray(f.read_bytes()); data[-1] ^= 1; f.write_bytes(data)
        self.verify(dst, "repo", good=False)
        dst = self.download("standard")
        self.verify(dst, "standard", expected="0" * 64, good=False)
        wrong = list(IDENTITY); wrong[wrong.index("--attempt") + 1] = "3"
        self.verify(dst, "standard", identity=wrong, good=False)
        wrong = list(IDENTITY); wrong[wrong.index("--commit") + 1] = "f" * 40
        self.verify(dst, "standard", identity=wrong, good=False)

    def test_symlinks_and_nonregular_files_refused(self):
        self.create()
        dst = self.download("desktop")
        f = dst / "images" / DESKTOP; f.unlink(); f.symlink_to(self.build / "images" / DESKTOP)
        self.verify(dst, "desktop", good=False)
        dst = self.download("repo")
        shutil.rmtree(dst / "repo"); (dst / "repo").symlink_to(self.build / "repo", target_is_directory=True)
        self.verify(dst, "repo", good=False)
        dst = self.download("standard")
        (dst / MANIFEST).unlink(); (dst / MANIFEST).symlink_to(self.build / MANIFEST)
        self.verify(dst, "standard", good=False)
        dst = self.download("desktop", "real-root")
        alias = self.tmp / "symlink-root"; alias.symlink_to(dst, target_is_directory=True)
        self.verify(alias, "desktop", good=False)

    def test_malicious_manifest_paths_and_duplicates_refused_even_with_matching_digest(self):
        self.create()
        for path in ("../keys/andesite.sec", "repo/../keys/andesite.sec", "/tmp/foo.qpk", "repo/subdir/foo.qpk", "repo/foo\\bar.qpk", "repo/.hidden.qpk"):
            with self.subTest(path=path):
                dst = self.download("desktop", "bad-" + sha(path.encode())[:8])
                m = dict(self.manifest); m["files"] = dict(m["files"])
                m["files"][path] = {"size": 1, "sha256": "f" * 64}
                dump(dst / MANIFEST, m)
                self.verify(dst, "desktop", good=False, expected=sha((dst / MANIFEST).read_bytes()))
        dst = self.download("desktop", "duplicate")
        f = dst / MANIFEST; f.write_bytes(f.read_bytes().replace(b'"schema":1', b'"schema":1,"schema":1'))
        self.verify(dst, "desktop", good=False, expected=sha(f.read_bytes()))

    def test_create_checks_sidecar_and_index(self):
        file = self.build / "images" / (DESKTOP + ".sha256")
        good = file.read_bytes(); file.write_bytes(b"0" * 64 + b"  " + DESKTOP.encode() + b"\n")
        self.create(good=False); file.write_bytes(good)
        archive = self.build / "repo" / "bc-1.0-1.x86_64.qpk"
        data = archive.read_bytes(); archive.write_bytes(b"x" * len(data))
        self.create(good=False); archive.write_bytes(data)
        archive.unlink(); self.create(good=False); archive.write_bytes(data)
        sig = self.build / "repo" / "andesite.db.sig"; good = sig.read_bytes(); sig.write_bytes(b"")
        self.create(good=False); sig.write_bytes(good)
        extra = self.build / "images" / "extra.iso"; extra.write_bytes(b"extra")
        self.create(good=False); extra.unlink()
        another = self.build / "repo" / "bad name.qpk"; another.write_bytes(b"bad")
        self.create(good=False); another.unlink()
        self.create()
        self.create(good=False)  # never overwrite a previous manifest

    def test_preflight_missing_duplicate_or_malformed_ids_and_future_attempt(self):
        self.create()
        self.run_helper("check-producer", *self.binding, "--boot-attempt", "3")
        for flag, value in (("--desktop-id", ""), ("--repo-id", "100"), ("--repo-id", "1,2"),
                            ("--repo-id", "0"), ("--standard-digest", "bad"), ("--manifest-sha256", "")):
            with self.subTest(flag=flag, value=value):
                bad = list(self.binding); bad[bad.index(flag) + 1] = value
                self.run_helper("check-producer", *bad, "--boot-attempt", "3", good=False)
        self.run_helper("check-producer", *self.binding, "--boot-attempt", "1", good=False)

    def test_mixed_boot_attempts_same_assembly_pass_and_seal(self):
        self.create()
        d = self.make_receipt("desktop", "2")
        s = self.make_receipt("standard", "3")
        v = self.provenance(d, s)
        obj = json.loads(v.read_text())
        self.assertEqual(obj["producer_attempt"], "2")
        self.assertEqual(obj["verification_attempt"], "3")
        self.assertEqual(obj["receipts"]["desktop"]["boot_attempt"], "2")
        self.assertEqual(obj["receipts"]["standard"]["boot_attempt"], "3")
        self.assertEqual(obj["artifacts"]["desktop"]["sha256"], "b" * 64)
        mark = self.tmp / "complete.json"
        self.run_helper("seal", "--verification", v, "--verification-sha256", sha(v.read_bytes()), "--images-id", "200", "--images-digest", "e" * 64,
                        "--repo-id", "201", "--repo-digest", "f" * 64, "--output", mark)
        marker = json.loads(mark.read_text())
        self.assertEqual(marker["verification_sha256"], sha(v.read_bytes()))
        self.assertEqual(marker["verified_artifacts"]["repo"]["id"], "201")
        self.run_helper("seal", "--verification", v, "--verification-sha256", "0" * 64,
                        "--images-id", "200", "--images-digest", "e" * 64,
                        "--repo-id", "201", "--repo-digest", "f" * 64,
                        "--output", self.tmp / "mismatch-marker.json", good=False)
        self.assertFalse((self.tmp / "mismatch-marker.json").exists())
        self.run_helper("seal", "--verification", v, "--verification-sha256", sha(v.read_bytes()), "--images-id", "100", "--images-digest", "e" * 64,
                        "--repo-id", "201", "--repo-digest", "f" * 64, "--output", self.tmp / "bad-marker.json", good=False)

    def test_wrong_receipt_profile_identity_result_or_attempt_refused(self):
        self.create()
        d = self.make_receipt("desktop", "2")
        s = self.make_receipt("standard", "3")
        self.provenance(d, d, name="same-profile.json", good=False)
        self.provenance(d, s, attempt="2", name="future-receipt.json", good=False)
        self.make_receipt("standard", "1", name="too-early.json", good=False)
        bad = list(self.binding); bad[bad.index("--attempt") + 1] = "3"
        later = self.make_receipt("standard", "3", name="different-assembly.json", binding=bad)
        self.provenance(d, later, name="wrong-assembly.json", good=False)
        for field, value in (("result", "failure"), ("manifest_sha256", "0" * 64), ("commit", "f" * 40)):
            with self.subTest(field=field):
                obj = json.loads(s.read_text()); obj[field] = value
                path = self.tmp / f"bad-{field}.json"; dump(path, obj)
                self.provenance(d, path, name=f"reject-{field}.json", good=False)
        obj = json.loads(s.read_text()); obj["artifacts"]["repo"]["id"] = "999"
        path = self.tmp / "wrong-repo.json"; dump(path, obj)
        self.provenance(d, path, name="reject-repo.json", good=False)
        v = self.provenance(d, s, name="valid.json")
        obj = json.loads(v.read_text()); obj["receipts"]["standard"]["result"] = "failure"; dump(v, obj)
        self.run_helper("seal", "--verification", v, "--verification-sha256", sha(v.read_bytes()), "--images-id", "200", "--images-digest", "e" * 64,
                        "--repo-id", "201", "--repo-digest", "f" * 64, "--output", self.tmp / "no-seal.json", good=False)


if __name__ == "__main__":
    unittest.main()
