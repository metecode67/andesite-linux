"""Check Browser shortcuts, menus and notifications match registered GActions."""
from pathlib import Path
import re
import unittest


TOP = Path(__file__).resolve().parents[2]
BROWSER = TOP / "src/shell/browser"
MAIN = BROWSER / "main.c"
WINDOW = BROWSER / "window.c"
DOWNLOADS = BROWSER / "downloads.c"


def brace_groups(text):
    """Return the contents of each top-level {...} group in text."""
    groups = []
    depth = 0
    start = 0
    in_string = False
    escaped = False
    for i, char in enumerate(text):
        if in_string:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
            continue
        if char == '"':
            in_string = True
        elif char == "{":
            if depth == 0:
                start = i + 1
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                groups.append(text[start:i])
    if depth != 0 or in_string:
        raise AssertionError("unbalanced C initializer in Browser source")
    return groups


def split_fields(text):
    """Split a C argument/initializer list at top-level commas."""
    fields = []
    buf = []
    depth = 0
    in_string = False
    escaped = False
    for char in text:
        if in_string:
            buf.append(char)
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
            continue
        if char == '"':
            in_string = True
            buf.append(char)
        elif char in "({[":
            depth += 1
            buf.append(char)
        elif char in ")}]":
            depth -= 1
            buf.append(char)
        elif char == "," and depth == 0:
            fields.append("".join(buf).strip())
            buf = []
        else:
            buf.append(char)
    if buf or fields:
        fields.append("".join(buf).strip())
    return fields


def unquote(token):
    token = token.strip()
    if not (token.startswith('"') and token.endswith('"')):
        return None
    return re.sub(
        r"\\(.)",
        lambda match: {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", '"': '"'}.get(
            match.group(1), match.group(1)
        ),
        token[1:-1],
    )


def string_literals(text):
    values = []
    for match in re.finditer(r'"((?:[^"\\]|\\.)*)"', text):
        value = unquote(match.group(0))
        if value is not None:
            values.append(value)
    return values


def initializer_body(source, pattern, label):
    match = re.search(pattern, source, re.S)
    if not match:
        raise AssertionError(f"cannot find {label} in Browser source")
    return match.group(1)


def find_calls(source, name):
    """Return the C argument fields of every call to name(...) in source."""
    pattern = re.compile(r"\b" + re.escape(name) + r"\s*\(")
    calls = []
    pos = 0
    while True:
        match = pattern.search(source, pos)
        if not match:
            break
        i = match.end()
        start = i
        depth = 1
        in_string = False
        escaped = False
        while i < len(source) and depth:
            char = source[i]
            if in_string:
                if escaped:
                    escaped = False
                elif char == "\\":
                    escaped = True
                elif char == '"':
                    in_string = False
            elif char == '"':
                in_string = True
            elif char == "(":
                depth += 1
            elif char == ")":
                depth -= 1
            i += 1
        if depth:
            raise AssertionError(f"unterminated call to {name} in Browser source")
        calls.append(split_fields(source[start:i - 1]))
        pos = i
    return calls


def parse_app_actions(source):
    body = initializer_body(
        source,
        r"static const GActionEntry actions\[\]\s*=\s*\{(.*?)\};",
        "app GActionEntry actions[]",
    )
    actions = {}
    entries = brace_groups(body)
    if not entries:
        raise AssertionError("app GActionEntry actions[] is empty")
    for entry in entries:
        fields = split_fields(entry)
        if len(fields) < 2:
            raise AssertionError(f"cannot parse GActionEntry initializer: {entry!r}")
        name = unquote(fields[0])
        if not name:
            raise AssertionError(f"GActionEntry has no literal action name: {entry!r}")
        param = None
        if len(fields) > 2 and fields[2] != "NULL":
            param = unquote(fields[2])
            if param is None:
                param = fields[2]
        if name in actions:
            raise AssertionError(f"duplicate app action {name!r}")
        actions[name] = param
    return actions


def parse_shortcuts(source):
    body = initializer_body(
        source,
        r"shortcuts\[\]\s*=\s*\{(.*?)\};",
        "Browser shortcuts[]",
    )
    shortcuts = []
    entries = brace_groups(body)
    if not entries:
        raise AssertionError("Browser shortcuts[] is empty")
    for entry in entries:
        fields = split_fields(entry)
        if len(fields) != 2:
            raise AssertionError(f"cannot parse shortcut entry: {entry!r}")
        action = unquote(fields[0])
        if not action:
            raise AssertionError(f"shortcut has no literal action name: {entry!r}")
        key_block = fields[1].strip()
        if not (key_block.startswith("{") and key_block.endswith("}")):
            raise AssertionError(f"shortcut has no key list: {entry!r}")
        keys = string_literals(key_block[1:-1])
        if not keys:
            raise AssertionError(f"shortcut {action!r} has no keys")
        shortcuts.append((action, keys))
    return shortcuts


