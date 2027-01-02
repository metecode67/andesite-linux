"""Validate the browser content-blocker rules without starting WebKit.

The optional last test compiles the rules with WebKit's own
WebKitUserContentFilterStore when the development package is installed.
"""
import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
FILTERS = TOP / "src/shell/browser/filters.json"

LOAD_TYPES = {"first-party", "third-party"}
RESOURCE_TYPES = {
    "document", "top-document", "child-document", "image", "style-sheet",
    "script", "font", "raw", "websocket", "fetch", "other", "svg-document",
    "media", "popup", "ping", "csp-report",
}
LOAD_CONTEXTS = {"top-frame", "child-frame"}
REQUEST_METHODS = {"get", "head", "options", "trace", "put", "delete", "post", "patch", "connect"}
ACTION_TYPES = {"block", "block-cookies", "css-display-none", "ignore-previous-rules", "make-https"}
TRIGGER_KEYS = {
    "url-filter", "url-filter-is-case-sensitive", "top-url-filter-is-case-sensitive",
    "frame-url-filter-is-case-sensitive", "resource-type", "load-type", "load-context",
    "request-method", "if-domain", "unless-domain", "if-top-url", "unless-top-url",
    "if-frame-url", "unless-frame-url",
}


def no_duplicate_keys(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key {key!r}")
        result[key] = value
    return result


def parse_filters(text):
    return json.loads(text, object_pairs_hook=no_duplicate_keys)


def validate_rules(document):
    errors = []
    if not isinstance(document, list) or not document:
        return ["top level must be a non-empty list of rules"]
    seen_filters = {}
    for index, rule in enumerate(document):
        where = f"rule {index}"
        if not isinstance(rule, dict):
            errors.append(f"{where}: must be an object")
            continue
        trigger = rule.get("trigger")
        action = rule.get("action")
        if not isinstance(trigger, dict):
            errors.append(f"{where}: missing trigger object")
            continue
        if not isinstance(action, dict):
            errors.append(f"{where}: missing action object")
            continue
        for key in sorted(set(trigger) - TRIGGER_KEYS):
            errors.append(f"{where}: unknown trigger field {key!r}")
        url_filter = trigger.get("url-filter")
        if not isinstance(url_filter, str) or not url_filter:
            errors.append(f"{where}: trigger url-filter must be a non-empty string")
        else:
            try:
                re.compile(url_filter)
            except re.error as e:
                errors.append(f"{where}: invalid url-filter {url_filter!r}: {e}")
            if url_filter in seen_filters:
                errors.append(f"{where}: duplicate url-filter also used by rule {seen_filters[url_filter]}")
            else:
                seen_filters[url_filter] = index
        for key, allowed, label in (
                ("load-type", LOAD_TYPES, "load-type"),
                ("resource-type", RESOURCE_TYPES, "resource-type"),
                ("load-context", LOAD_CONTEXTS, "load-context")):
            if key not in trigger:
                continue
            values = trigger[key]
            if not isinstance(values, list) or not values:
                errors.append(f"{where}: {key} must be a non-empty list")
                continue
            if any(not isinstance(v, str) for v in values):
                errors.append(f"{where}: {label} entries must be strings")
                continue
            if len(set(values)) != len(values):
                errors.append(f"{where}: duplicate {label} value in {values!r}")
            for value in values:
                if value not in allowed:
                    errors.append(f"{where}: invalid {label} {value!r}")
        if "request-method" in trigger:
            method = trigger["request-method"]
            if not isinstance(method, str) or method.lower() not in REQUEST_METHODS:
                errors.append(f"{where}: invalid request-method {method!r}")
        for key in ("url-filter-is-case-sensitive", "top-url-filter-is-case-sensitive",
                    "frame-url-filter-is-case-sensitive"):
            if key in trigger and not isinstance(trigger[key], bool):
                errors.append(f"{where}: {key} must be a boolean")
        for key in ("if-domain", "unless-domain", "if-top-url", "unless-top-url",
                    "if-frame-url", "unless-frame-url"):
            if key in trigger:
                values = trigger[key]
                if not isinstance(values, list) or not values or any(not isinstance(v, str) or not v for v in values):
                    errors.append(f"{where}: {key} must be a non-empty list of strings")
        action_type = action.get("type")
        if not isinstance(action_type, str) or action_type not in ACTION_TYPES:
            errors.append(f"{where}: invalid action type {action_type!r}")
            continue
        if action_type == "css-display-none":
            selector = action.get("selector")
            if not isinstance(selector, str) or not selector.strip():
                errors.append(f"{where}: css-display-none needs a non-empty selector")
            elif any(ord(ch) < 32 for ch in selector):
                errors.append(f"{where}: selector contains control characters")
        else:
            if "selector" in action:
                errors.append(f"{where}: selector is only valid for css-display-none, not {action_type!r}")
            if set(action) - {"type"}:
                errors.append(f"{where}: unexpected action fields {sorted(set(action) - {'type'})}")
    return errors


HARNESS = r'''
#include <webkit/webkit.h>
#include <glib.h>
#include <stdio.h>

static GMainLoop *loop;
static gboolean loaded;

static void saved(GObject *source, GAsyncResult *res, gpointer data)
{
  (void)data;
  GError *error = NULL;
  WebKitUserContentFilter *filter = webkit_user_content_filter_store_save_finish(
    WEBKIT_USER_CONTENT_FILTER_STORE(source), res, &error);
  if (!filter) {
    fprintf(stderr, "WebKit rejected the content filter: %s\n", error ? error->message : "unknown error");
    g_clear_error(&error);
  } else {
    loaded = TRUE;
    webkit_user_content_filter_unref(filter);
  }
  g_main_loop_quit(loop);
}

static gboolean timed_out(gpointer data)
{
  (void)data;
  fprintf(stderr, "WebKit content filter compilation timed out\n");
  g_main_loop_quit(loop);
  return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
  if (argc != 3)
    return 2;
  gchar *contents = NULL;
  gsize length = 0;
  GError *error = NULL;
  if (!g_file_get_contents(argv[1], &contents, &length, &error)) {
    fprintf(stderr, "%s\n", error->message);
    return 2;
  }
  GBytes *rules = g_bytes_new_take(contents, length);
  WebKitUserContentFilterStore *store = webkit_user_content_filter_store_new(argv[2]);
  loop = g_main_loop_new(NULL, FALSE);
  webkit_user_content_filter_store_save(store, "andesite", rules, NULL, saved, NULL);
  guint timeout = g_timeout_add_seconds(30, timed_out, NULL);
  g_main_loop_run(loop);
  g_source_remove(timeout);
  g_bytes_unref(rules);
  g_object_unref(store);
  g_main_loop_unref(loop);
  return loaded ? 0 : 1;
}
'''


class BrowserFilters(unittest.TestCase):
    def test_filters_file_is_valid(self):
        rules = parse_filters(FILTERS.read_text())
        self.assertGreater(len(rules), 0)
        errors = validate_rules(rules)
        self.assertEqual(errors, [], "\n".join(errors))

    def test_validation_rejects_malformed_rules(self):
        good = {
            "trigger": {"url-filter": r"^https?://example\.com[/:]", "load-type": ["third-party"]},
            "action": {"type": "block"},
        }
        cases = {
            "top-level object": {},
            "empty list": [],
            "missing trigger": [{"action": {"type": "block"}}],
            "missing action": [{"trigger": {"url-filter": "example"}}],
            "bad action type": [{**good, "action": {"type": "allow"}}],
            "missing selector": [{"trigger": {"url-filter": ".*"}, "action": {"type": "css-display-none"}}],
            "selector on block": [{**good, "action": {"type": "block", "selector": ".ad"}}],
            "bogus load-type": [{**good, "trigger": {"url-filter": "example", "load-type": ["fourth-party"]}}],
            "duplicate load-type": [{**good, "trigger": {"url-filter": "example", "load-type": ["third-party", "third-party"]}}],
            "bogus resource-type": [{**good, "trigger": {"url-filter": "example", "resource-type": ["video"]}}],
            "duplicate resource-type": [{**good, "trigger": {"url-filter": "example", "resource-type": ["script", "script"]}}],
            "invalid regex": [{**good, "trigger": {"url-filter": "(", "load-type": ["third-party"]}}],
            "duplicate url-filter": [good, good],
            "duplicate json key": None,
        }
        for name, document in cases.items():
            with self.subTest(name=name):
                if name == "duplicate json key":
                    with self.assertRaises(ValueError):
                        parse_filters('{"trigger": {"url-filter": "a", "url-filter": "b"}, "action": {"type": "block"}}')
                else:
                    self.assertTrue(validate_rules(document), f"{name} was accepted")

    def test_webkit_compiles_the_rules_when_available(self):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            self.skipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "webkitgtk-6.0"]).returncode:
            self.skipTest("needs webkitgtk-6.0 development files")
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "webkitgtk-6.0"], text=True))
        with tempfile.TemporaryDirectory(prefix="andesite-browser-filters.") as tmp:
            root = Path(tmp)
            source, binary, store = root / "harness.c", root / "harness", root / "store"
            source.write_text(HARNESS)
            build = subprocess.run(
                ["cc", "-O2", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary), *flags],
                text=True, capture_output=True, timeout=60)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(binary), str(FILTERS), str(store)],
                                 text=True, capture_output=True, timeout=40)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
