"""Exercise the same outer greeter-session exit status sessiond waits for."""
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


GREETER = Path(__file__).resolve().parents[2] / 'src/shell/greeter'


class GreeterSession(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix='andesite-greeter-test.')
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / 'bin'
        self.bin.mkdir()
        self.runtime = self.root / 'runtime'
        self.runtime.mkdir(mode=0o700)
        self.calls = self.root / 'calls'
        self.labwc_env = self.root / 'labwc-env'
        self.env = dict(os.environ, PATH=f'{self.bin}:/usr/bin:/bin',
                        XDG_RUNTIME_DIR=str(self.runtime), CALLS=str(self.calls),
                        LABWC_ENV=str(self.labwc_env))
        for key in ('WLR_RENDERER', 'GSK_RENDERER', 'WLR_NO_HARDWARE_CURSORS'):
            self.env.pop(key, None)
        # Relocate only the installed paths; use both production scripts verbatim otherwise.
        self.script = self.root / 'greeter-session'
        self.script.write_text((GREETER / 'greeter-session').read_text()
                               .replace('/usr/lib/andesite/', f'{self.bin}/')
                               .replace('/usr/share/andesite/greeter/', f'{GREETER}/')
                               .replace('/var/lib/greeter/', f'{self.root}/home/'))
        shutil.copy2(GREETER / 'greeter-session-run', self.bin / 'greeter-session-run')
        (self.bin / 'greeter-session-run').chmod(0o755)  # meson install_mode
        self.stub('gpu-check', '#!/bin/sh\nexit 0\n')
        self.stub('dbus-run-session', '#!/bin/sh\n[ "$1" = -- ] || exit 2\nshift\nexec "$@"\n')
        self.stub('andesite-session', '#!/bin/sh\nprintf "%s\\n" "$@" >"$CALLS"\n'
                  '[ -z "${TERM_CLIENT-}" ] || kill -TERM "$$"\nexit "${PROGRAM_STATUS:-0}"\n')
        # labwc 0.20 does not relay a startup or primary client's code; its own
        # process can also fail before starting the client (or after it ran).
        self.stub('labwc', '''#!/usr/bin/env python3
import os, shlex, subprocess, sys
if sys.argv[1:] == ['--exit']:
    sys.exit(0)
assert len(sys.argv) == 5 and sys.argv[1] == '-C' and sys.argv[3] in ('-s', '-S')
with open(os.environ['LABWC_ENV'], 'w') as f:
    for key in ('WLR_RENDERER', 'GSK_RENDERER', 'WLR_NO_HARDWARE_CURSORS'):
        f.write(f'{key}={os.environ.get(key, "")}\\n')
if not os.environ.get('NO_CLIENT'):
    subprocess.run(shlex.split(sys.argv[4]), check=False, timeout=3)
sys.exit(int(os.environ.get('DISPLAY_STATUS', 0)))
''')

    def stub(self, name, script):
        path = self.bin / name
        path.write_text(script)
        path.chmod(0o755)

    def check(self, expected, *args, **env):
        result = subprocess.run(['sh', self.script, *args], env=dict(self.env, **env),
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, expected, result.stderr)
        if 'NO_CLIENT' in env:
            self.assertFalse(self.calls.exists())
        else:
            program = 'andesite-setup' if args == ('setup',) else 'andesite-greeter'
            self.assertEqual(self.calls.read_text().splitlines(), ['greeter', f'/usr/bin/{program}'])
        self.assertEqual(list(self.runtime.iterdir()), [])

    def test_greeter_success(self):
        self.check(0)
        self.assertEqual(self.labwc_env.read_text().splitlines(),
                         ['WLR_RENDERER=', 'GSK_RENDERER=', 'WLR_NO_HARDWARE_CURSORS='])

    def test_hanging_gpu_check_falls_back_to_software(self):
        # The probe must be bounded well below this deadline, and the old
        # unbounded probe must time out here instead of reaching labwc.
        self.stub('gpu-check', '#!/bin/sh\nexec sleep 10\n')
        text = self.script.read_text()
        limit = int(re.search(r'timeout -k 1 (\d+) ', text)[1])
        self.assertTrue(10 <= limit <= 20, 'time for a slow disk, and still an end')
        self.script.write_text(text.replace(f'timeout -k 1 {limit} ', 'timeout -k 1 2 '))
        try:
            result = subprocess.run(['sh', self.script], env=self.env,
                                    capture_output=True, text=True, timeout=5)
        except subprocess.TimeoutExpired:
            self.fail('greeter-session waited for the hanging gpu-check')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.labwc_env.read_text().splitlines(), [
            'WLR_RENDERER=pixman',
            'GSK_RENDERER=cairo',
            'WLR_NO_HARDWARE_CURSORS=1',
        ])
        self.assertEqual(self.calls.read_text().splitlines(),
                         ['greeter', '/usr/bin/andesite-greeter'])
        self.assertEqual(list(self.runtime.iterdir()), [])

    def test_slow_gpu_check_keeps_graphics(self):
        # a hard disk or USB stick needs seconds to read Mesa for the first time
        self.stub('gpu-check', '#!/bin/sh\nsleep 3\nexit 0\n')
        self.check(0)
        self.assertEqual(self.labwc_env.read_text().splitlines(),
                         ['WLR_RENDERER=', 'GSK_RENDERER=', 'WLR_NO_HARDWARE_CURSORS='])

    def test_setup_failure_survives_normal_compositor_exit(self):
        self.check(7, 'setup', PROGRAM_STATUS='7')

    def test_signalled_client_is_not_a_clean_session(self):
        self.check(143, TERM_CLIENT='1')

    def test_compositor_failure_after_successful_client(self):
        self.check(9, DISPLAY_STATUS='9')

    def test_client_failure_wins_over_compositor_failure(self):
        self.check(5, PROGRAM_STATUS='5', DISPLAY_STATUS='9')

    def test_no_client_cannot_be_reported_as_success(self):
        self.check(1, NO_CLIENT='1')

    def test_compositor_failed_before_starting_client(self):
        self.check(9, NO_CLIENT='1', DISPLAY_STATUS='9')


if __name__ == '__main__':
    unittest.main()
