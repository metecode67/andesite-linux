"""Exercise Calculator arithmetic in both degrees and radians, and formatting round-trips.

The Meson calculator test only evaluates expressions with degrees=true, so a
change that ignores or inverts the degrees flag, or formats values in a form
the parser cannot read back, would leave the existing tests green.  Build
calc.c into a small rootless probe and check the public calc_eval() and
calc_format() behavior directly.
"""
import math
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
CALC = TOP / "src/shell/apps/calc.c"
CALC_H = TOP / "src/shell/apps/calc.h"

HARNESS = r"""
#include "calc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    if (strcmp(argv[1], "eval") == 0) {
        gboolean degrees = atoi(argv[2]) != 0;
        long double value = 0;
        const char *error = NULL;
        if (!calc_eval(argv[3], degrees, 0, &value, &error)) {
            printf("error=%s\n", error ? error : "unknown");
            return 0;
        }
        g_autofree char *formatted = calc_format(value, FALSE);
        printf("value=%.21Lg\n", value);
        printf("formatted=%s\n", formatted);
        return 0;
    }
    if (strcmp(argv[1], "format") == 0) {
        gboolean group = atoi(argv[2]) != 0;
        char *end = NULL;
        long double value = strtold(argv[3], &end);
        if (end == argv[3] || *end)
            return 2;
        g_autofree char *formatted = calc_format(value, group);
        long double parsed = 0;
        const char *error = NULL;
        gboolean ok = calc_eval(formatted, FALSE, 0, &parsed, &error);
        printf("formatted=%s\n", formatted);
        printf("roundtrip=%d\n", ok && !error && parsed == value);
        return 0;
    }
    return 2;
}
"""


def parse_output(output):
    result = {}
    for line in output.splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            result[key] = value
    return result


@unittest.skipUnless(shutil.which("cc") and shutil.which("pkg-config"),
                     "needs cc and pkg-config")
class CalcRadians(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if subprocess.run(["pkg-config", "--exists", "glib-2.0"]).returncode:
            raise unittest.SkipTest("needs the GLib development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-calc-radians.")
        cls.addClassCleanup(cls.tmp.cleanup)
        root = Path(cls.tmp.name)
        harness = root / "calc-probe.c"
        harness.write_text(HARNESS)
        cls.binary = root / "calc-probe"
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True))
        cc = os.environ.get("CC", "cc")
        command = [cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                   "-I", str(CALC.parent), "-o", str(cls.binary),
                   str(harness), str(CALC), "-lm", *flags]
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        if result.returncode:
            raise AssertionError(f"cannot compile calc probe:\n{result.stderr}")

    def run_probe(self, *args):
        env = dict(os.environ, LC_ALL="C")
        result = subprocess.run([str(self.binary), *map(str, args)], env=env,
                                capture_output=True, text=True, encoding="utf-8", timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return parse_output(result.stdout)

    def test_degrees_and_radians_trigonometry(self):
        cases = [
            ("sin(30)", 1, 0.5),
            ("sin(pi/6)", 0, 0.5),
            ("sin(90)", 1, 1.0),
            ("sin(pi/2)", 0, 1.0),
            ("sin(180)", 1, 0.0),
            ("sin(pi)", 0, 0.0),
            ("cos(60)", 1, 0.5),
            ("cos(pi/3)", 0, 0.5),
            ("cos(180)", 1, -1.0),
            ("cos(pi)", 0, -1.0),
            ("tan(45)", 1, 1.0),
            ("tan(pi/4)", 0, 1.0),
            ("tan(-45)", 1, -1.0),
            ("tan(-pi/4)", 0, -1.0),
            ("asin(0.5)", 1, 30.0),
            ("asin(0.5)", 0, math.pi / 6),
            ("asin(-0.5)", 1, -30.0),
            ("asin(-0.5)", 0, -math.pi / 6),
            ("acos(-0.5)", 1, 120.0),
            ("acos(-0.5)", 0, 2 * math.pi / 3),
            ("acos(0.5)", 1, 60.0),
            ("acos(0.5)", 0, math.pi / 3),
            ("atan(1)", 1, 45.0),
            ("atan(1)", 0, math.pi / 4),
            ("atan(-1)", 1, -45.0),
            ("atan(-1)", 0, -math.pi / 4),
        ]
        for expression, degrees, expected in cases:
            with self.subTest(expression=expression, degrees=degrees):
                out = self.run_probe("eval", degrees, expression)
                self.assertNotIn("error", out, f"{expression} failed: {out}")
                actual = float(out["value"])
                self.assertTrue(
                    math.isclose(actual, expected, rel_tol=1e-12, abs_tol=1e-12),
                    f"{expression} (degrees={bool(degrees)}): got {actual}, want {expected}")

    def test_format_roundtrips(self):
        cases = [
            ("-1234567.5", 1, "-1\u202f234\u202f567.5"),   # grouped negative
            ("1234567.5", 1, "1\u202f234\u202f567.5"),      # grouped positive
            ("-0.0", 1, "0"),                              # negative zero
            ("-9876543210.25", 1, "-9\u202f876\u202f543\u202f210.25"),
            ("-1234567.5", 0, "-1234567.5"),               # ungrouped negative
            ("1e30", 1, "1e+30"),                          # scientific
            ("-1.5e-20", 0, "-1.5e-20"),                   # negative scientific
            ("999999999999999999", 1,
             "999\u202f999\u202f999\u202f999\u202f999\u202f999"),  # large grouped
            ("-999999999999999999", 1,
             "-999\u202f999\u202f999\u202f999\u202f999\u202f999"),
        ]
        for literal, group, expected in cases:
            with self.subTest(value=literal, group=bool(group)):
                out = self.run_probe("format", group, literal)
                self.assertEqual(out.get("formatted"), expected)
                self.assertEqual(out.get("roundtrip"), "1",
                                 f"formatted value did not parse back as {literal}: {out}")


if __name__ == "__main__":
    unittest.main()
