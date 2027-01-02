#!/usr/bin/env python3
"""Exercise stage0 resumability after cleanup with stubbed build commands."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
TARGET = "x86_64-andesite-linux-musl"


class Stage0Resume(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-stage0-resume.")
        self.addCleanup(tmp.cleanup)
        self.top = Path(tmp.name)
        scripts = self.top / "bootstrap"
        scripts.mkdir()
        for name in ("common.sh", "stage0.sh"):
            shutil.copy2(TOP / "bootstrap" / name, scripts / name)
        shutil.copy2(TOP / "distro.conf", self.top / "distro.conf")
        (self.top / "packages/musl").mkdir(parents=True)
        (self.top / "packages/musl/0001-fixture.patch").write_text("fixture\n")

        self.build = self.top / "output"
        self.stage_dir = self.build / "stage0"
        self.work = self.build / "work/stage0"
        self.stamps = self.stage_dir / ".stamps"
        self.log = self.top / "calls.log"
        self.bin = self.top / "bin"
        self.bin.mkdir()
        self.write_executable(self.bin / "make", f"""#!/bin/sh
printf 'make %s (in %s)\\n' "$*" "${{PWD##*/}}" >> "$STAGE0_TEST_LOG"
""")
        self.write_executable(self.bin / "patch", f"""#!/bin/sh
printf 'patch (in %s)\\n' "${{PWD##*/}}" >> "$STAGE0_TEST_LOG"
""")
        self.write_executable(self.bin / f"{TARGET}-g++", f"""#!/bin/sh
printf 'g++ %s (in %s)\\n' "$*" "${{PWD##*/}}" >> "$STAGE0_TEST_LOG"
out=
while [ $# -gt 0 ]; do
    if [ "$1" = -o ]; then out=$2; shift 2; else shift; fi
done
if [ -n "$out" ]; then
    printf '#!/bin/sh\\nexit 0\\n' > "$out"
    chmod +x "$out"
fi
""")
        self.write_executable(self.bin / f"{TARGET}-readelf", f"""#!/bin/sh
printf 'readelf %s (in %s)\\n' "$*" "${{PWD##*/}}" >> "$STAGE0_TEST_LOG"
printf 'Type: DYN\\n/lib/ld-musl-x86_64.so.1\\n'
""")
        self.prepare_sources()
        self.stamps.mkdir(parents=True)
        for name in ("headers", "binutils"):
            (self.stamps / name).touch()
        target_lib = self.stage_dir / TARGET / "lib"
        target_lib.mkdir(parents=True)
        (target_lib / "libgcc_s.so.1").write_text("gcc_s\n")
        (target_lib / "libstdc++.so.6").write_text("stdc++\n")
        sysroot_lib = self.stage_dir / "sysroot/usr/lib"
        sysroot_lib.mkdir(parents=True)
        self.write_executable(sysroot_lib / "libc.so", "#!/bin/sh\nexit 0\n")

    def write_executable(self, path, text):
        path.write_text(text)
        path.chmod(0o755)

    def source(self, name, files):
        tree = self.top / "trees" / name
        tree.mkdir(parents=True)
        for filename, (content, mode) in files.items():
            path = tree / filename
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
            path.chmod(mode)
        archive = self.top / "trees" / f"{name}.tar"
        with tarfile.open(archive, "w") as tar:
            tar.add(tree, arcname=name)
        data = archive.read_bytes()
        cache = self.build / "sources" / archive.name
        cache.parent.mkdir(parents=True, exist_ok=True)
        cache.write_bytes(data)
        return f"{archive.name} {archive.as_uri()} {hashlib.sha256(data).hexdigest()}"

    def prepare_sources(self):
        def configure(name):
            return f"""#!/bin/sh
printf '{name} %s (in %s)\\n' "$*" "${{PWD##*/}}" >> "$STAGE0_TEST_LOG"
"""
        lines = [
            self.source("gcc-1", {
                "configure": (configure("gcc-configure"), 0o755),
                "gcc/config/i386/t-linux64": ("m64=../lib64\n", 0o644),
            }),
            self.source("gmp-1", {"configure": ("#!/bin/sh\nexit 0\n", 0o644)}),
            self.source("mpfr-1", {"fixture": ("mpfr\n", 0o644)}),
            self.source("mpc-1", {"fixture": ("mpc\n", 0o644)}),
            self.source("musl-1", {"configure": (configure("musl-configure"), 0o755)}),
        ]
        (self.top / "bootstrap/sources.list").write_text("\n".join(lines) + "\n")

    def run_stage0(self):
        env = {**os.environ, "MAKEFLAGS": "", "ANDESITE_BUILD": str(self.build),
               "ANDESITE_JOBS": "1", "STAGE0_TEST_LOG": str(self.log),
               "PATH": str(self.bin) + os.pathsep + os.environ["PATH"]}
        result = subprocess.run([str(self.top / "bootstrap/stage0.sh")], cwd=self.top,
                                env=env, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def rerun(self, *names):
        for name in names:
            (self.stamps / name).unlink(missing_ok=True)
        before = self.log.read_text() if self.log.exists() else ""
        self.run_stage0()
        return self.log.read_text()[len(before):]

    def test_resume_after_cleanup_does_not_rebuild_gcc_pass1(self):
        self.run_stage0()
        added = self.rerun("musl", "gcc-pass2", "check", "cleanup")
        self.assertTrue((self.stamps / "cleanup").exists())
        self.assertTrue((self.work / "gcc").is_dir())
        self.assertTrue((self.work / "gcc-build").is_dir())
        self.assertNotIn("all-gcc", added)
        self.assertNotIn("install-gcc", added)
        self.assertNotIn("gcc-configure", added)
        self.assertIn("make MAKEINFO=true all (in gcc-build)", added)
        self.assertIn("make MAKEINFO=true install (in gcc-build)", added)
        self.assertIn("musl-configure", added)

        added = self.rerun("libgcc-static", "musl", "gcc-pass2", "check", "cleanup")
        self.assertNotIn("all-gcc", added)
        self.assertNotIn("gcc-configure", added)
        self.assertIn("musl-configure", added)
        self.assertIn("make MAKE=make enable_shared=no MAKEINFO=true all-target-libgcc (in gcc-build)", added)
        self.assertIn("make MAKE=make enable_shared=no MAKEINFO=true install-target-libgcc (in gcc-build)", added)
        self.assertIn("make MAKEINFO=true all (in gcc-build)", added)
        self.assertTrue((self.work / "gcc-build").is_dir())


if __name__ == "__main__":
    unittest.main()
