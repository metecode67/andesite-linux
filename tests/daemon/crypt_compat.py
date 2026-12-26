"""SHA-512 password hashes through openssl; Python no longer has crypt."""
import subprocess


def sha512(password, salt="saltsalt"):
    return subprocess.run(["openssl", "passwd", "-6", "-salt", salt, "-stdin"], input=password + "\n", capture_output=True,
                          text=True, check=True).stdout.strip()


def check(password, stored):
    """Verify with libcrypt, which also knows rounds=."""
    import ctypes
    import ctypes.util
    lib = ctypes.CDLL(ctypes.util.find_library("crypt") or "libcrypt.so.1")
    lib.crypt.restype = ctypes.c_char_p
    return lib.crypt(password.encode(), stored.encode()) == stored.encode()
