"""GTK4 icon caches should be refreshed only when the optional theme exists."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/gtk4"
UPDATER = "/usr/bin/gtk4-update-icon-cache"
HELPER = "/usr/lib/andesite/gtk4-theme-cache-if-present"
ADWAITA = "/usr/share/icons/Adwaita"


def settings(path):
    values = {}
    for line in path.read_text().splitlines():
        if " = " not in line or line.startswith("#"):
            continue
        key, value = line.split(" = ", 1)
        values.setdefault(key, []).append(value)
    return values


class IconCacheTriggers(unittest.TestCase):
    def test_triggers_update_hicolor_and_adwaita(self):
        hicolor = settings(PACKAGE / "icon-cache.trigger")
        self.assertEqual(hicolor.get("path"), ["usr/share/icons/hicolor/"])
        self.assertEqual(hicolor.get("run"), [f"{UPDATER} -q -t -f /usr/share/icons/hicolor"])
        adwaita = settings(PACKAGE / "adwaita-icon-cache.trigger")
        self.assertEqual(adwaita.get("path"), ["usr/share/icons/Adwaita/"])
        self.assertEqual(adwaita.get("run"), [f"{HELPER} {UPDATER} {ADWAITA}"])

    def test_recipe_installs_both_triggers_and_helper(self):
        recipe = (PACKAGE / "recipe.sh").read_text()
        for name in ("icon-cache", "adwaita-icon-cache"):
            self.assertIn(f'"$RECIPE/{name}.trigger"', recipe)
            self.assertIn(f'"$PKG/usr/lib/quarry/triggers/{name}"', recipe)
        self.assertIn('install -Dm755 "$RECIPE/gtk4-theme-cache-if-present" "$PKG' + HELPER + '"', recipe)

    def run_adwaita_trigger(self, tmp, theme, status=0):
        log = tmp / "called"
        updater = tmp / "fake-updater"
        updater.write_text(
            '#!/bin/sh\n'
            'printf "%s\\n" "$@" > "$CALL_LOG"\n'
            '[ -d "$4" ] || exit 19\n'
            'exit "$UPDATE_STATUS"\n'
        )
        updater.chmod(0o755)
        log.unlink(missing_ok=True)

        # Model Quarry's fixed trigger argv in a private tree. Replace only the
        # exact updater and theme paths; never execute a real system updater.
        run, = settings(PACKAGE / "adwaita-icon-cache.trigger")["run"]
        replacements = {UPDATER: str(updater), ADWAITA: str(theme)}
        args = [replacements.get(arg, arg) for arg in shlex.split(run)]
        if args[0] == HELPER:
            args = ["sh", str(PACKAGE / "gtk4-theme-cache-if-present"), *args[1:]]
        else:
            self.assertEqual(args[0], str(updater))
        result = subprocess.run(
            args, cwd=tmp, env=dict(os.environ, CALL_LOG=str(log), UPDATE_STATUS=str(status)),
            capture_output=True, timeout=10,
        )
        return result.returncode, log.read_text().splitlines() if log.exists() else None

    def test_absent_theme_is_a_successful_noop(self):
        # Covers standalone GTK4 installation and theme removal.
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            theme = tmp / "optional theme"
            self.assertEqual(self.run_adwaita_trigger(tmp, theme), (0, None))
            theme.mkdir()
            theme.rmdir()
            self.assertEqual(self.run_adwaita_trigger(tmp, theme), (0, None))

    def test_existing_theme_receives_original_flags_and_status(self):
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            theme = tmp / "optional theme"
            theme.mkdir()
            expected = ["-q", "-t", "-f", str(theme)]
            self.assertEqual(self.run_adwaita_trigger(tmp, theme), (0, expected))
            self.assertEqual(self.run_adwaita_trigger(tmp, theme, 7), (7, expected))

    def test_unexpected_existing_path_does_not_hide_updater_failure(self):
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            theme = tmp / "optional theme"
            theme.touch()
            expected = ["-q", "-t", "-f", str(theme)]
            self.assertEqual(self.run_adwaita_trigger(tmp, theme), (19, expected))
            theme.unlink()
            theme.symlink_to(tmp / "missing target")
            self.assertEqual(self.run_adwaita_trigger(tmp, theme), (19, expected))


if __name__ == "__main__":
    unittest.main()
