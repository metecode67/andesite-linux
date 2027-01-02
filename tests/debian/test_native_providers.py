"""A selected native-mapped provider records the same dependency as a direct name."""
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

from test_debian import deb
from archive import I386, Catalogue
from convert import System, settle, write
from resolve import Unavailable, resolve
from worker import With, local


class NativeProviders(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="quarry-native-providers.")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.catalogue = Catalogue(self.root / "catalogue.db", readonly=False)
        self.addCleanup(self.catalogue.db.close)

        # Reduced ordinary Debian Trixie metadata: the icon package provides
        # both aliases, and these consumers ask for the symbolic theme or awk.
        self.add("adwaita-icon-theme", "48.1-1", Architecture="all",
                 Depends="gtk-update-icon-cache, hicolor-icon-theme",
                 Provides="adwaita-icon-theme-full (= 48.1-1), gnome-icon-theme-symbolic")
        self.add("auto-multiple-choice-common", "1.7.0-3", Architecture="all",
                 Depends="gnome-icon-theme-symbolic")
        self.add("gawk", "1:5.2.1-2+b1", Provides="awk")
        self.add("mawk", "1.3.4.20250131-1", Provides="awk")
        self.add("python3-uno", "4:25.2.3-2+deb13u9", **{"Pre-Depends": "ucf, awk"})
        self.add("gawk", "1:5.2.1-2+b1", Architecture="i386", Provides="awk")
        self.add("mawk", "1.3.4.20250131-1", Architecture="i386", Provides="awk")

        # Generated controls exercise existing selection/architecture rules.
        self.add("theme-client", Depends="gnome-icon-theme-symbolic, libsample")
        self.add("both-theme", Depends="gnome-icon-theme-symbolic, adwaita-icon-theme")
        self.add("versioned-client", Depends="adwaita-icon-theme-full (= 48.1-1)")
        self.add("version-fallback", Depends="adwaita-icon-theme-full (>= 99)")
        self.add("synthetic-fallback", "99-1", Provides="adwaita-icon-theme-full (= 99)")
        self.add("unversioned-miss", Depends="gnome-icon-theme-symbolic (>= 1)")
        self.add("null-client", Depends="virtual-bus")
        self.add("dbus", Provides="virtual-bus")  # already satisfied with no native dependency
        self.add("libsample")
        self.add("awk-client", Architecture="i386", Depends="awk")
        self.catalogue.finish()

    def add(self, name, version="1.0-1", **fields):
        record = {"Package": name, "Version": version, "Architecture": "amd64",
                  "Filename": f"pool/{name}.deb", "Size": "1", "SHA256": "0" * 64,
                  "Description": "Fixture"} | fields
        i386 = record["Architecture"] == "i386"
        part = "main i386" if i386 else "main"
        self.catalogue.add(io.StringIO("".join(f"{k}: {v}\n" for k, v in record.items()) + "\n"),
                           "https://example.invalid", part, part, i386=i386)

    def test_symbolic_theme_alias_records_native_dependency(self):
        chosen, needs, native = resolve(self.catalogue, ["auto-multiple-choice-common"])
        self.assertEqual(set(chosen), {"auto-multiple-choice-common"})
        self.assertEqual(needs, {"auto-multiple-choice-common": []})
        self.assertEqual(native, {"auto-multiple-choice-common": {"adwaita-icon-theme"}})

    def test_native_awk_provider_order_and_predepends(self):
        self.assertEqual(self.catalogue.provider("awk", None, None)["name"], "gawk")
        chosen, needs, native = resolve(self.catalogue, ["python3-uno"])
        self.assertEqual(set(chosen), {"python3-uno"})
        self.assertEqual(needs, {"python3-uno": []})
        self.assertEqual(native, {"python3-uno": {"gawk"}})

    def test_32bit_provider_keeps_the_existing_native_mapping(self):
        self.assertEqual(self.catalogue.provider(I386 + "awk", None, None)["name"], I386 + "gawk")
        name = I386 + "awk-client"
        chosen, needs, native = resolve(self.catalogue, [name])
        self.assertEqual(set(chosen), {name})
        self.assertEqual(needs, {name: []})
        self.assertEqual(native, {name: {"gawk"}})

    def test_versioned_alias_selection_and_foreign_fallback_unchanged(self):
        chosen, needs, native = resolve(self.catalogue, ["versioned-client"])
        self.assertEqual(set(chosen), {"versioned-client"})
        self.assertEqual(needs, {"versioned-client": []})
        self.assertEqual(native, {"versioned-client": {"adwaita-icon-theme"}})
        chosen, needs, native = resolve(self.catalogue, ["version-fallback"])
        self.assertEqual(set(chosen), {"version-fallback", "synthetic-fallback"})
        self.assertEqual(needs["version-fallback"], ["synthetic-fallback"])
        self.assertEqual(native, {})
        with self.assertRaisesRegex(Unavailable, "gnome-icon-theme-symbolic"):
            resolve(self.catalogue, ["unversioned-miss"])

    def test_native_none_and_explicit_local_provider_unchanged(self):
        chosen, needs, native = resolve(self.catalogue, ["null-client"])
        self.assertEqual(set(chosen), {"null-client"})
        self.assertEqual(needs, {"null-client": []})
        self.assertEqual(native, {})
        rec = local(deb(self.root / "local-helper.deb",
                        {"Package": "local-helper", "Architecture": "all", "Version": "1.0-1",
                         "Provides": "gnome-icon-theme-symbolic"}, {}))
        source = With(self.catalogue, {"local-helper": rec})
        chosen, needs, native = resolve(source, ["auto-multiple-choice-common", "local-helper"])
        self.assertEqual(set(chosen), {"auto-multiple-choice-common", "local-helper"})
        self.assertEqual(needs["auto-multiple-choice-common"], ["local-helper"])
        self.assertEqual(native, {})

    def test_generated_metadata_has_one_native_dependency_and_foreign_library(self):
        self.assertEqual(resolve(self.catalogue, ["both-theme"])[2],
                         {"both-theme": {"adwaita-icon-theme"}})
        chosen, needs, native = resolve(self.catalogue, ["theme-client"])
        name = "theme-client"
        self.assertEqual(set(chosen), {name, "libsample"})
        self.assertEqual(needs[name], ["libsample"])
        self.assertEqual(native, {name: {"adwaita-icon-theme"}})
        unpacked = ({}, [], None)
        deps = settle(unpacked, chosen[name], native.get(name, ()), System(str(self.root)))
        self.assertEqual(deps, ["adwaita-icon-theme"])
        block = write(unpacked, chosen[name], [(n, chosen[n]["version"]) for n in needs[name]],
                      deps, "debian", self.root)
        file, = self.root.glob("*.qpk")
        data = subprocess.check_output(["zstd", "-dc", str(file)])
        with tarfile.open(fileobj=io.BytesIO(data)) as tar:
            info = tar.extractfile(".PKGINFO").read().decode()
        for text in (block, info):
            dependencies = [row for row in text.splitlines() if row.startswith("depend = ")]
            self.assertEqual(dependencies.count("depend = adwaita-icon-theme"), 1)
            self.assertEqual(len(dependencies), 2)
            self.assertTrue(any(row.startswith("depend = debian-libsample>=") for row in dependencies))
            self.assertFalse(any("debian-adwaita-icon-theme" in row for row in dependencies))


if __name__ == "__main__":
    unittest.main()
