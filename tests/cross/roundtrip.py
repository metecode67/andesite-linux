"""Opt-in network proof. Run as an ordinary user on an enabled Andesite desktop."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, "/usr/lib/andesite-cross")
from software import Backend


def check(distro, home):
    client = Backend()
    try:
        rows, _ = client.request(distro, "search", "htop")
        assert any(row["Package"] == "htop" for row in rows)
        _, state = client.request(distro, "install", "htop")
        print(distro, state["packages"]["htop"]["Version"], len(state["packages"]), "packages")
        cmd = home / ".local/bin" / (distro + "-htop")
        subprocess.run([cmd, "--version"], check=True)
        subprocess.run(["/usr/bin/andesite-cross", "run", distro, "htop", "--version"], check=True)
        desktop = home / "data/applications" / f"org.andesite.Cross.{distro}.htop.desktop"
        subprocess.run(["desktop-file-validate", desktop], check=True)
        client.request(distro, "update", "htop")
        client.request(distro, "remove", "htop")
        assert not os.path.lexists(cmd) and not os.path.lexists(desktop)
        assert not (home / "data/andesite-cross" / distro).exists()
    finally:
        client.close()


if __name__ == "__main__":
    if os.geteuid() == 0:
        raise SystemExit("Run as a desktop user")
    with tempfile.TemporaryDirectory() as folder:
        home = Path(folder)
        os.environ.update(HOME=folder, XDG_DATA_HOME=str(home / "data"),
                          XDG_CONFIG_HOME=str(home / "config"), XDG_CACHE_HOME=str(home / "cache"))
        for distribution in ("debian", "ubuntu"):
            check(distribution, home)
