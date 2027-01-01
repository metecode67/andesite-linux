"""Run the packaged modifier manager without connecting to a real keyboard or display."""
import importlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

# Tests run in a source tree during the recipe check. Use the real manager and
# its real subprocess code; isolate only its desktop dependencies.
sys.path.insert(0, str(Path("src").resolve()))
import orca

gi_stub = Mock()
gi_stub.repository.Gdk.Display.get_default.return_value = None
with patch.dict(sys.modules, {"gi": gi_stub, "gi.repository": gi_stub.repository}), \
     patch.multiple(orca, create=True, ax_device_manager=Mock(), debug=Mock(),
                    gsettings_registry=Mock(), keybindings=Mock()):
    mod = importlib.import_module("orca.orca_modifier_manager")

mod.keybindings.get_keycodes.return_value = (1, 2)
mod.ax_device_manager.get_manager.return_value.add_grab_for_modifier.return_value = 3


class Session(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.env = patch.dict(os.environ, {"PATH": self.tmp.name}, clear=True)
        self.env.start()
        self.addCleanup(self.env.stop)
        self.manager = mod.OrcaModifierManager()
        self.manager.set_modifier_keys_override(["Insert", "KP_Insert"])

    def refresh(self):
        self.manager.refresh_orca_modifiers("Loading user settings.")
        for key in ("Insert", "KP_Insert"):
            self.assertTrue(self.manager.is_modifier_grabbed(key))

    def test_wayland_only(self):
        os.environ.update(XDG_SESSION_TYPE="wayland", WAYLAND_DISPLAY="wayland-0")
        self.refresh()

    def test_lazy_xwayland_no_xkbcomp(self):
        os.environ.update(XDG_SESSION_TYPE="wayland", WAYLAND_DISPLAY="wayland-0", DISPLAY=":47")
        self.refresh()

    def test_no_x_client_with_optional_tools_installed(self):
        os.environ.update(XDG_SESSION_TYPE="wayland", WAYLAND_DISPLAY="wayland-0", DISPLAY=":47")
        with patch.object(mod.subprocess, "Popen", side_effect=AssertionError("unexpected X client")):
            self.refresh()
            self.manager.unset_orca_modifiers("Shutting down.")

    def test_laptop_modifiers_without_an_x_server(self):
        os.environ.update(XDG_SESSION_TYPE="wayland", WAYLAND_DISPLAY="wayland-0", DISPLAY=":47")
        self.manager.set_modifier_keys_override(["Caps_Lock", "Shift_Lock"])
        self.manager.refresh_orca_modifiers("Keyboard layout changed.")
        self.assertTrue(self.manager.is_orca_modifier("Caps_Lock"))
        self.assertTrue(self.manager.is_orca_modifier("Shift_Lock"))
        self.assertFalse(self.manager.is_modifier_grabbed("Insert"))

    def test_native_x11_still_saves_and_restores_keymap(self):
        # A private recorder replaces xkbcomp; this never opens an X connection.
        os.environ.update(XDG_SESSION_TYPE="x11", DISPLAY=":42")
        path = Path(self.tmp.name)
        trace = path / "calls"
        os.environ["TRACE"] = str(trace)
        helper = path / "xkbcomp"
        helper.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "$TRACE"\n'
                          'if [ "$1" = -w0 ]; then read -r line; printf "%s\\n" "$line" >> "$TRACE"; '
                          'else printf "fixture-keymap\\n"; fi\n')
        helper.chmod(0o700)
        self.refresh()
        self.manager.unset_orca_modifiers("Shutting down.")
        self.assertEqual(trace.read_text().splitlines(), [":42 -", "-w0 - :42", "fixture-keymap"])


if __name__ == "__main__":
    unittest.main()
