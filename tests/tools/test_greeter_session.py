"""Exercise the same outer greeter-session exit status sessiond waits for."""
import os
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
        self.env_out = self.root / 'environment'
        self.env = dict(os.environ, PATH=f'{self.bin}:/usr/bin:/bin',
                        XDG_RUNTIME_DIR=str(self.runtime), CALLS=str(self.calls),
                        ENV_OUT=str(self.env_out))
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
        self.stub('gpu-check', '#!/bin/sh\nexit "${GPU_CHECK_STATUS:-0}"\n')
        self.stub('dbus-run-session', '#!/bin/sh\n[ "$1" = -- ] || exit 2\nshift\nexec "$@"\n')
        self.stub('andesite-session', '#!/bin/sh\nprintf "%s\\n" "$@" >"$CALLS"\n'
                  'printf "WLR_RENDERER=%s\\nGSK_RENDERER=%s\\nWLR_NO_HARDWARE_CURSORS=%s\\n"'
                  ' "${WLR_RENDERER-<unset>}" "${GSK_RENDERER-<unset>}" "${WLR_NO_HARDWARE_CURSORS-<unset>}" >"$ENV_OUT"\n'
                  '[ -z "${TERM_CLIENT-}" ] || kill -TERM "$$"\nexit "${PROGRAM_STATUS:-0}"\n')
        # labwc 0.20 does not relay a startup or primary client's code; its own
        # process can also fail before starting the client (or after it ran).
        self.stub('labwc', '''#!/usr/bin/env python3
import os, shlex, subprocess, sys
if sys.argv[1:] == ['--exit']:
    sys.exit(0)
assert len(sys.argv) == 5 and sys.argv[1] == '-C' and sys.argv[3] in ('-s', '-S')
if not os.environ.get('NO_CLIENT'):
    subprocess.run(shlex.split(sys.argv[4]), check=False, timeout=3)
sys.exit(int(os.environ.get('DISPLAY_STATUS', 0)))
''')

    def stub(self, name, script):
        path = self.bin / name
        path.write_text(script)
        path.chmod(0o755)

    def program_env(self):
        env = {}
        for line in self.env_out.read_text().splitlines():
            key, value = line.split('=', 1)
            env[key] = value
        return env

    def check(self, expected, *args, **env):
        result = subprocess.run(['sh', self.script, *args], env=dict(self.env, **env),
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, expected, result.stderr)
        if 'NO_CLIENT' in env:
            self.assertFalse(self.calls.exists())
            self.assertFalse(self.env_out.exists())
        else:
            program = 'andesite-setup' if args == ('setup',) else 'andesite-greeter'
            self.assertEqual(self.calls.read_text().splitlines(), ['greeter', f'/usr/bin/{program}'])
        self.assertEqual(list(self.runtime.iterdir()), [])

    def test_greeter_success(self):
        self.check(0)

    def test_gpu_check_failure_exports_software_rendering_fallback(self):
        self.check(0, GPU_CHECK_STATUS='1', WLR_RENDERER='caller-wlr',
                   GSK_RENDERER='caller-gsk', WLR_NO_HARDWARE_CURSORS='0')
        self.assertEqual(self.program_env(), {
            'WLR_RENDERER': 'pixman',
            'GSK_RENDERER': 'cairo',
            'WLR_NO_HARDWARE_CURSORS': '1',
        })

    def test_gpu_check_success_keeps_caller_rendering_environment(self):
        self.check(0)
        self.assertEqual(self.program_env(), {
            'WLR_RENDERER': '<unset>',
            'GSK_RENDERER': '<unset>',
            'WLR_NO_HARDWARE_CURSORS': '<unset>',
        })
        self.check(0, WLR_RENDERER='wayland', GSK_RENDERER='gl', WLR_NO_HARDWARE_CURSORS='0')
        self.assertEqual(self.program_env(), {
            'WLR_RENDERER': 'wayland',
            'GSK_RENDERER': 'gl',
            'WLR_NO_HARDWARE_CURSORS': '0',
        })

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
