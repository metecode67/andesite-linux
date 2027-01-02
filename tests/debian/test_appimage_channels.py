"""AppImage update channel selection with generated JSON, no network or app launch."""
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/debian"))
# No actual user data directories are needed even when the module is imported.
with tempfile.TemporaryDirectory() as scratch:
    with mock.patch.dict(os.environ, {"XDG_DATA_HOME": scratch, "XDG_CACHE_HOME": scratch}):
        import appimage

BASE = "https://api.github.com/repos/example/chart/releases"
ASSET_BASE = "https://github.com/example/chart/releases/download/"
CURRENT = "c" * 64


def asset(tag, digest="a" * 64):
    name = f"Chart-{tag}-x86_64.AppImage"
    return dict(name=name, digest="sha256:" + digest, browser_download_url=ASSET_BASE + tag + "/" + name, size=123)


def release(tag, prerelease=False, draft=False, assets=None):
    return dict(tag_name=tag, prerelease=prerelease, draft=draft,
                assets=[asset(tag)] if assets is None else assets)


class AppImageChannels(unittest.TestCase):
    def info(self, tag):
        return dict(update=f"gh-releases-zsync|example|chart|{tag}|Chart-*-x86_64.AppImage.zsync", sha256=CURRENT)

    def lookup(self, tag, listing, direct=None):
        # Generate both responses for the exact request path. The old code
        # erroneously asks for /latest on both prerelease-aware channels.
        direct = release("stable") if direct is None else direct
        def respond(request, timeout):
            self.assertEqual(timeout, 30)
            self.assertEqual(request.get_header("Accept"), "application/vnd.github+json")
            if request.full_url == BASE + "?per_page=100":
                data = listing
            elif request.full_url == BASE + "/latest" or request.full_url == BASE + "/tags/" + tag:
                data = direct
            else:
                self.fail("unexpected fixture request")
            return io.BytesIO(data if isinstance(data, bytes) else json.dumps(data).encode())
        return mock.patch.object(appimage, "urlopen", side_effect=respond)

    def expected(self, tag, digest="a" * 64):
        a = asset(tag, digest)
        return a["browser_download_url"], digest, a["name"], a["size"]

    def test_latest_and_named_tags_keep_direct_queries(self):
        for tag, suffix in (("latest", "/latest"), ("continuous", "/tags/continuous")):
            with self.subTest(tag=tag), self.lookup(tag, [], release(tag)) as opener:
                self.assertEqual(appimage.newer(self.info(tag)), self.expected(tag))
                opener.assert_called_once()
                self.assertEqual(opener.call_args.args[0].full_url, BASE + suffix)

    def test_latest_pre_ignores_stable_and_draft(self):
        rows = [release("draft", prerelease=True, draft=True), release("stable"),
                release("beta", prerelease=True), release("older-beta", prerelease=True)]
        with self.lookup("latest-pre", rows) as opener:
            self.assertEqual(appimage.newer(self.info("latest-pre")), self.expected("beta"))
            opener.assert_called_once()
            self.assertEqual(opener.call_args.args[0].full_url, BASE + "?per_page=100")

    def test_latest_all_uses_first_public_release(self):
        for first, other in ((release("beta", prerelease=True), release("stable")),
                             (release("stable"), release("beta", prerelease=True))):
            with self.subTest(tag=first["tag_name"]), self.lookup("latest-all", [release("draft", draft=True), first, other]) as opener:
                self.assertEqual(appimage.newer(self.info("latest-all")), self.expected(first["tag_name"]))
                opener.assert_called_once()
                self.assertEqual(opener.call_args.args[0].full_url, BASE + "?per_page=100")

    def test_no_eligible_release_never_switches_channel(self):
        for tag, rows in (("latest-pre", []), ("latest-pre", [release("stable")]),
                          ("latest-pre", [release("draft", prerelease=True, draft=True)]),
                          ("latest-all", [release("draft", draft=True)])):
            with self.subTest(tag=tag, rows=len(rows)), self.lookup(tag, rows) as opener:
                with self.assertRaisesRegex(ValueError, "no matching release on its first page"):
                    appimage.newer(self.info(tag))
                opener.assert_called_once()

    def test_no_older_release_fallback_when_selected_asset_missing(self):
        for assets in ([], [dict(name="notes.txt")], [asset("beta", "bad")]):
            rows = [release("beta", prerelease=True, assets=assets), release("older-beta", prerelease=True)]
            with self.subTest(assets=assets), self.lookup("latest-pre", rows) as opener:
                with self.assertRaisesRegex(ValueError, "no AppImage for this computer"):
                    appimage.newer(self.info("latest-pre"))
                opener.assert_called_once()

    def test_matching_digest_is_current_without_older_fallback(self):
        rows = [release("beta", prerelease=True, assets=[asset("beta", CURRENT)]),
                release("older-beta", prerelease=True)]
        with self.lookup("latest-pre", rows) as opener:
            self.assertIsNone(appimage.newer(self.info("latest-pre")))
            opener.assert_called_once()

    def test_list_shape_flags_and_response_bounds_fail_closed(self):
        malformed = [{}, ["not a release"], [{"prerelease": True}],
                     [release("beta", prerelease=True) | {"draft": "false"}],
                     [release("beta", prerelease=True) | {"prerelease": 1}],
                     [release("beta", prerelease=True) | {"assets": None}],
                     [release("beta", prerelease=True)] * 101]
        for rows in malformed:
            with self.subTest(kind=type(rows).__name__, size=len(rows)), self.lookup("latest-pre", rows) as opener:
                with self.assertRaisesRegex(ValueError, "unexpected release information"):
                    appimage.newer(self.info("latest-pre"))
                opener.assert_called_once()
        # A valid JSON prefix followed by excess padding must not be accepted.
        raw = json.dumps([release("beta", prerelease=True)]).encode()
        raw += b" " * ((8 << 20) + 1 - len(raw))
        with self.lookup("latest-pre", raw) as opener:
            with self.assertRaisesRegex(ValueError, "too large"):
                appimage.newer(self.info("latest-pre"))
            opener.assert_called_once()

    def test_unsupported_metadata_still_does_not_request(self):
        with mock.patch.object(appimage, "urlopen") as opener:
            with self.assertRaisesRegex(ValueError, "does not say where"):
                appimage.newer(dict(update="zsync|https://example.invalid/Chart.zsync", sha256=CURRENT))
            opener.assert_not_called()


if __name__ == "__main__":
    unittest.main()
