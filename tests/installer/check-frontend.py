"""Run the GTK installer against a fake backend in a private display and bus."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

# The progress page is reached via the existing setup preview switch. It
# must rescan disks after failure, even if the backend printed DONE first.
BACKEND = r"""#!/bin/sh
set -eu
case "$1" in
--disks)
    printf '/dev/test\t8589934592\tTest disk\t\n'
    touch "$RESCANNED"
    ;;
--answers)
    cat >/dev/null
    printf 'PROGRESS 30 Testing\n%s\n' "$RESPONSE"
    exit "$STATUS"
    ;;
*) exit 2 ;;
esac
"""


def check_failure(build, response, status):
    with tempfile.TemporaryDirectory() as tmp:
        backend = Path(tmp) / "installer-test"
        backend.write_text(BACKEND)
        backend.chmod(0o755)
        marker = Path(tmp) / "rescanned"
        env = dict(os.environ, ANDESITE_INSTALL=str(backend), ANDESITE_SETUP_PAGE="progress",
                   RESCANNED=str(marker), RESPONSE=response, STATUS=str(status),
                   GSETTINGS_SCHEMA_DIR=str(build / "data"), GSETTINGS_BACKEND="memory",
                   G_DEBUG="fatal-criticals", GTK_A11Y="none", GSK_RENDERER="cairo")
        with subprocess.Popen([build / "setup/andesite-installer"], env=env) as app:
            try:
                deadline = time.monotonic() + 15
                while not marker.exists():
                    if app.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError(f"no disk rescan after {response!r} and exit {status}")
                    time.sleep(0.05)
            finally:
                app.terminate()
                try:
                    app.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    app.kill()
        print(f"Rescanned after {response!r} and exit {status}")


if __name__ == "__main__":
    for line, rc in (("DONE", 1), ("ERROR Could not install", 0), ("PROGRESS 95 Finishing", 0)):
        check_failure(Path(sys.argv[1]).resolve(), line, rc)
