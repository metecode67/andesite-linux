"""Exercise real tools/fetch and curl against a disposable local HTTP mirror."""
from hashlib import sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import os
from pathlib import Path
import subprocess
import tarfile
import sys
import tempfile
from threading import Thread
import time
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402
SOURCE = "archive.tar.gz"
GOOD = b"expected source archive"
TRICKLE = 0.06  # 23 bytes take 1.4 s: long enough for curl's 1 s speed-time to trigger


class FetchTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.responses = {"/upstream/" + SOURCE: GOOD, "/mirror/" + SOURCE: GOOD}
        self.requests, self.slow = [], set()
        test = self

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                test.requests.append(self.path)
                if self.path not in test.responses:
                    self.send_error(404)
                    return
                payload = test.responses[self.path]
                self.send_response(200)
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                try:
                    for i in range(0, len(payload), 1 if self.path in test.slow else 1 << 20):
                        self.wfile.write(payload[i:i + (1 if self.path in test.slow else 1 << 20)])
                        self.wfile.flush()
                        if self.path in test.slow:
                            time.sleep(TRICKLE)
                except OSError:
                    pass  # the client gave up

            def log_message(self, *args):
                pass

        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        thread = Thread(target=server.serve_forever, kwargs={"poll_interval": 0.01}, daemon=True)
        thread.start()
        self.addCleanup(server.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(server.shutdown)
        url = f"http://127.0.0.1:{server.server_port}"
        recipe = self.path / "recipes/package/recipe.sh"
        recipe.parent.mkdir(parents=True)
        self.recipe = recipe
        recipe.write_text(f"""name=package
version=1
release=1
sources=("{url}/upstream/{SOURCE}")
sha256=("{sha256(GOOD).hexdigest()}")
""")
        self.env = dict(os.environ, ANDESITE_BUILD=str(self.path / "build"),
                        ANDESITE_PACKAGES=str(recipe.parent.parent),
                        ANDESITE_SOURCE_MIRROR=url + "/mirror",
                        NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
        self.dest = self.path / "build/sources" / SOURCE
        self.mismatch = self.dest.with_name(SOURCE + ".mismatch")

    def fetch(self, *args, timeout=20):
        return subprocess.run([TOP / "tools/fetch", *args, "package"], env=self.env,
                              capture_output=True, text=True, timeout=timeout)

    def rename_source(self, alias):
        self.recipe.write_text(self.recipe.read_text().replace('sources=("', f'sources=("{alias}::'))

    def test_primary_success_stops_and_cached_fetch_does_not_download(self):
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE])
        self.assertEqual(self.dest.read_bytes(), GOOD)
        self.assertEqual(self.fetch().returncode, 0)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE])

    def test_mirror_recovers_from_wrong_upstream_bytes(self):
        self.responses["/upstream/" + SOURCE] = b"unexpected upstream bytes"
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/" + SOURCE])
        self.assertEqual(self.dest.read_bytes(), GOOD)
        self.assertEqual(self.mismatch.read_bytes(), b"unexpected upstream bytes")
        self.assertFalse(list(self.dest.parent.glob("*.part")))

    def test_all_candidates_wrong_leave_no_usable_archive(self):
        self.responses["/upstream/" + SOURCE] = b"wrong upstream"
        self.responses["/mirror/" + SOURCE] = b"wrong mirror"
        result = self.fetch()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("sha256 mismatch", result.stderr)
        self.assertIn(sha256(GOOD).hexdigest(), result.stderr)
        self.assertIn(sha256(b"wrong mirror").hexdigest(), result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/" + SOURCE])
        self.assertFalse(self.dest.exists())
        self.assertEqual(self.mismatch.read_bytes(), b"wrong mirror")
        self.assertFalse(list(self.dest.parent.glob("*.part")))

    def test_mirror_recovers_from_http_failure(self):
        del self.responses["/upstream/" + SOURCE]
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/" + SOURCE])
        self.assertEqual(self.dest.read_bytes(), GOOD)
        self.assertFalse(self.mismatch.exists())

    def test_mirror_uses_recipe_cache_filename_for_renamed_sources(self):
        alias = "package+1.tar.gz"
        self.rename_source(alias)
        self.responses = {"/mirror/package%2B1.tar.gz": GOOD}
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/package%2B1.tar.gz"])
        self.assertEqual(self.dest.with_name(alias).read_bytes(), GOOD)

    def test_legacy_upstream_basename_mirror_still_works_for_renamed_sources(self):
        alias = "package-1.tar.gz"
        self.rename_source(alias)
        del self.responses["/upstream/" + SOURCE]
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/" + alias, "/mirror/" + SOURCE])
        self.assertEqual(self.dest.with_name(alias).read_bytes(), GOOD)

    def test_hash_mode_does_not_pin_an_unrelated_legacy_basename(self):
        alias = "package-1.tar.gz"
        self.rename_source(alias)
        self.responses = {"/mirror/" + SOURCE: b"another project, same upstream basename"}
        result = self.fetch("--hash")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/" + alias])
        self.assertFalse(self.dest.with_name(alias).exists())

    def test_query_string_is_not_part_of_the_mirror_filename(self):
        self.recipe.write_text(self.recipe.read_text().replace(SOURCE, SOURCE + "?download=1"))
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE + "?download=1", "/mirror/" + SOURCE])
        self.assertEqual(self.dest.read_bytes(), GOOD)

    def download(self):
        quick = ("--connect-timeout", "10", "--speed-limit", "250000", "--speed-time", "1")
        url = self.env["ANDESITE_SOURCE_MIRROR"].removesuffix("/mirror") + "/upstream/" + SOURCE
        self.dest.parent.mkdir(parents=True)
        with mock.patch.dict(os.environ, self.env), mock.patch.object(andesite, "QUICK", quick):
            return andesite.download(url, self.dest, sha256(GOOD).hexdigest())

    def test_slow_server_does_not_hold_up_the_build(self):
        self.slow.add("/upstream/" + SOURCE)
        self.download()
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/" + SOURCE])
        self.assertEqual(self.dest.read_bytes(), GOOD)

    def test_slow_server_is_used_when_no_other_has_the_file(self):
        self.slow.add("/upstream/" + SOURCE)
        del self.responses["/mirror/" + SOURCE]
        self.download()
        self.assertEqual(self.requests, ["/upstream/" + SOURCE, "/mirror/" + SOURCE, "/upstream/" + SOURCE])
        self.assertEqual(self.dest.read_bytes(), GOOD)

    def test_fallbacks_need_a_pin_for_servers_of_others(self):
        gnu = andesite.candidate_urls("https://mirrors.kernel.org/gnu/a/a-1.tar.xz", "a-1.tar.xz", pinned=True)
        self.assertEqual(gnu[1:], ["https://ftp.gnu.org/gnu/a/a-1.tar.xz", andesite.ALPINE + "a-1.tar.xz"])
        url = "https://example.org/v1.tar.gz"
        self.assertEqual(andesite.candidate_urls(url, "b-1.tar.gz", pinned=True), [url, andesite.ALPINE + "b-1.tar.gz"])
        self.assertEqual(andesite.candidate_urls(url, "b-1.tar.gz", pinned=False), [url])
        # What was configured, or is from the project itself, goes before the archive of others.
        with mock.patch.dict(os.environ, ANDESITE_SOURCE_MIRROR="https://mirror.invalid"):
            self.assertEqual(andesite.candidate_urls(url, "b-1.tar.gz", pinned=True)[-1], andesite.ALPINE + "b-1.tar.gz")

    def test_cache_mismatch_replaced_and_preserved_for_diagnosis(self):
        self.dest.parent.mkdir(parents=True)
        self.dest.write_bytes(b"bad cache")
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE])
        self.assertEqual(self.dest.read_bytes(), GOOD)
        self.assertEqual(self.mismatch.read_bytes(), b"bad cache")

    def test_cached_pipe_does_not_wait_for_a_writer(self):
        self.dest.parent.mkdir(parents=True)
        pipe = self.path / "pipe"
        os.mkfifo(pipe)
        self.dest.symlink_to(pipe)
        result = self.fetch("--hash", timeout=5)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(f"{self.dest}: not a regular file", result.stderr)
        self.assertTrue(self.dest.is_symlink())
        self.assertTrue(pipe.is_fifo())
        self.assertFalse(self.requests)

    def test_cache_directory_is_never_quarantined_or_replaced(self):
        self.dest.mkdir(parents=True)
        keep = self.dest / "notes"
        keep.write_text("local files")
        for prefix in ("", "content:"):
            with self.subTest(prefix=prefix):
                self.pin(prefix + sha256(GOOD).hexdigest())
                result = self.fetch()
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn(f"{self.dest}: not a regular file", result.stderr)
                self.assertNotIn("Traceback", result.stderr)
                self.assertEqual(keep.read_text(), "local files")
                self.assertFalse(self.mismatch.exists())
                self.assertFalse(self.requests)

    def archive(self, kind, top, files, mode=0o644):
        out = io.BytesIO()
        with tarfile.open(fileobj=out, mode="w:" + kind) as t:
            for name, data in files:
                i = tarfile.TarInfo(f"{top}/{name}")
                i.size, i.mode = len(data), mode
                t.addfile(i, io.BytesIO(data))
        return out.getvalue()

    def pin(self, value):
        text = self.recipe.read_text()
        self.recipe.write_text(text[:text.index("sha256=(")] + f'sha256=("{value}")\n')

    def test_content_pin_accepts_repacking_and_nothing_else(self):
        files = [("a", b"one"), ("b/c", b"two")]
        self.recipe.write_text(self.recipe.read_text().replace("/upstream/", "/upstream/-/archive/"))
        at = "/upstream/-/archive/" + SOURCE
        self.responses[at] = self.archive("gz", "p-1", files)
        out = self.fetch("--hash").stdout
        self.assertRegex(out, r'sha256=\("content:[0-9a-f]{64}"\)')
        self.pin(out.split('"')[1])
        bad = {"/mirror/" + SOURCE: b"not an archive"}
        for data, good in ((self.archive("bz2", "p-1", files[::-1]), True),
                           (self.archive("gz", "p-1-0123abcd", files, 0o664), True),
                           (self.archive("gz", "p-1", [("a", b"one"), ("b/c", b"twO")]), False),
                           (self.archive("gz", "p-1", files + [("d", b"")]), False),
                           (self.archive("gz", "p-1", files + files[:1]), False),
                           (self.archive("gz", "p-1", files[:1]), False),
                           (self.archive("gz", "p-1", files, 0o755), False),
                           (self.archive("gz", "p-1", files)[:-20], False),
                           (b"", False)):
            self.dest.unlink(missing_ok=True)
            self.responses.update(bad, **{at: data})
            self.assertEqual(self.fetch().returncode == 0, good)
            self.assertEqual(self.dest.exists(), good)

    def test_hash_mode_does_not_require_an_existing_hash(self):
        data = b"new archive"
        self.responses["/upstream/" + SOURCE] = data
        result = self.fetch("--hash")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(sha256(data).hexdigest(), result.stdout)
        self.assertEqual(self.requests, ["/upstream/" + SOURCE])


