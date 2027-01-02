"""Exercise the Andesite fetch logo layout and terminal colour slots."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SCRIPT = TOP / "packages/andesite-fetch/andesite-fetch"
LOGO = TOP / "docs/logo/andesite.txt"

ANSI_RE = re.compile(r"\x1b\[[0-9;]*m")
SLOT_RE = re.compile(r"\$\{([^}]*)\}")

EXPECTED_LOGO = (
    "${1}           _____",
    "${1}          /     \\",
    "${1}          \\_____/  ${2} _____",
    "${3}   _____  ${4}|     |  ${2}/     \\",
    "${3}  /     \\ ${4}|     |  ${2}\\_____/",
    "${3}  \\_____/ ${4}|_____|  ${4}|     |",
    "${4}  |     | ${3}/     \\  ${4}|     |",
    "${4}  |     | ${3}\\_____/  ${4}|     |",
    "${4}  |_____| |     |  |_____|",
    "${4}          |_____|",
)
EXPECTED_PLAIN_WIDTHS = (16, 17, 25, 26, 26, 26, 26, 26, 26, 17)
EXPECTED_LOGO_WIDTH = 26
EXPECTED_FACT_COLUMN = 2 + EXPECTED_LOGO_WIDTH + 3
REQUIRED_FACTS = ("OS", "Kernel", "Uptime", "Packages", "Shell", "Desktop", "Terminal", "Memory", "Disk /")

RESET = "\x1b[0m"
XTERM_SLOTS = {
    1: "\x1b[38;5;208m",
    2: "\x1b[38;5;252m",
    3: "\x1b[38;5;248m",
    4: "\x1b[38;5;242m",
}
LINUX_SLOTS = {
    1: "\x1b[0;33m",
    2: "\x1b[0;37m",
    3: "\x1b[0;37m",
    4: "\x1b[0;1;30m",
}


def plain_line(line):
    return re.sub(r"\$\{[1-4]\}", "", line)


class AndesiteFetchLogo(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-fetch-logo.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        df = self.bin / "df"
        df.write_text("#!/bin/sh\n"
                      "printf '%s\\n' 'Filesystem 1024-blocks Used Available Capacity Mounted on' "
                      "'rootfs 10485760 5242880 5242880 50% /'\n")
        df.chmod(0o755)
        self.raw = LOGO.read_text().splitlines()
        self.plain = [plain_line(line) for line in self.raw]

    def environment(self, term, **overrides):
        env = {
            "PATH": f"{self.bin}:{os.environ.get('PATH', '/usr/bin:/bin')}",
            "HOME": str(self.root),
            "LC_ALL": "C",
            "LANG": "C",
            "USER": "tester",
            "SHELL": "/bin/bash",
            "XDG_CURRENT_DESKTOP": "Andesite",
            "XDG_SESSION_TYPE": "wayland",
            "ANDESITE_LOGO": str(LOGO),
            "TERM": term,
        }
        env.update(overrides)
        return env

    def render(self, *args, term="xterm", **env):
        result = subprocess.run(["bash", str(SCRIPT), *args], env=self.environment(term, **env),
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stderr, "")
        return result.stdout

    def content_rows(self, output):
        lines = output.splitlines()
        self.assertEqual(lines[0], "", "output must start with a blank line")
        self.assertEqual(lines[-1], "", "output must end with a blank line")
        return lines[1:-1]

    def assert_no_placeholders(self, output):
        self.assertNotIn("${", output)
        self.assertIsNone(SLOT_RE.search(output), output)

    def assert_fact(self, fact, where):
        if fact.strip():
            self.assertEqual(fact, fact.lstrip(), f"{where} is shifted after alignment: {fact!r}")
        return fact

    def assert_aligned_facts(self, facts):
        self.assertTrue(facts, "no fact rows")
        self.assertTrue(facts[0].startswith("tester@"), f"first fact is not the title: {facts[0]!r}")
        self.assertGreater(len(facts[0]), len("tester@"))
        self.assertEqual(facts[1], "-" * len(facts[0]), "title underline width changed")
        for label in REQUIRED_FACTS:
            expected = f"{label:<9}"
            self.assertTrue(any(fact.startswith(expected) for fact in facts),
                            f"missing {label!r} fact aligned at column {EXPECTED_FACT_COLUMN}")

    def assert_plain_layout(self, output):
        self.assertNotIn("\x1b", output)
        self.assert_no_placeholders(output)
        rows = self.content_rows(output)
        self.assertGreaterEqual(len(rows), len(EXPECTED_LOGO))
        facts = []
        for index, plain in enumerate(self.plain):
            prefix = "  " + plain + " " * (EXPECTED_LOGO_WIDTH - len(plain) + 3)
            self.assertTrue(rows[index].startswith(prefix),
                            f"logo row {index + 1} is not aligned to column {EXPECTED_FACT_COLUMN}: {rows[index]!r}")
            facts.append(self.assert_fact(rows[index][len(prefix):], f"logo row {index + 1}"))
        blank = " " * EXPECTED_FACT_COLUMN
        for index in range(len(EXPECTED_LOGO), len(rows)):
            self.assertTrue(rows[index].startswith(blank),
                            f"fact row {index + 1} is not aligned to column {EXPECTED_FACT_COLUMN}: {rows[index]!r}")
            facts.append(self.assert_fact(rows[index][len(blank):], f"fact row {index + 1}"))
        self.assert_aligned_facts(facts)

    def assert_colored_layout(self, output, slots):
        self.assert_no_placeholders(output)
        self.assert_plain_layout(ANSI_RE.sub("", output))
        rows = self.content_rows(output)
        for index, raw in enumerate(EXPECTED_LOGO):
            colored = raw
            for number in range(1, 5):
                colored = colored.replace(f"${{{number}}}", slots[number])
            prefix = "  " + colored + RESET + " " * (EXPECTED_LOGO_WIDTH - len(self.plain[index]) + 3)
            self.assertTrue(rows[index].startswith(prefix),
                            f"coloured logo row {index + 1} is wrong: {rows[index]!r}")
        for index in range(len(EXPECTED_LOGO), len(rows)):
            prefix = "  " + RESET + " " * (EXPECTED_LOGO_WIDTH + 3)
            self.assertTrue(rows[index].startswith(prefix),
                            f"coloured fact row {index + 1} is wrong: {rows[index]!r}")
        key, dim = slots[1], slots[4]
        self.assertIn(key + "OS       " + RESET, output)
        self.assertIn(key + "tester" + RESET + "@" + key, output)
        self.assertRegex(output, re.escape(dim) + r"-+" + re.escape(RESET))
        for code in set(slots.values()):
            self.assertIn(code, output)

    def assert_facts_only(self, output):
        self.assertNotIn("\x1b", output)
        self.assert_no_placeholders(output)
        rows = self.content_rows(output)
        self.assertGreaterEqual(len(rows), 10)
        self.assertTrue(rows[0].startswith("tester@"), f"first line is not the title: {rows[0]!r}")
        self.assertEqual(rows[1], "-" * len(rows[0]))
        for row in rows:
            if row.strip():
                self.assertEqual(row, row.lstrip(), f"fact row has a logo margin: {row!r}")
        for label in REQUIRED_FACTS:
            self.assertTrue(any(row.startswith(f"{label:<9}") for row in rows),
                            f"missing {label!r} fact at column 0")
        self.assertFalse(any(row in set(self.plain) for row in rows))

    def test_logo_fixture_has_expected_slots_and_width(self):
        self.assertEqual(tuple(self.raw), EXPECTED_LOGO)
        text = LOGO.read_text()
        tokens = SLOT_RE.findall(text)
        self.assertEqual(text.count("${"), len(tokens))
        self.assertEqual(set(tokens), {"1", "2", "3", "4"})
        self.assertEqual(tuple(len(line) for line in self.plain), EXPECTED_PLAIN_WIDTHS)
        self.assertEqual(max(len(line) for line in self.plain), EXPECTED_LOGO_WIDTH)

    def test_xterm_expands_slots_and_aligns_logo_and_facts(self):
        output = self.render(term="xterm", FORCE_COLOR="1")
        self.assert_colored_layout(output, XTERM_SLOTS)
        self.assertNotIn("\x1b[0;33m", output)

    def test_linux_expands_slots_with_sixteen_colour_map(self):
        output = self.render(term="linux", FORCE_COLOR="1")
        self.assert_colored_layout(output, LINUX_SLOTS)
        self.assertNotIn("\x1b[38;5;", output)

    def test_no_color_and_non_tty_are_plain(self):
        explicit = self.render(term="xterm", FORCE_COLOR="1", NO_COLOR="1")
        self.assert_plain_layout(explicit)
        implicit = self.render(term="xterm")
        self.assert_plain_layout(implicit)

    def test_no_logo_prints_facts_only(self):
        output = self.render("--no-logo", term="xterm", FORCE_COLOR="1", NO_COLOR="1")
        self.assert_facts_only(output)

    def test_missing_logo_falls_back_to_facts_only(self):
        missing = self.root / "missing-logo.txt"
        output = self.render(term="xterm", NO_COLOR="1", ANDESITE_LOGO=str(missing))
        self.assert_facts_only(output)


if __name__ == "__main__":
    unittest.main()
