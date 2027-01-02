"""Validate the installer profiles against the recipes and expected package sets.

The image and installer tests only build fake indexes from whatever these files
contain. This test catches typos, duplicates, missing base packages and
accidental profile divergence before an image build fails.
"""
from collections import Counter
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
PROFILES = TOP / "src/installer/profiles"
PROFILE_NAMES = ("minimal", "standard", "desktop")
DESKTOP_ADDITIONS = {"desktop", "andesite-greeter", "andesite-app-icons"}
REQUIRED_BASE_PACKAGES = {
    "base", "linux", "grub", "efibootmgr", "intel-ucode", "linux-firmware",
    "andesite-splash", "wireless-regdb",
}

sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def read_profile(name):
    packages = []
    for line in (PROFILES / name).read_text().splitlines():
        packages.extend(line.partition("#")[0].split())
    return packages


class InstallerProfiles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.profiles = {name: read_profile(name) for name in PROFILE_NAMES}

    def test_profiles_are_nonempty_and_duplicate_free(self):
        for name, packages in self.profiles.items():
            with self.subTest(profile=name):
                self.assertTrue(packages, f"{name} profile is empty")
                counts = Counter(packages)
                duplicates = sorted(package for package, count in counts.items() if count > 1)
                self.assertEqual(duplicates, [], f"{name} has duplicate packages: {duplicates}")

    def test_profiles_are_ordered_with_only_the_expected_desktop_additions(self):
        minimal = set(self.profiles["minimal"])
        standard = set(self.profiles["standard"])
        desktop = set(self.profiles["desktop"])
        self.assertLessEqual(
            minimal, standard,
            f"minimal is not a subset of standard: {sorted(minimal - standard)}",
        )
        self.assertLessEqual(
            standard, desktop,
            f"standard is not a subset of desktop: {sorted(standard - desktop)}",
        )
        self.assertEqual(
            desktop - standard, DESKTOP_ADDITIONS,
            f"desktop adds {sorted(desktop - standard)} to standard, expected {sorted(DESKTOP_ADDITIONS)}",
        )

    def test_every_package_resolves_to_a_recipe_subpackage_provide_or_app_icons(self):
        known = andesite.PackageNames()
        for recipe_name in andesite.all_recipes():
            known.add_recipe(andesite.Recipe(recipe_name))

        for profile, packages in self.profiles.items():
            for package in packages:
                with self.subTest(profile=profile, package=package):
                    if package == andesite.APP_ICONS:
                        continue
                    self.assertIsNotNone(
                        known.find(package),
                        f"{profile}: {package} is not a recipe, subpackage, declared provide "
                        f"or the generated {andesite.APP_ICONS} package",
                    )

    def test_every_profile_retains_the_base_kernel_loader_and_firmware_packages(self):
        for profile, packages in self.profiles.items():
            with self.subTest(profile=profile):
                missing = REQUIRED_BASE_PACKAGES - set(packages)
                self.assertFalse(
                    missing,
                    f"{profile} is missing required base packages: {sorted(missing)}",
                )


if __name__ == "__main__":
    unittest.main()