class PipewireFallbackTests(unittest.TestCase):
    """Use the real fetch entry point but stand in for curl, with no network."""
    primary = ("https://gitlab.freedesktop.org/pipewire/pipewire/-/archive/"
               "1.6.12/pipewire-1.6.12.tar.gz")
    official = "https://github.com/PipeWire/pipewire/archive/refs/tags/1.6.12.tar.gz"
    configured = "https://mirror.invalid/pipewire-1.6.12.tar.gz"

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.requests = self.path / "requests"
        self.primary_file = self.path / "primary"
        self.official_file = self.path / "official"
        self.configured_file = self.path / "configured"
        self.good = self.archive("pipewire-1.6.12", b"pinned data")
        self.repacked = self.archive("pipewire-tag", b"pinned data")
        self.wrong = self.archive("pipewire-tag", b"other data")
        self.primary_file.write_bytes(self.good)
        self.official_file.write_bytes(self.repacked)
        pin = sha256(repr([("f", "file", sha256(b"pinned data").hexdigest())]).encode()).hexdigest()
        self.recipe = self.path / "packages/pipewire/recipe.sh"
        self.recipe.parent.mkdir(parents=True)
        self.recipe.write_text(f'name=pipewire\nversion=1.6.12\nrelease=2\n'
                               f'sources=("{self.primary}")\nsha256=("content:{pin}")\n')
        fake = self.path / "bin/curl"
        fake.parent.mkdir()
        fake.write_text(f"""#!/usr/bin/env python3
import pathlib, sys
root = pathlib.Path({str(self.path)!r})
url = sys.argv[-1]
with (root / "requests").open("a") as log:
    print(url, file=log)
names = {{{self.primary!r}: "primary", {self.official!r}: "official", {self.configured!r}: "configured"}}
source = root / names.get(url, "missing")
if not source.is_file():
    print("404", end="")
    sys.exit(22)
pathlib.Path(sys.argv[sys.argv.index("-o") + 1]).write_bytes(source.read_bytes())
print("200", end="")
""")
        fake.chmod(0o755)
        self.env = dict(os.environ, PATH=f"{fake.parent}:{os.environ['PATH']}",
                        ANDESITE_BUILD=str(self.path / "build"),
                        ANDESITE_PACKAGES=str(self.recipe.parent.parent))
        self.env.pop("ANDESITE_SOURCE_MIRROR", None)
        self.dest = self.path / "build/sources/pipewire-1.6.12.tar.gz"
        self.mismatch = self.dest.with_name(self.dest.name + ".mismatch")

    @staticmethod
    def archive(top, data):
        out = io.BytesIO()
        with tarfile.open(fileobj=out, mode="w:gz") as tar:
            member = tarfile.TarInfo(f"{top}/file")
            member.size, member.mode = len(data), 0o644
            tar.addfile(member, io.BytesIO(data))
        return out.getvalue()

    def fetch(self, *args):
        return subprocess.run([TOP / "tools/fetch", *args, "pipewire"], env=self.env,
                              capture_output=True, text=True, timeout=10)

    def assert_requests(self, *urls):
        self.assertEqual(self.requests.read_text().splitlines(), list(urls))
        self.assertFalse(list(self.dest.parent.glob("*.part")))

    def test_primary_success_and_cached_fetch_leave_mirror_unused(self):
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.dest.read_bytes(), self.good)
        self.assertEqual(self.fetch().returncode, 0)
        self.assert_requests(self.primary)

    def test_official_mirror_recovers_unreadable_primary(self):
        invalid = b"not an archive"
        self.primary_file.write_bytes(invalid)
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.dest.read_bytes(), self.repacked)
        self.assertEqual(self.mismatch.read_bytes(), invalid)
        self.assert_requests(self.primary, self.official)

    def test_official_mirror_recovers_http_failure(self):
        self.primary_file.unlink()
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.dest.read_bytes(), self.repacked)
        self.assertFalse(self.mismatch.exists())
        self.assert_requests(self.primary, self.official)

    def test_invalid_official_mirror_is_never_cached(self):
        self.primary_file.write_bytes(b"not an archive")
        self.official_file.write_bytes(self.wrong)
        result = self.fetch()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("sha256 mismatch", result.stderr)
        self.assertFalse(self.dest.exists())
        self.assertEqual(self.mismatch.read_bytes(), self.wrong)
        self.assert_requests(self.primary, self.official)

    def test_configured_mirror_retains_precedence(self):
        self.primary_file.unlink()
        self.configured_file.write_bytes(self.good)
        self.env["ANDESITE_SOURCE_MIRROR"] = "https://mirror.invalid"
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.dest.read_bytes(), self.good)
        self.assert_requests(self.primary, self.configured)

    def test_hash_mode_never_uses_unverified_official_fallback(self):
        self.primary_file.unlink()
        result = self.fetch("--hash")
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.dest.exists())
        self.assert_requests(self.primary)

    def test_nonmatching_archive_path_does_not_use_official_fallback(self):
        other = self.primary.replace("/archive/1.6.12/", "/archive/1.6.11/")
        self.recipe.write_text(self.recipe.read_text().replace(self.primary, other))
        result = self.fetch()
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.dest.exists())
        self.assert_requests(other)


if __name__ == "__main__":
    unittest.main()
