"""Opt-in live Debian test. Needs two zstd revisions in the signed catalogues."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/cross"))
from deb import compare
from exports import Exports
from launch import command, environment, store_for
from packages import change
from software import Backend


class Previous:
    """Seed a clean test tree with an older authenticated record. Never run it."""

    def __init__(self, index):
        self.index = index
        latest = index.get("zstd")
        self.previous = next((dict(row) for row in index.db.execute(
            "SELECT * FROM packages WHERE Package='zstd'")
            if compare(row["Version"], latest["Version"]) < 0), None)
        if not self.previous:
            raise SystemExit("Cannot exercise an upgrade with one signed zstd version")

    def get(self, name):
        return self.previous if name == "zstd" else self.index.get(name)

    def provider(self, *args):
        return self.index.provider(*args)


def binary_digest(program):
    with program.open("rb") as file:
        return hashlib.file_digest(file, "sha256").digest()


def check(home):
    store = store_for("debian")
    client = Backend()
    try:
        seed = Previous(client.index("debian"))
        initial = change(store, "install", "zstd", seed, Exports("debian"))
        old = initial["packages"]["zstd"]
        generation = store.current.resolve()
        root = store.current / "files"
        program = root / "usr/bin/zstd"
        before = binary_digest(program)
        _, updated = client.request("debian", "update", "zstd")
        new = updated["packages"]["zstd"]
        assert compare(new["Version"], old["Version"]) > 0
        assert old["SHA256"] != new["SHA256"] == client.index("debian").get("zstd")["SHA256"]
        assert not generation.exists()
        print(old["Version"], "->", new["Version"], "executable changed:", before != binary_digest(program))

        def run(flag, data):
            args = command(root, program, ["zstd", "-q", flag])
            return subprocess.run(args, input=data, stdout=subprocess.PIPE, check=True,
                                  env=environment(root, "debian", program)).stdout

        data = b"Andesite signed upgrade\n" * 2048
        assert run("-dc", run("-c", data)) == data
        client.request("debian", "remove", "zstd")
        assert not store.path.exists() and not os.path.lexists(home / ".local/bin/debian-zstd")
        print("Compression, decompression and removal passed")
    finally:
        client.close()


if __name__ == "__main__":
    if os.geteuid() == 0 or not __debug__:
        raise SystemExit("Run as a desktop user with assertions enabled")
    with tempfile.TemporaryDirectory() as folder:
        home = Path(folder)
        os.environ.update(HOME=folder, XDG_DATA_HOME=str(home / "data"),
                          XDG_CONFIG_HOME=str(home / "config"), XDG_CACHE_HOME=str(home / "cache"))
        check(home)
