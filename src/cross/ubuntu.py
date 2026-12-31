ORIGIN = "Ubuntu"
KEYS = ("u/ubuntu-keyring/ubuntu-keyring_2023.11.28.1-0.2_all.deb", 14132,
        "b2e7ed48431bf9e7978ae810bbdaf253093570d6e3f864e575b7c13554b81174",
        "./usr/share/keyrings/ubuntu-archive-keyring.gpg")
BASE = "https://archive.ubuntu.com/ubuntu"
SOURCES = (
    (BASE, "noble", "noble", 5 * 366),
    (BASE, "noble-updates", "noble", 10),
    (BASE, "noble-security", "noble", 10),
)
