"""The Files D-Bus activation service launches the installed Files program."""
import configparser
from pathlib import Path
import re
import shlex
import unittest
import xml.etree.ElementTree as ET


TOP = Path(__file__).resolve().parents[2]
FILES_DIR = TOP / "src/shell/files"
MESON = FILES_DIR / "meson.build"
BUS_NAME = "org.freedesktop.FileManager1"
EXECUTABLE = "andesite-files"
SERVICE_TEMPLATE = FILES_DIR / f"{BUS_NAME}.service.in"
SERVICE_OUTPUT = f"{BUS_NAME}.service"
SERVICE_FLAG = "--gapplication-service"
OBJECT_PATH = "/org/freedesktop/FileManager1"
MAIN_C = FILES_DIR / "main.c"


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


def strip_c_comments(text):
    out = []
    i = 0
    quote = None
    while i < len(text):
        ch = text[i]
        if quote:
            out.append(ch)
            if ch == "\\" and i + 1 < len(text):
                out.append(text[i + 1])
                i += 2
                continue
            if ch == quote:
                quote = None
            i += 1
        elif ch in "'\"":
            quote = ch
            out.append(ch)
            i += 1
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end < 0:
                raise AssertionError("unclosed C comment")
            i = end + 2
        elif text.startswith("//", i):
            end = text.find("\n", i + 2)
            i = len(text) if end < 0 else end
        else:
            out.append(ch)
            i += 1
    if quote:
        raise AssertionError("unclosed C string or character literal")
    return "".join(out)


def c_call_arguments(text, name):
    """Yield the top-level arguments of each call to name() in C source."""
    for match in re.finditer(rf"(?<![A-Za-z0-9_]){re.escape(name)}\s*\(", text):
        start = match.end()
        i = start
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
            elif ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            i += 1
        if depth:
            raise AssertionError(f"unclosed call to {name}()")
        yield split_args(text[start:i - 1])


def c_function_body(source, name):
    """Return the body of the C function definition called name."""
    for match in re.finditer(rf"(?<![A-Za-z0-9_]){re.escape(name)}\s*\(", source):
        i = match.end()
        depth = 1
        quote = None
        while i < len(source) and depth:
            ch = source[i]
            if quote:
                if ch == "\\":
                    i += 2
                    continue
                if ch == quote:
                    quote = None
            elif ch in "'\"":
                quote = ch
            elif ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            i += 1
        if depth:
            raise AssertionError(f"unclosed parameters for {name}()")
        j = i
        while j < len(source) and source[j].isspace():
            j += 1
        if j >= len(source) or source[j] != "{":
            continue
        k = j + 1
        depth = 1
        quote = None
        while k < len(source) and depth:
            ch = source[k]
            if quote:
                if ch == "\\":
                    k += 2
                    continue
                if ch == quote:
                    quote = None
            elif ch in "'\"":
                quote = ch
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            k += 1
        if depth:
            raise AssertionError(f"unclosed body for {name}()")
        return source[j + 1:k - 1]
    raise AssertionError(f"no definition for {name}()")


def c_string_constant(source, name):
    match = re.search(
        rf"\b(?:static\s+)?const\s+char\s+{re.escape(name)}\s*\[\s*\]\s*=\s*(.*?);",
        source, re.S,
    )
    if not match:
        raise AssertionError(f"missing C string constant {name}")
    pieces = re.findall(r'"((?:\\.|[^"\\])*)"', match.group(1))
    if not pieces:
        raise AssertionError(f"C string constant {name} is empty")
    return "".join(pieces)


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

    def test_implementation_registers_and_owns_file_manager1(self):
        source = strip_c_comments(MAIN_C.read_text(encoding="utf-8"))
        startup = c_function_body(source, "on_startup")

        manager_xml = c_string_constant(source, "manager_xml")
        root = ET.fromstring(manager_xml)
        self.assertEqual(root.tag, "node")
        interfaces = {node.get("name"): node for node in root.findall("interface")}
        self.assertIn(BUS_NAME, interfaces)
        methods = {method.get("name") for method in interfaces[BUS_NAME].findall("method")}
        self.assertLessEqual({"ShowFolders", "ShowItems", "ShowItemProperties"}, methods)

        xml_calls = list(c_call_arguments(startup, "g_dbus_node_info_new_for_xml"))
        self.assertTrue(
            any(args and args[0].strip() == "manager_xml" for args in xml_calls),
            "on_startup must parse manager_xml with g_dbus_node_info_new_for_xml()",
        )
        registered = [
            args for args in c_call_arguments(startup, "g_dbus_connection_register_object")
            if len(args) >= 4
            and args[1].strip() == f'"{OBJECT_PATH}"'
            and args[2].strip() == "info->interfaces[0]"
            and args[3].strip() == "&vtable"
        ]
        self.assertEqual(
            len(registered), 1,
            f"on_startup must register {OBJECT_PATH} with the manager interface and vtable",
        )
        owned = [
            args for args in c_call_arguments(startup, "g_bus_own_name_on_connection")
            if len(args) >= 2 and args[1].strip() == f'"{BUS_NAME}"'
        ]
        self.assertEqual(
            len(owned), 1,
            f"on_startup must own {BUS_NAME} with g_bus_own_name_on_connection()",
        )
        self.assertRegex(
            source,
            r"static\s+const\s+GDBusInterfaceVTable\s+vtable\s*=\s*\{\s*on_manager_call\s*,",
            "the D-Bus vtable must call on_manager_call()",
        )
        manager_call = c_function_body(source, "on_manager_call")
        self.assertTrue(
            any(
                len(args) >= 2
                and args[0].strip() == "method"
                and args[1].strip() == '"ShowFolders"'
                for args in c_call_arguments(manager_call, "strcmp")
            ),
            "on_manager_call must dispatch the FileManager1 methods",
        )
        main_body = c_function_body(source, "main")
        connected = [
            args for args in c_call_arguments(main_body, "g_signal_connect")
            if len(args) >= 3
            and args[1].strip() == '"startup"'
            and args[2].strip() == "G_CALLBACK(on_startup)"
        ]
        self.assertEqual(
            len(connected), 1,
            "main must connect the GApplication startup signal to on_startup()",
        )


if __name__ == "__main__":
    unittest.main()
