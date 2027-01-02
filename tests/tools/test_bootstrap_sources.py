#!/usr/bin/env python3
"""Check that bootstrap/sources.list pins every source the bootstrap scripts use."""
import re
import sys
import unittest
from pathlib import Path
from urllib.parse import urlsplit


TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402
BOOTSTRAP = TOP / "bootstrap"
SCRIPTS = ("common.sh", "stage0.sh", "stage1.sh")
HELPER_SOURCES = {"gcc", "gmp", "mpfr", "mpc", "musl"}


def parse_sources(text):
    """Parse sources.list into {filename: (url, sha256)}, rejecting bad pins."""
    entries = {}
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) != 3:
            raise ValueError(f"line {lineno}: expected '<file> <url> <sha256>'")
        filename, url, digest = parts
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]*", filename):
            raise ValueError(f"line {lineno}: malformed source filename {filename!r}")
        if filename in entries:
            raise ValueError(f"line {lineno}: duplicate filename {filename}")
        parsed = urlsplit(url)
        if parsed.scheme != "https" or not parsed.netloc:
            raise ValueError(f"line {lineno}: source URL is not HTTPS: {url}")
        if not re.fullmatch(r"[0-9a-fA-F]{64}", digest):
            raise ValueError(f"line {lineno}: sha256 is not 64 hex digits: {digest}")
        entries[filename] = (url, digest)
    if not entries:
        raise ValueError("sources.list has no source entries")
    return entries


def strip_comments(text):
    lines = []
    for line in text.splitlines():
        # Bootstrap scripts only use '#' for comments (apart from C heredocs).
        lines.append(line.split("#", 1)[0])
    return "\n".join(lines)


def source_names(scripts):
    """Extract every source name used by unpack/cross/native and helpers."""
    names = set()
    for text in scripts.values():
        code = strip_comments(text)
        names.update(re.findall(
            r"(?<![\w-])(?:unpack|cross|native)\s+([A-Za-z0-9][A-Za-z0-9._+-]*)",
            code))
        for match in re.finditer(
                r"\bfor\s+(\w+)\s+in\s+([^;\n]+);\s*do\b(.*?)\bdone\b", code, re.S):
            var, words, body = match.groups()
            if re.search(rf"\bunpack\s+\$\{{?{re.escape(var)}\}}?", body):
                names.update(w for w in words.split() if re.fullmatch(r"[A-Za-z0-9._+-]+", w))
    return names


def check_bootstrap(sources_text, scripts):
    entries = parse_sources(sources_text)
    names = source_names(scripts)
    missing = []
    for name in sorted(names):
        pattern = re.compile(rf"^{re.escape(name)}-[0-9]")
        if not any(pattern.match(filename) for filename in entries):
            missing.append(name)
    if missing:
        raise ValueError("sources.list has no entry for: " + ", ".join(missing))
    return entries, names