def parse_tab_accelerators(source):
    loops = []
    for match in re.finditer(
        r"for\s*\(\s*int\s+i\s*=\s*(\d+)\s*;\s*i\s*<=\s*(\d+)\s*;\s*i\+\+\s*\)\s*\{(.*?)\n\s*\}",
        source,
        re.S,
    ):
        block = match.group(3)
        if "win.tab(" in block and "gtk_application_set_accels_for_action" in block:
            loops.append((int(match.group(1)), int(match.group(2)), block))
    if len(loops) != 1:
        raise AssertionError(f"cannot find the distinct Browser tab accelerator loop (found {len(loops)})")
    start, end, block = loops[0]
    formats = re.findall(
        r'g_strdup_printf\s*\(\s*"((?:[^"\\]|\\.)*)"\s*,\s*i\s*\)',
        block,
    )
    action_formats = [fmt for fmt in formats if fmt.startswith("win.")]
    if action_formats != ["win.tab(%d)"]:
        raise AssertionError(f"Unexpected generated tab action format(s): {action_formats!r}")
    key_formats = [fmt for fmt in formats if fmt not in action_formats]
    if not key_formats:
        raise AssertionError("Browser tab accelerator loop has no key formats")
    if not re.search(
        r"gtk_application_set_accels_for_action\s*\(\s*GTK_APPLICATION\s*\(\s*a\s*\)\s*,\s*action\s*,",
        block,
    ):
        raise AssertionError("Browser tab accelerator loop does not install the generated action")
    return start, end, action_formats, key_formats


def parse_window_actions(source):
    body = initializer_body(
        source,
        r"static const char \*const names\[\]\s*=\s*\{(.*?)\};",
        "Browser window action names[]",
    )
    if not re.search(r"g_simple_action_new\s*\(\s*names\s*\[\s*i\s*\]\s*,\s*NULL\s*\)", source):
        raise AssertionError("Browser window names[] are not registered as parameterless actions")
    actions = {}
    for name in string_literals(body):
        if name in actions:
            raise AssertionError(f"duplicate window action {name!r}")
        actions[name] = None
    if not actions:
        raise AssertionError("Browser window action names[] is empty")
    literals = find_calls(source, "g_simple_action_new")
    for fields in literals:
        if len(fields) < 2:
            raise AssertionError("cannot parse g_simple_action_new call")
        name = unquote(fields[0])
        if not name:
            continue  # names[i] loop registration
        param = fields[1].strip()
        if name in actions:
            raise AssertionError(f"duplicate window action {name!r}")
        actions[name] = "int32" if param == "G_VARIANT_TYPE_INT32" else param
    return actions


def parse_menu_actions(source):
    body = initializer_body(
        source,
        r"static const char \*const sections\[\]\[5\]\[2\]\s*=\s*\{(.*?)\};",
        "Browser menu sections",
    )
    pairs = re.findall(r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\}', body)
    if not pairs:
        raise AssertionError("Browser menu sections contain no actions")
    action_literals = re.findall(r'"(?:app|win)\.[^"]+"', body)
    if len(action_literals) != len(pairs):
        raise AssertionError("not every Browser menu action literal was parsed")
    return [action for _label, action in pairs]


def resolve_action(action, app_actions, window_actions):
    if "." not in action:
        raise AssertionError(f"action {action!r} has no app./win. prefix")
    scope, name = action.split(".", 1)
    table = app_actions if scope == "app" else window_actions if scope == "win" else None
    if table is None:
        raise AssertionError(f"action {action!r} has unknown scope")
    detailed = re.fullmatch(r"([A-Za-z0-9_-]+)(?:\((-?\d+)\))?", name)
    if not detailed:
        raise AssertionError(f"action {action!r} has an unsupported format")
    base, argument = detailed.group(1), detailed.group(2)
    if base not in table:
        raise AssertionError(f"{action!r} is not registered in {scope} actions ({sorted(table)})")
    param = table[base]
    if argument is None:
        if param is not None:
            raise AssertionError(f"{action!r} needs a parameter ({param}) but no target is supplied")
    elif param != "int32":
        raise AssertionError(f"{action!r} supplies an argument but the action parameter is {param!r}")


