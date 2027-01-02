"""Check that direct third-party tracking beacons match browser block rules."""
from pathlib import Path
import json
import re
import unittest
from urllib.parse import urlsplit


TOP = Path(__file__).resolve().parents[2]
FILTERS = TOP / "src/shell/browser/filters.json"


def load_rules():
    return json.loads(FILTERS.read_text())


def third_party(url, top_url):
    host = (urlsplit(url).hostname or "").lower()
    top = (urlsplit(top_url).hostname or "").lower()
    return not (host == top or host.endswith("." + top))


def blocked(rules, url, top_url, resource_type):
    """Evaluate the content-blocker triggers that can match this request.

    WebKit compiles these url-filters as regular expressions; load-type and
    resource-type restrict which requests a rule applies to. CSS and ignore
    rules do not stop the request itself.
    """
    outer = third_party(url, top_url)
    for rule in rules:
        action = rule.get("action") or {}
        if action.get("type") != "block":
            continue
        trigger = rule.get("trigger") or {}
        load_types = trigger.get("load-type")
        if load_types is not None:
            if outer and "third-party" not in load_types:
                continue
            if not outer and "first-party" not in load_types:
                continue
        resource_types = trigger.get("resource-type")
        if resource_types is not None and resource_type not in resource_types:
            continue
        pattern = trigger.get("url-filter")
        if isinstance(pattern, str) and re.search(pattern, url, re.IGNORECASE):
            return True
    return False


class BrowserTrackerRules(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rules = load_rules()

    def test_meta_pixel_beacons_are_blocked_third_party(self):
        top = "https://news.example/article"
        for url in (
            "https://www.facebook.com/tr?id=12345&ev=PageView&noscript=1",
            "https://facebook.com/tr?id=1",
            "https://web.facebook.com/tr/",
        ):
            with self.subTest(url=url):
                self.assertTrue(blocked(self.rules, url, top, "image"),
                                "third-party Meta Pixel beacon is not blocked")

    def test_google_ads_conversion_beacons_are_blocked_third_party(self):
        top = "https://news.example/article"
        for url in (
            "https://www.google.com/pagead/1p-user-list/123456/?value=1",
            "https://google.com/pagead/conversion/123456/?label=abc",
        ):
            with self.subTest(url=url):
                for resource_type in ("image", "other"):
                    self.assertTrue(blocked(self.rules, url, top, resource_type),
                                    f"third-party Google Ads {resource_type} beacon is not blocked")

    def test_first_party_and_ordinary_requests_are_not_blocked(self):
        self.assertFalse(blocked(self.rules,
                                 "https://www.facebook.com/tr?id=1",
                                 "https://www.facebook.com/",
                                 "image"),
                         "first-party facebook.com traffic must stay allowed")
        self.assertFalse(blocked(self.rules,
                                 "https://www.google.com/pagead/1p-user-list/1/",
                                 "https://www.google.com/",
                                 "image"),
                         "first-party google.com traffic must stay allowed")
        self.assertFalse(blocked(self.rules,
                                 "https://news.example/tracker.js",
                                 "https://news.example/article",
                                 "script"),
                         "ordinary first-party content must stay allowed")
        self.assertFalse(blocked(self.rules,
                                 "https://cdn.example/image.png",
                                 "https://news.example/article",
                                 "image"),
                         "ordinary third-party content must stay allowed")


if __name__ == "__main__":
    unittest.main()
