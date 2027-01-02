#!/usr/bin/env python3
"""Check serial keyboard synthesis in tests/boot/vm.py without QEMU."""
import importlib.util
from pathlib import Path
import string
import unittest


TOP = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location("andesite_boot_vm", TOP / "tests/boot/vm.py")
vm = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(vm)

US_PUNCTUATION = {
    "!": ("shift", "1"), '"': ("shift", "apostrophe"), "#": ("shift", "3"),
    "$": ("shift", "4"), "%": ("shift", "5"), "&": ("shift", "7"),
    "'": ("apostrophe",), "(": ("shift", "9"), ")": ("shift", "0"),
    "*": ("shift", "8"), "+": ("shift", "equal"), ",": ("comma",),
    "-": ("minus",), ".": ("dot",), "/": ("slash",),
    ":": ("shift", "semicolon"), ";": ("semicolon",), "<": ("shift", "comma"),
    "=": ("equal",), ">": ("shift", "dot"), "?": ("shift", "slash"),
    "@": ("shift", "2"), "[": ("bracket_left",), "\\": ("backslash",),
    "]": ("bracket_right",), "^": ("shift", "6"), "_": ("shift", "minus"),
    "`": ("grave_accent",), "{": ("shift", "bracket_left"),
    "|": ("shift", "backslash"), "}": ("shift", "bracket_right"),
    "~": ("shift", "grave_accent"),
}


class BootVmInput(unittest.TestCase):
    def setUp(self):
        self.vm = object.__new__(vm.VM)
        self.calls = []
        self.vm.key = lambda *names: self.calls.append(names)

    def typed(self, text):
        self.calls.clear()
        self.vm.type(text)
        return self.calls

    def test_us_punctuation_maps_to_qcodes(self):
        self.assertEqual(set(US_PUNCTUATION), set(string.punctuation))
        for char, expected in US_PUNCTUATION.items():
            with self.subTest(char=char):
                self.assertEqual(self.typed(char), [expected])

    def test_letters_digits_and_controls(self):
        self.assertEqual(self.typed("aZ09\n\r\t "), [
            ("a",), ("shift", "z"), ("0",), ("9",), ("ret",), ("ret",), ("tab",), ("spc",),
        ])
        self.assertEqual(self.typed(""), [])

    def test_every_printable_ascii_is_typable(self):
        for char in string.ascii_letters + string.digits + string.punctuation + " ":
            with self.subTest(char=char):
                calls = self.typed(char)
                self.assertEqual(len(calls), 1)
                for name in calls[0]:
                    self.assertTrue(name == "shift" or name.islower() or name.isdigit(), name)

    def test_unsupported_characters_fail_before_typing(self):
        for text in ("é", "€", "\x1b", "aé"):
            with self.subTest(text=text):
                with self.assertRaisesRegex(ValueError, "cannot type character"):
                    self.vm.type(text)
                self.assertEqual(self.calls, [])


if __name__ == "__main__":
    unittest.main()
