#!/usr/bin/env python3
"""F2: a menu package must bring the program that its menu entry starts."""
import unittest

from test_debian import resolve


class Catalogue:
    """Only metadata is needed to test the dependency chooser."""

    def __init__(self):
        self.records = {}

    def add(self, name, depends="", shared=False, version="1"):
        self.records[name] = dict(name=name, version=version, predepends="", depends=depends,
                                  shared=shared)

    def get(self, name):
        return self.records.get(name)

    def provider(self, name, op, version):
        return None

    def has_app(self, name):
        return name == "doublecmd-common" or name.startswith("lazarus-ide-")


class Beside(unittest.TestCase):
    def commander(self):
        c = Catalogue()
        # Debian 13 and Ubuntu 26.04: common owns doublecmd.desktop and the
        # command symlink. Common only recommends one backend; the mutually
        # exclusive backends depend on the matching common version.
        c.add("doublecmd-common", shared=True, version="1.1.22-1")
        for backend in ("doublecmd-gtk", "doublecmd-qt"):
            c.add(backend, depends="doublecmd-common (= 1.1.22-1)", version="1.1.22-1")
        return c

    def lazarus(self, release="4.0", prefix=""):
        c = Catalogue()
        common = prefix + "lazarus-ide-" + release
        c.add(common, version=release + "+dfsg-3")
        for widgetset in ("gtk2", "qt5"):
            c.add(f"{prefix}lazarus-ide-{widgetset}-{release}", depends=f"lazarus-ide-{release}",
                  version=release + "+dfsg-3+b1")
        return c

    def test_doublecmd_menu_brings_one_backend(self):
        c = self.commander()
        chosen, needs, _ = resolve.resolve(c, ["doublecmd-common"])
        self.assertEqual(set(chosen), {"doublecmd-common", "doublecmd-gtk"})
        self.assertEqual(needs["doublecmd-common"], ["doublecmd-gtk"])
        self.assertEqual(needs["doublecmd-gtk"], ["doublecmd-common"])

    def test_doublecmd_respects_chosen_qt_backend(self):
        c = self.commander()
        # Directly chosen and indirectly chosen (late declared alternatives).
        c.add("tool", depends="doublecmd-qt | doublecmd-gtk")
        for wanted in (["doublecmd-qt"], ["doublecmd-common", "doublecmd-qt"],
                       ["doublecmd-common", "tool"]):
            with self.subTest(wanted=wanted):
                chosen, needs, _ = resolve.resolve(c, wanted)
                self.assertIn("doublecmd-qt", chosen)
                self.assertNotIn("doublecmd-gtk", chosen)
                self.assertEqual(needs["doublecmd-common"], ["doublecmd-qt"])

    def test_doublecmd_matching_common_version(self):
        c = self.commander()
        # GTK in the index is from a newer source version and cannot use this
        # common package. Choose Qt even though GTK is nominally preferred.
        c.add("doublecmd-gtk", depends="doublecmd-common (= 2)", version="2")
        chosen, needs, _ = resolve.resolve(c, ["doublecmd-common"])
        self.assertEqual(set(chosen), {"doublecmd-common", "doublecmd-qt"})
        self.assertEqual(needs["doublecmd-common"], ["doublecmd-qt"])
        del c.records["doublecmd-qt"]
        with self.assertRaisesRegex(resolve.Unavailable, "doublecmd-common needs a matching backend"):
            resolve.resolve(c, ["doublecmd-common"])

    def test_doublecmd_shared_menu_and_i386(self):
        c = self.commander()
        c.add("i386-doublecmd-qt", depends="doublecmd-common (= 1.1.22-1)")
        chosen, needs, _ = resolve.resolve(c, ["i386-doublecmd-qt"])
        self.assertEqual(set(chosen), {"i386-doublecmd-qt", "doublecmd-common"})
        self.assertEqual(needs["doublecmd-common"], ["i386-doublecmd-qt"])
        # An otherwise available 32-bit backend isn't brought in for an
        # ordinary menu request when no 32-bit backend was selected.
        chosen, _, _ = resolve.resolve(c, ["doublecmd-common"])
        self.assertEqual(set(chosen), {"doublecmd-common", "doublecmd-gtk"})

    def test_amd64_request_uses_the_explicit_i386_backend(self):
        c = self.commander()
        c.add("i386-doublecmd-qt", depends="doublecmd-common (= 1.1.22-1)")
        c.add("commander-client", depends="doublecmd-qt:i386")
        chosen, needs, _ = resolve.resolve(c, ["doublecmd-common", "commander-client"])
        self.assertEqual(set(chosen), {"commander-client", "doublecmd-common", "i386-doublecmd-qt"})
        self.assertEqual(needs["commander-client"], ["i386-doublecmd-qt"])
        self.assertEqual(needs["doublecmd-common"], ["i386-doublecmd-qt"])

    def test_i386_request_uses_the_explicit_amd64_ide(self):
        c = self.lazarus()
        c.records.update(self.lazarus(prefix="i386-").records)
        c.add("i386-ide-client", depends="lazarus-ide-qt5-4.0:amd64")
        chosen, needs, _ = resolve.resolve(c, ["i386-ide-client"])
        self.assertEqual(set(chosen), {"i386-ide-client", "lazarus-ide-4.0", "lazarus-ide-qt5-4.0"})
        self.assertEqual(needs["i386-ide-client"], ["lazarus-ide-qt5-4.0"])
        self.assertEqual(needs["lazarus-ide-4.0"], ["lazarus-ide-qt5-4.0"])

    def test_lazarus_versioned_menu(self):
        # The common package has the desktop entry and startlazarus. The
        # backend package owns the actual IDE and its alternatives link.
        for version in ("4.0", "4.4"):
            c = self.lazarus(version)
            common = "lazarus-ide-" + version
            gtk = "lazarus-ide-gtk2-" + version
            chosen, needs, _ = resolve.resolve(c, [common])
            self.assertEqual(set(chosen), {common, gtk})
            self.assertEqual(needs[common], [gtk])

    def test_lazarus_preserves_existing_or_alternative_qt(self):
        c = self.lazarus()
        c.add("lazarus-ide", depends="lazarus-ide-qt5-4.0 | lazarus-ide-gtk2-4.0")
        for wanted in (["lazarus-ide-qt5-4.0"], ["lazarus-ide-4.0", "lazarus-ide"]):
            chosen, needs, _ = resolve.resolve(c, wanted)
            self.assertIn("lazarus-ide-qt5-4.0", chosen)
            self.assertNotIn("lazarus-ide-gtk2-4.0", chosen)
            self.assertEqual(needs["lazarus-ide-4.0"], ["lazarus-ide-qt5-4.0"])

    def test_lazarus_i386_and_no_backend(self):
        c = self.lazarus("4.4", "i386-")
        common, gtk = "i386-lazarus-ide-4.4", "i386-lazarus-ide-gtk2-4.4"
        chosen, needs, _ = resolve.resolve(c, [common])
        self.assertEqual(set(chosen), {common, gtk})
        self.assertEqual(needs[common], [gtk])
        del c.records[gtk]
        del c.records["i386-lazarus-ide-qt5-4.4"]
        with self.assertRaisesRegex(resolve.Unavailable, "i386-lazarus-ide-4.4 needs a matching backend"):
            resolve.resolve(c, [common])

    def test_konsole_part_is_already_required(self):
        c = Catalogue()
        # Trixie yakuake already names konsole-kpart in its hard dependencies.
        # Do not infer a need for the standalone Konsole terminal or its
        # session service from a crash with no plugin-loading trace.
        c.add("yakuake", depends="konsole-kpart (>= 24.08~)")
        c.add("konsole-kpart", version="4:25.04.2-1")
        c.add("konsole")
        c.add("kglobalacceld")
        chosen, needs, _ = resolve.resolve(c, ["yakuake"])
        self.assertEqual(set(chosen), {"yakuake", "konsole-kpart"})
        self.assertEqual(needs["yakuake"], ["konsole-kpart"])

    def test_menu_backend_and_video_driver_choices_coexist(self):
        # Resolve the menu after the player dependencies. The video driver's
        # companion rule must neither discard the pending menu nor cross ABIs.
        for prefix in ("", "i386-"):
            for graphics in (False, True):
                with self.subTest(prefix=prefix, graphics=graphics):
                    c = self.commander()
                    c.add(prefix + "player", depends="libva2, libgl1" if graphics else "libva2")
                    for arch in ("", "i386-"):
                        for lib in ("libva2", "libgl1", "libgl1-mesa-dri", "va-driver-all"):
                            c.add(arch + lib)
                    chosen, needs, _ = resolve.resolve(c, ["doublecmd-common", prefix + "player"])
                    self.assertEqual(needs["doublecmd-common"], ["doublecmd-gtk"])
                    self.assertEqual(needs["doublecmd-gtk"], ["doublecmd-common"])
                    driver = prefix + "va-driver-all"
                    self.assertEqual(needs[prefix + "libva2"], [driver] if graphics else [])
                    self.assertEqual({n for n in chosen if n.endswith("va-driver-all")},
                                     {driver} if graphics else set())

    def test_late_backend_driver_requires_matching_mesa(self):
        for mesa in ("libgl1", "libgl1:i386"):
            with self.subTest(mesa=mesa):
                c = self.commander()
                c.add("doublecmd-gtk", depends="doublecmd-common, libva2, " + mesa)
                for arch in ("", "i386-"):
                    c.add(arch + "libgl1")
                    c.add(arch + "libgl1-mesa-dri")
                c.add("libva2")
                c.add("va-driver-all", depends="decoder")
                c.add("decoder")
                chosen, needs, _ = resolve.resolve(c, ["doublecmd-common"])
                matches = mesa == "libgl1"
                self.assertIn(("" if matches else "i386-") + "libgl1-mesa-dri", chosen)
                self.assertEqual(needs["libva2"], ["va-driver-all"] if matches else [])
                self.assertEqual("decoder" in chosen, matches)

    def test_unrelated_package_never_gets_backends(self):
        c = self.commander()
        c.add("unrelated")
        self.assertEqual(set(resolve.resolve(c, ["unrelated"])[0]), {"unrelated"})


if __name__ == "__main__":
    unittest.main()