class BrowserActions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.main = MAIN.read_text()
        cls.window = WINDOW.read_text()
        cls.downloads = DOWNLOADS.read_text()
        cls.app_actions = parse_app_actions(cls.main)
        cls.window_actions = parse_window_actions(cls.window)

    def test_shortcuts_and_menu_reference_registered_actions(self):
        shortcuts = parse_shortcuts(self.main)
        self.assertTrue(shortcuts)
        for action, keys in shortcuts:
            self.assertTrue(keys)
            resolve_action(action, self.app_actions, self.window_actions)
        menu_actions = parse_menu_actions(self.window)
        self.assertTrue(menu_actions)
        for action in menu_actions:
            resolve_action(action, self.app_actions, self.window_actions)

    def test_tab_action_is_int32_and_generates_win_tab_accelerators(self):
        self.assertEqual(
            self.window_actions.get("tab"),
            "int32",
            "window.c must register the parameterised tab action with G_VARIANT_TYPE_INT32",
        )
        start, end, action_formats, key_formats = parse_tab_accelerators(self.main)
        self.assertEqual(action_formats, ["win.tab(%d)"])
        self.assertEqual((start, end), (1, 9), "Browser must generate tab accelerators for 1..9")
        generated = [f"win.tab({i})" for i in range(start, end + 1)]
        self.assertEqual(set(generated), {f"win.tab({i})" for i in range(1, 10)})
        for action in generated:
            resolve_action(action, self.app_actions, self.window_actions)
        self.assertTrue(key_formats)

    def test_notification_actions_exist_with_string_parameters(self):
        defaults = find_calls(self.downloads, "g_notification_set_default_action_and_target")
        buttons = find_calls(self.downloads, "g_notification_add_button_with_target")
        self.assertTrue(defaults, "no notification default action found in downloads.c")
        self.assertTrue(buttons, "no notification button action found in downloads.c")
        notification_actions = []
        for fields in defaults:
            self.assertGreaterEqual(len(fields), 3, f"cannot parse notification default call: {fields!r}")
            notification_actions.append((unquote(fields[1]), unquote(fields[2])))
        for fields in buttons:
            self.assertGreaterEqual(len(fields), 4, f"cannot parse notification button call: {fields!r}")
            notification_actions.append((unquote(fields[2]), unquote(fields[3])))
        for action, target_type in notification_actions:
            self.assertIsNotNone(action, "notification action is not a string literal")
            self.assertIsNotNone(target_type, "notification target type is not a string literal")
            self.assertTrue(action.startswith("app."), f"notification action {action!r} is not an app action")
            name = action[len("app."):]
            self.assertIn(name, self.app_actions, f"notification action {action!r} is not registered in main.c")
            self.assertEqual(
                self.app_actions[name],
                "s",
                f"notification action {action!r} must take a string parameter",
            )
            self.assertEqual(target_type, "s", f"notification target for {action!r} must be a string")

        # The direct download-row actions must also match the string app actions.
        for source in (self.downloads, self.main):
            for fields in find_calls(source, "g_action_group_activate_action"):
                if len(fields) < 2:
                    raise AssertionError(f"cannot parse activate_action call: {fields!r}")
                action = unquote(fields[1])
                self.assertIsNotNone(action, "activate_action name is not a string literal")
                self.assertIn(action, self.app_actions, f"activate_action {action!r} is not registered in main.c")
                if action in ("open-file", "show-file") or any("g_variant_new_string" in field for field in fields[2:]):
                    self.assertEqual(
                        self.app_actions[action],
                        "s",
                        f"activate_action {action!r} must take a string parameter",
                    )

    def test_shortcut_keys_are_unique(self):
        seen = {}
        for action, keys in parse_shortcuts(self.main):
            for key in keys:
                self.assertNotIn(key, seen, f"shortcut key {key!r} is used by both {seen.get(key)!r} and {action!r}")
                seen[key] = action
        start, end, _action_formats, key_formats = parse_tab_accelerators(self.main)
        for i in range(start, end + 1):
            for fmt in key_formats:
                key = fmt.replace("%d", str(i))
                action = f"win.tab({i})"
                self.assertNotIn(key, seen, f"shortcut key {key!r} is used by both {seen.get(key)!r} and {action!r}")
                seen[key] = action


if __name__ == "__main__":
    unittest.main()
