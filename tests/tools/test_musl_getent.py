"""Exercise musl getent's service lookups and aliases against a stub libc."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SOURCE = TOP / "packages/musl/getent.c"

STUB = r"""
#include <arpa/inet.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>

static struct servent se;
static char *single[2];
static char *http_aliases[] = { "www", "web", 0 };
static char *no_aliases[] = { 0 };

static struct servent *make(const char *name, const char *proto, int port)
{
	int glibc = getenv("GETENT_TEST_LIBC_ALIASES") != NULL;
	se.s_port = htons(port);
	se.s_proto = (char *)proto;
	if (glibc) {
		if (!strcmp(name, "http") || !strcmp(name, "www") || !strcmp(name, "web")) {
			se.s_name = "http";
			se.s_aliases = http_aliases;
		} else {
			se.s_name = "ssh";
			se.s_aliases = no_aliases;
		}
	} else {
		single[0] = (char *)name;
		single[1] = 0;
		se.s_name = (char *)name;
		se.s_aliases = single;
	}
	return &se;
}

struct servent *fake_getservbyname(const char *name, const char *proto)
{
	if (proto && strcmp(proto, "tcp")) return 0;
	if (!strcmp(name, "http") || !strcmp(name, "www") || !strcmp(name, "web"))
		return make(name, proto ? proto : "tcp", 80);
	if (!strcmp(name, "ssh")) return make(name, proto ? proto : "tcp", 22);
	return 0;
}

struct servent *fake_getservbyport(int port, const char *proto)
{
	if (proto && strcmp(proto, "tcp")) return 0;
	if (ntohs(port) == 80) return make("http", proto ? proto : "tcp", 80);
	if (ntohs(port) == 22) return make("ssh", proto ? proto : "tcp", 22);
	return 0;
}
"""


class MuslGetent(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="musl-getent.")
        cls.addClassCleanup(tmp.cleanup)
        root = Path(tmp.name)
        cls.services = root / "services"
        cls.services.write_text(
            "# comment\n"
            "http\t\t80/tcp\t\twww web\t\t# WorldWideWeb HTTP\n"
            "ssh\t\t22/tcp\n")
        stub = root / "stub.c"
        stub.write_text(STUB)
        obj = root / "getent.o"
        stub_obj = root / "stub.o"
        cls.exe = root / "getent"
        cc = os.environ.get("CC", "cc")
        base = [cc, "-std=c11", "-Wall", "-Wextra", "-D_GNU_SOURCE"]
        cls.compile(base + [
            "-Dgetservbyname=fake_getservbyname",
            "-Dgetservbyport=fake_getservbyport",
            f'-DSERVICES_FILE="{cls.services}"',
            "-c", str(SOURCE), "-o", str(obj),
        ])
        cls.compile(base + ["-c", str(stub), "-o", str(stub_obj)])
        cls.compile([cc, str(obj), str(stub_obj), "-o", str(cls.exe)])

    @staticmethod
    def compile(command):
        result = subprocess.run(command, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(result.stderr)

    def run_getent(self, *args, libc_aliases=False):
        env = os.environ.copy()
        env.pop("GETENT_TEST_LIBC_ALIASES", None)
        if libc_aliases:
            env["GETENT_TEST_LIBC_ALIASES"] = "1"
        return subprocess.run([str(self.exe), "services", *args], env=env,
                              capture_output=True, text=True, timeout=10)

    @staticmethod
    def line(name, port, proto, aliases=()):
        return f"{name:<21} {port}/{proto}" + "".join(f" {a}" for a in aliases) + "\n"

    def test_lookup_prints_canonical_name_and_aliases(self):
        expected = self.line("http", 80, "tcp", ("www", "web"))
        for libc_aliases in (False, True):
            for key in ("http", "www", "web", "80", "80/tcp"):
                with self.subTest(libc_aliases=libc_aliases, key=key):
                    result = self.run_getent(key, libc_aliases=libc_aliases)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout, expected)

    def test_service_without_aliases_prints_only_its_name(self):
        expected = self.line("ssh", 22, "tcp")
        for libc_aliases in (False, True):
            with self.subTest(libc_aliases=libc_aliases):
                result = self.run_getent("ssh", libc_aliases=libc_aliases)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, expected)

    def test_unknown_and_unsupported_lookups_are_not_found(self):
        for key in ("missing", "http/udp", "80/udp", "80/sctp"):
            with self.subTest(key=key):
                result = self.run_getent(key)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")

    def test_enumeration_formats_services_consistently(self):
        result = self.run_getent()
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = (self.line("http", 80, "tcp", ("www", "web")) +
                    self.line("ssh", 22, "tcp"))
        self.assertEqual(result.stdout, expected)


if __name__ == "__main__":
    unittest.main()
