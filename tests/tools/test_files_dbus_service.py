"""The Files D-Bus activation service launches the installed Files program."""
import configparser
from pathlib import Path
import re
import shlex
import unittest


TOP = Path(__file__).resolve().parents[2]
FILES_DIR = TOP / "src/shell/files"
MESON = FILES_DIR / "meson.build"
BUS_NAME = "org.freedesktop.FileManager1"
EXECUTABLE = "andesite-files"
SERVICE_TEMPLATE = FILES_DIR / f"{BUS_NAME}.service.in"
SERVICE_OUTPUT = f"{BUS_NAME}.service"
SERVICE_FLAG = "--gapplication-service"


def meson_calls(text, name):
    """Yield the argument text of each call to name() in a Meson file."""
    for match in re.finditer(rf"(?<![A-Za-z0-9_.]){re.escape(name)}\s*\(", text):
        i = match.end()
        depth = 1
        quote = None
        while i < len(text) and depth:
            ch = text[i]
            if quote:
                if ch == "\\":
                    i += 2
                    continue
                if ch == quote:
                    quote = None
            elif ch in "'\"":
                quote = ch
            elif ch == "#":
                end = text.find("\n", i)
                i = len(text) if end == -1 else end
                continue
            elif ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            i += 1
        if depth:
            raise AssertionError(f"unclosed Meson call to {name}()")
        yield text[match.end():i - 1]


def split_args(text):
    args = []
    start = 0
    depth = 0
    quote = None
    i = 0
    while i < len(text):
        ch = text[i]
        if quote:
            if ch == "\\":
                i += 2
                continue
            if ch == quote:
                quote = None
        elif ch in "'\"":
            quote = ch
        elif ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif ch == "," and depth == 0:
            args.append(text[start:i].strip())
            start = i + 1
        i += 1
    tail = text[start:].strip()
    if tail:
        args.append(tail)
    return args


def parse_call(body):
    positional = []
    keyword = {}
    for arg in split_args(body):
        match = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.*)$", arg, re.S)
        if match:
            keyword[match.group(1)] = match.group(2).strip()
        else:
            positional.append(arg)
    return positional, keyword


def string_value(expr):
    expr = (expr or "").strip()
    if len(expr) >= 2 and expr[0] == expr[-1] and expr[0] in "'\"":
        return re.sub(r"\\(.)", r"\1", expr[1:-1])
    return None


def compact(expr):
    return re.sub(r"\s+", "", expr or "")


def parse_mapping(expr):
    expr = (expr or "").strip()
    if not (expr.startswith("{") and expr.endswith("}")):
        return None
    mapping = {}
    body = expr[1:-1].strip()
    if not body:
        return mapping
    for entry in split_args(body):
        key_expr, sep, value = entry.partition(":")
        key = string_value(key_expr)
        if not sep or key is None:
            return None
        mapping[key] = value.strip()
    return mapping


class FilesDBusService(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.meson = MESON.read_text(encoding="utf-8")
        cls.service = configparser.ConfigParser(interpolation=None, strict=True)
        cls.service.optionxform = str
        with SERVICE_TEMPLATE.open(encoding="utf-8") as f:
            cls.service.read_file(f)

    def configure_call(self):
        found = []
        for body in meson_calls(self.meson, "configure_file"):
            positional, keyword = parse_call(body)
            source = keyword.get("input", positional[0] if positional else "")
            if string_value(source) == SERVICE_TEMPLATE.name:
                found.append(keyword)
        self.assertEqual(len(found), 1,
                         f"expected one configure_file() for {SERVICE_TEMPLATE.name}")
        return found[0]

    def test_template_names_bus_and_launches_files_as_a_service(self):
        self.assertEqual(self.service.sections(), ["D-BUS Service"])
        section = self.service["D-BUS Service"]
        self.assertEqual(section.get("Name"), BUS_NAME)
        tokens = shlex.split(section.get("Exec", "").strip())
        self.assertEqual(tokens, [f"@bindir@/{EXECUTABLE}", SERVICE_FLAG],
                         "Exec must run andesite-files as a GApplication service")

    def test_meson_configures_service_install_path_and_bindir(self):
        keyword = self.configure_call()
        self.assertEqual(string_value(keyword.get("output")), SERVICE_OUTPUT)
        self.assertEqual(keyword.get("install"), "true")
        self.assertEqual(
            compact(keyword.get("install_dir")),
            compact("get_option('datadir') / 'dbus-1/services'"),
            "the service must be installed under share/dbus-1/services",
        )
        mapping = parse_mapping(keyword.get("configuration"))
        self.assertIsNotNone(mapping, "configure_file() needs a literal configuration mapping")
        self.assertEqual(set(mapping), {"bindir"})
        self.assertEqual(
            compact(mapping["bindir"]),
            compact("get_option('prefix') / get_option('bindir')"),
        )

    def test_meson_builds_and_installs_the_executable_used_by_exec(self):
        section = self.service["D-BUS Service"]
        tokens = shlex.split(section.get("Exec", "").strip())
        self.assertTrue(tokens)
        executable = tokens[0].rsplit("/", 1)[-1]
        self.assertEqual(executable, EXECUTABLE)

        found = []
        for body in meson_calls(self.meson, "executable"):
            positional, keyword = parse_call(body)
            if positional and string_value(positional[0]) == executable:
                found.append(keyword)
        self.assertEqual(len(found), 1,
                         f"expected one executable() target named {executable}")
        keyword = found[0]
        self.assertEqual(keyword.get("install"), "true",
                         f"{executable} must be installed for D-Bus activation")
        install_dir = keyword.get("install_dir", "get_option('bindir')")
        self.assertIn(
            compact(install_dir),
            {compact("get_option('bindir')"),
             compact("get_option('prefix') / get_option('bindir')")},
            f"{executable} must be installed in bindir",
        )


if __name__ == "__main__":
    unittest.main()
