"""The greeter's labwc menu must stay empty and be copied into its config."""
import re
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
GREETER = TOP / "src/shell/greeter"
LABWC = GREETER / "labwc"
MENU_XML = LABWC / "menu.xml"
MESON = GREETER / "meson.build"
SESSION = GREETER / "greeter-session"

FORBIDDEN_ELEMENTS = {"item", "action", "keybind", "hidden"}


def local_name(tag):
    return tag.rsplit("}", 1)[-1]


class GreeterMenu(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = ET.parse(MENU_XML).getroot()

    def test_menu_xml_is_one_openbox_root_menu(self):
        self.assertEqual(local_name(self.root.tag), "openbox_menu")
        openbox_menus = [e for e in self.root.iter() if local_name(e.tag) == "openbox_menu"]
        self.assertEqual(len(openbox_menus), 1, "menu.xml must have exactly one <openbox_menu>")

        menus = [e for e in self.root.iter() if local_name(e.tag) == "menu"]
        root_menus = [e for e in menus if e.get("id") == "root-menu"]
        self.assertEqual(len(root_menus), 1, "menu.xml must have exactly one root-menu")
        self.assertEqual(len(menus), 1, "the greeter menu must not define other menus")

        root_menu = root_menus[0]
        self.assertEqual(list(self.root), [root_menu],
                         "root-menu must be the only direct child of <openbox_menu>")
        self.assertEqual(len(list(root_menu)), 0,
                         "the greeter root-menu must have no entries")
        self.assertEqual(set(root_menu.attrib), {"id", "label"},
                         f"unexpected root-menu attributes: {sorted(root_menu.attrib)}")
        self.assertEqual(root_menu.get("id"), "root-menu")
        self.assertEqual(root_menu.get("label"), "",
                         "the greeter root-menu must not show a label")

    def test_no_items_actions_keybinds_or_hidden_entries(self):
        for element in self.root.iter():
            name = local_name(element.tag)
            self.assertNotIn(name, FORBIDDEN_ELEMENTS,
                             f"the greeter menu must not contain <{name}>")
            for attribute in element.attrib:
                self.assertNotIn(attribute.lower(), {"hidden", "visible"},
                                 f"the greeter menu must not contain {attribute}= on <{name}>")

    def test_meson_installs_the_labwc_directory(self):
        meson = MESON.read_text()
        install = re.search(
            r"install_subdir\(\s*['\"]labwc['\"]\s*,\s*install_dir:\s*"
            r"get_option\(\s*['\"]datadir['\"]\s*\)\s*/\s*['\"]andesite/greeter['\"]\s*\)",
            meson)
        self.assertIsNotNone(
            install,
            "meson.build must install the labwc directory into share/andesite/greeter")

    def test_greeter_session_copies_labwc_files(self):
        session = SESSION.read_text()
        copy = re.search(
            r"(?m)^\s*cp\s+(?:\"|')?/usr/share/andesite/greeter/labwc/\*(?:\"|')?\s+"
            r"(?:\"|')?\$XDG_CONFIG_HOME/labwc/(?:\"|')?\s*$",
            session)
        self.assertIsNotNone(
            copy,
            "greeter-session must copy /usr/share/andesite/greeter/labwc/* "
            "into $XDG_CONFIG_HOME/labwc/")


if __name__ == "__main__":
    unittest.main()
