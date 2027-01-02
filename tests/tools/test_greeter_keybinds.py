"""The greeter's labwc config must not load labwc's desktop keybindings.

labwc adds its desktop defaults only when <keyboard> contains <default/>.  The
login screen wants text entry plus the screen reader shortcut and nothing else.
"""
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path


LABWC = Path(__file__).resolve().parents[2] / 'src/shell/greeter/labwc'
RC_XML = LABWC / 'rc.xml'

# What the greeter explicitly keeps in rc.xml: neutralise the four bindings that
# would otherwise interfere with typing, and keep the screen reader shortcut.
EXPECTED_BINDS = {
    'A-F4': ('None', None),
    'W-Return': ('None', None),
    'A-F3': ('None', None),
    'A-Space': ('None', None),
    'W-A-s': ('Execute', 'andesite-session screen-reader'),
}


def local_name(element):
    return element.tag.rsplit('}', 1)[-1]


class GreeterKeybinds(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = ET.parse(RC_XML).getroot()

    def keyboard(self):
        keyboards = [e for e in self.root if local_name(e) == 'keyboard']
        self.assertEqual(len(keyboards), 1, 'labwc needs exactly one <keyboard> block')
        return keyboards[0]

    def test_no_labwc_default_bindings(self):
        """<default/> would bring back labwc's desktop bindings on the login screen."""
        keyboard = self.keyboard()
        self.assertEqual([e for e in keyboard.iter() if local_name(e) == 'default'], [],
                         '<default/> loads labwc default keybindings into the greeter')

    def test_only_intended_explicit_keybinds(self):
        self.assertEqual(local_name(self.root), 'labwc_config')
        keyboard = self.keyboard()
        binds = [e for e in self.root.iter() if local_name(e) == 'keybind']
        self.assertEqual(binds, [e for e in keyboard.iter() if local_name(e) == 'keybind'],
                         'keybinds must be inside <keyboard> for labwc to read them')

        seen = set()
        for bind in binds:
            key = bind.get('key')
            self.assertIsNotNone(key, 'every keybind needs a key')
            self.assertNotIn(key, seen, f'duplicate keybind for {key}')
            seen.add(key)

            actions = [e for e in bind if local_name(e) == 'action']
            self.assertEqual(len(actions), 1, f'keybind {key} needs exactly one action')
            action = actions[0]
            name, command = action.get('name'), action.get('command')
            self.assertIn(key, EXPECTED_BINDS, f'unexpected greeter keybind {key}')
            self.assertEqual((name, command), EXPECTED_BINDS[key],
                             f'keybind {key} must be {EXPECTED_BINDS[key]}')

        self.assertEqual(seen, set(EXPECTED_BINDS), 'the greeter must keep its exact explicit binds')

    def test_no_execute_command_other_than_screen_reader(self):
        executes = []
        for bind in self.root.iter():
            if local_name(bind) != 'keybind':
                continue
            for action in bind:
                if local_name(action) == 'action' and action.get('name') == 'Execute':
                    executes.append((bind.get('key'), action.get('command')))
        # Only W-A-s may run anything; audio/brightness defaults (pactl,
        # brightnessctl) and desktop helpers must not reach the login screen.
        self.assertEqual(executes, [('W-A-s', 'andesite-session screen-reader')])

    def test_screen_reader_stays_enabled(self):
        keyboard = self.keyboard()
        values = [e.text.strip() for e in keyboard if local_name(e) == 'screenReader' and e.text]
        self.assertEqual(values, ['yes'], 'the screen reader D-Bus interface needs screenReader=yes')


if __name__ == '__main__':
    unittest.main()
