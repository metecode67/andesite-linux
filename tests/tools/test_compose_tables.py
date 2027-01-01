"""UTF-8 Compose tables must be able to include the common base table."""
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch


RECIPE = Path(__file__).resolve().parents[2] / "packages/x11-locale/recipe.sh"


class ComposeTables(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        nls = self.root / "nls"
        common = nls / "en_US.UTF-8"
        local = nls / "cs_CZ.UTF-8"
        common.mkdir(parents=True)
        local.mkdir()
        (common / "Compose.pre").write_text(
            'XCOMM Base table\n<dead_acute> <a> : "á" aacute\n'
            '<dead_caron> <u> : "ǔ" U01D4\n')
        (local / "Compose.pre").write_text(
            'include "X11_LOCALEDATADIR/en_US.UTF-8/Compose"\n'
            '<dead_caron> <u> : "ů" U016F\n')
        (nls / "compose.dir.pre").write_text(
            'en_US.UTF-8/Compose: en_US.UTF-8\ncs_CZ.UTF-8/Compose: cs_CZ.UTF-8\n'
            'iso8859-1/Compose: C\n')
        (nls / "locale.alias.pre").write_text('cs_CZ.utf8: cs_CZ.UTF-8\n')
        pkg = self.root / "pkg"
        subprocess.run(["bash", "-ec", '. "$1"; (build); (package)', "compose-test", str(RECIPE)],
                       cwd=self.root, env={**os.environ, "PKG": str(pkg)}, check=True)
        self.tables = pkg / "usr/share/X11/locale"

    def test_base_include_is_resolved_when_packaged(self):
        # Compose(5) expands %S from the system locale data directory,
        # including when libxkbcommon is pointed at it via XLOCALEDIR.
        local = (self.tables / "cs_CZ.UTF-8/Compose").read_text()
        self.assertIn('include "%S/en_US.UTF-8/Compose"', local)
        self.assertIn('<dead_caron> <u> : "ů" U016F', local)
        self.assertIn('<dead_acute> <a> : "á" aacute',
                      (self.tables / "en_US.UTF-8/Compose").read_text())
        self.assertNotIn("iso8859-1", (self.tables / "compose.dir").read_text())

    def test_libxkbcommon_inherits_base_and_keeps_override(self):
        # Optional runtime check on hosts with libxkbcommon, without requiring
        # its development headers (the recipe itself is data-only).
        try:
            lib = ctypes.CDLL("libxkbcommon.so.0")
        except OSError:
            self.skipTest("libxkbcommon is not installed")

        ptr, num, string = ctypes.c_void_p, ctypes.c_uint, ctypes.c_char_p

        def bind(name, result, *arguments):
            fn = getattr(lib, "xkb_" + name)
            fn.restype, fn.argtypes = result, arguments
            return fn

        context_new = bind("context_new", ptr, num)
        table_new = bind("compose_table_new_from_locale", ptr, ptr, string, num)
        state_new = bind("compose_state_new", ptr, ptr, num)
        feed = bind("compose_state_feed", num, ptr, num)
        keysym = bind("keysym_from_name", num, string, num)
        get_utf8 = bind("compose_state_get_utf8", ctypes.c_int, ptr, ptr, ctypes.c_size_t)
        reset = bind("compose_state_reset", None, ptr)

        # No lookup of the user's Compose files or the host's system table.
        home = self.root / "home"
        home.mkdir()
        with patch.dict(os.environ, {"HOME": str(home), "XDG_CONFIG_HOME": str(home),
                                     "XLOCALEDIR": str(self.tables), "XCOMPOSEFILE": ""}):
            os.environ.pop("XCOMPOSEFILE", None)
            context = context_new(0)
            self.assertTrue(context)
            self.addCleanup(bind("context_unref", None, ptr), context)
            table = table_new(context, b"cs_CZ.UTF-8", 0)
            self.assertTrue(table, "failed to load Compose table")
            self.addCleanup(bind("compose_table_unref", None, ptr), table)
            state = state_new(table, 0)
            self.assertTrue(state)
            self.addCleanup(bind("compose_state_unref", None, ptr), state)
            for left, right, expected in [(b"dead_acute", b"a", "á"),
                                          (b"dead_caron", b"u", "ů")]:
                with self.subTest(left=left):
                    reset(state)
                    for key in (left, right):
                        feed(state, keysym(key, 0))
                    buf = ctypes.create_string_buffer(8)
                    self.assertGreater(get_utf8(state, buf, len(buf)), 0)
                    self.assertEqual(buf.value.decode(), expected)


if __name__ == "__main__":
    unittest.main()
