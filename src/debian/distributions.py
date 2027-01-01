"""Where the packages come from. Andesite has the libraries of one distribution at a time: both use
the directory /usr/lib/x86_64-linux-gnu. /etc/quarry-debian.conf chooses."""
import configparser
from dataclasses import dataclass


@dataclass(frozen=True)
class Distribution:
    title: str
    origin: str      # as the signed Release file says it
    keyring: str
    sources: tuple   # (address, suite, code name, days until the index is too old)
    components: tuple


def _debian(code):
    main, security = "https://deb.debian.org/debian", "https://security.debian.org/debian-security"
    return ((main, code, code, 180), (main, code + "-updates", code + "-updates", 180),
            (security, code + "-security", code + "-security", 30))


def _ubuntu(code):
    base = "http://archive.ubuntu.com/ubuntu"  # it has no https; the signature is what counts
    return ((base, code, code, 5 * 366), (base, code + "-updates", code, 90), (base, code + "-security", code, 90))


KEYS = "/usr/share/quarry-debian/"
KNOWN = {
    "debian-13": Distribution("Debian 13", "Debian", KEYS + "debian-archive-keyring.pgp", _debian("trixie"), ("main",)),
    "ubuntu-26.04": Distribution("Ubuntu 26.04", "Ubuntu", KEYS + "ubuntu-archive-keyring.gpg", _ubuntu("resolute"), ("main", "universe")),
}


def configured(path="/etc/quarry-debian.conf"):
    conf = configparser.ConfigParser()
    conf.read_dict({"source": {"distribution": "debian-13"}})
    conf.read(path)
    name = conf["source"]["distribution"]
    if name not in KNOWN:
        raise ValueError(f"{path}: unknown distribution {name}; known are {', '.join(KNOWN)}")
    return name, KNOWN[name]