class BootstrapSources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sources_text = (BOOTSTRAP / "sources.list").read_text()
        cls.scripts = {name: (BOOTSTRAP / name).read_text() for name in SCRIPTS}

    def test_real_sources_list_covers_bootstrap_scripts(self):
        entries, names = check_bootstrap(self.sources_text, self.scripts)
        self.assertTrue(HELPER_SOURCES <= names, f"helper sources missing: {HELPER_SOURCES - names}")
        self.assertTrue({"linux", "binutils", "bash", "coreutils", "perl", "pkgconf"} <= names)
        self.assertGreater(len(entries), len(names))

    def test_shared_package_pins_match_recipes(self):
        entries, names = check_bootstrap(self.sources_text, self.scripts)
        mismatches = []
        for name in sorted(names):
            if not (TOP / "packages" / name / "recipe.sh").is_file():
                continue
            expected = None
            for filename, url, digest in andesite.Recipe(name).source_list():
                if url is not None and re.match(rf"^{re.escape(name)}-[0-9]", filename):
                    expected = (filename, url, digest)
                    break
            if expected is None:
                continue
            actual = [(filename, url, digest)
                      for filename, (url, digest) in entries.items()
                      if re.match(rf"^{re.escape(name)}-[0-9]", filename)]
            if len(actual) != 1:
                mismatches.append(f"{name}: expected one source entry, found {len(actual)}")
            elif actual[0] != expected:
                mismatch = actual[0]
                mismatches.append(
                    f"{name}: bootstrap {mismatch[0]} ({mismatch[2]}) != "
                    f"package {expected[0]} ({expected[2]})")
        self.assertEqual(mismatches, [])

    def test_extracts_call_forms_and_helper_sources(self):
        scripts = {
            "common.sh": """
unpack_gcc() {
    unpack gcc
    for lib in gmp mpfr mpc; do
        unpack $lib
    done
}
unpack_musl() { unpack musl; }
# unpack commented-out
""",
            "stage0.sh": "unpack linux\n",
            "stage1.sh": """
cross bash --without-bash-malloc
native perl './Configure'
step coreutils cross coreutils --enable
# native ignored
""",
        }
        self.assertEqual(
            source_names(scripts),
            {"gcc", "gmp", "mpfr", "mpc", "musl", "linux", "bash", "perl", "coreutils"})

    def test_rejects_malformed_lines(self):
        sha = "a" * 64
        good = f"foo-1.0.tar.xz https://example.invalid/foo-1.0.tar.xz {sha}\n"
        self.assertEqual(parse_sources("# comment\n\n" + good),
                         {"foo-1.0.tar.xz": ("https://example.invalid/foo-1.0.tar.xz", sha)})
        bad_lines = (
            f"foo-1.0.tar.xz https://example.invalid/foo-1.0.tar.xz\n",
            f"foo-1.0.tar.xz https://example.invalid/foo-1.0.tar.xz {sha} extra\n",
            f"dir/foo-1.0.tar.xz https://example.invalid/foo-1.0.tar.xz {sha}\n",
            f"https://example.invalid/foo-1.0.tar.xz {sha}\n",
        )
        for line in bad_lines:
            with self.subTest(line=line.rstrip()):
                with self.assertRaises(ValueError):
                    parse_sources(line)

    def test_rejects_non_https_urls(self):
        sha = "a" * 64
        for url in ("http://example.invalid/foo-1.0.tar.xz",
                    "ftp://example.invalid/foo-1.0.tar.xz",
                    "file:///tmp/foo-1.0.tar.xz",
                    "https:///foo-1.0.tar.xz"):
            with self.subTest(url=url):
                with self.assertRaises(ValueError):
                    parse_sources(f"foo-1.0.tar.xz {url} {sha}\n")

    def test_rejects_duplicate_filenames(self):
        sha = "a" * 64
        text = (f"foo-1.0.tar.xz https://example.invalid/foo-1.0.tar.xz {sha}\n"
                f"foo-1.0.tar.xz https://example.invalid/other.tar.xz {sha}\n")
        with self.assertRaisesRegex(ValueError, "duplicate filename"):
            parse_sources(text)

    def test_rejects_bad_sha256(self):
        bad_digests = ("a" * 63, "a" * 65, "g" * 64, "A" * 63 + "z", "")
        for digest in bad_digests:
            with self.subTest(digest=digest):
                line = f"foo-1.0.tar.xz https://example.invalid/foo-1.0.tar.xz {digest}\n"
                with self.assertRaises(ValueError):
                    parse_sources(line)

    def test_mutations_of_real_sources_fail(self):
        lines = self.sources_text.splitlines()
        first = next(i for i, line in enumerate(lines)
                     if line.strip() and not line.lstrip().startswith("#"))
        fields = lines[first].split()

        malformed = list(lines)
        malformed[first] = f"{fields[0]} {fields[1]}"
        with self.assertRaises(ValueError):
            check_bootstrap("\n".join(malformed), self.scripts)

        duplicate = list(lines)
        duplicate.append(lines[first])
        with self.assertRaisesRegex(ValueError, "duplicate filename"):
            check_bootstrap("\n".join(duplicate), self.scripts)

        for name in ("gmp", "linux", "bash", "perl"):
            with self.subTest(missing=name):
                reduced = [line for line in lines
                           if not re.match(rf"^{re.escape(name)}-[0-9]", line)]
                self.assertEqual(len(reduced), len(lines) - 1)
                with self.assertRaisesRegex(ValueError, rf"no entry for: .*\b{name}\b"):
                    check_bootstrap("\n".join(reduced), self.scripts)


if __name__ == "__main__":
    unittest.main()
