#!/usr/bin/env python3
"""Tests of andesited on a private bus, with a scratch root and callers of several users.

usage: test_andesited.py [unittest arguments]     (as root)
ANDESITED  the daemon, QUARRY  the package manager
"""
import crypt_compat
from fixture_diagnostics import creation_diagnostics, wrap_creation_helper
from fixture_useradd import SKELETON_FILE, SKELETON_CONTENT, write_useradd_defaults
from concurrent.futures import ThreadPoolExecutor
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
TOP = HERE.parents[1]
sys.path[:0] = [str(TOP / "tests/quarry")]
ANDESITED = os.environ.get("ANDESITED", str(TOP / "build/test/shell/daemon/andesited"))
QUARRY = os.environ.get("QUARRY", str(TOP / "build/host/bin/quarry"))



def with_bindings():
    """A Python that has the GObject and D-Bus bindings, which need not be the one running this."""
    for p in ["/usr/bin/python3"] + sorted(map(str, Path("/usr/bin").glob("python3.*[0-9]"))) + [sys.executable]:
        if Path(p).exists() and not subprocess.run([p, "-Ic", "import gi, dbus"], capture_output=True).returncode:
            return p
    sys.exit("no Python with the gi and dbus modules")


PY = with_bindings()
CLIENT = (HERE / "client.py").read_text()  # its users need not be able to read this directory
ANNA, BEN, DAEMON = 1000, 1001, 33  # an administrator, a user, a system account

BUS = """<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>system</type><listen>unix:path={dir}/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow user="*"/><allow own="*"/><allow send_type="method_call"/><allow send_type="signal"/>
<allow send_requested_reply="true"/><allow receive_type="method_call"/><allow receive_type="method_return"/><allow receive_type="error"/>
<allow receive_type="signal"/></policy></busconfig>"""


class CallError(Exception):
    def __init__(self, name, text):
        super().__init__(f"{name}: {text}")
        self.name, self.text = name, text


class Client:
    def __init__(self, uid, address):
        self.p = subprocess.Popen(["setpriv", f"--reuid={uid}", f"--regid={uid}", "--clear-groups", PY, "-I", "-c", CLIENT, address],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.name = json.loads(self.p.stdout.readline())

    def _do(self, *a):
        self.p.stdin.write(json.dumps(a) + "\n")
        self.p.stdin.flush()
        r = json.loads(self.p.stdout.readline())
        if r[0] == "error":
            raise CallError(*r[1:])
        return r[1]

    def call(self, method, sig="", *args, path=None):
        iface, _, m = method.rpartition(".")
        r = self._do("call", path, iface, m, f"({sig})" if sig else "", args)
        return r[0] if len(r) == 1 else r

    def batch(self, method, sig, *rows):
        iface, _, m = method.rpartition(".")
        return self._do("batch", iface, m, f"({sig})", rows)

    def get(self, prop, path=None):
        iface, _, p = prop.rpartition(".")
        return self._do("get", path, iface, p)

    def signals(self, seconds=0.3):
        return self._do("signals", seconds)

    def close(self):
        self.p.stdin.close()
        self.p.wait()
        self.p.stdout.close()


def png(w=64, h=64):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) + \
        chunk(b"IDAT", zlib.compress(b"\0" * (w + 1) * h)) + chunk(b"IEND", b"")


@unittest.skipUnless(os.geteuid() == 0, "needs root")
class Base(unittest.TestCase):
    live = first_start = False
    wrapper = ()  # goes before the daemon's command

    def setUp(self):
        self.t = Path(tempfile.mkdtemp(prefix="andesited-test."))
        self.t.chmod(0o755)
        self.addCleanup(shutil.rmtree, self.t, True)
        self.root, self.bin = self.t / "root", self.t / "bin"
        self.bin.mkdir()
        self.make_root()
        self.prepare()
        (self.t / "bus.conf").write_text(BUS.format(dir=self.t))
        self.address = f"unix:path={self.t}/bus"
        self.spawn("dbus-daemon", f"--config-file={self.t}/bus.conf", "--nofork")
        self.wait(lambda: (self.t / "bus").exists())
        self.log = open(self.t / "log", "w+")
        self.addCleanup(self.log.close)
        self.before_daemon()
        self.d = self.spawn(*self.wrapper, ANDESITED, "--session", "--root", self.root, "--bin", self.bin, stderr=self.log, env=dict(
            os.environ, DBUS_SESSION_BUS_ADDRESS=self.address, G_MESSAGES_DEBUG="", ASAN_OPTIONS="detect_leaks=0", UBSAN_OPTIONS="halt_on_error=1"))
        self.addCleanup(self.check_daemon)
        self.anna, self.ben = self.client(ANNA), self.client(BEN)
        self.wait(self.ready)

    def ready(self):
        try:
            return self.anna.get("Host.OsName")
        except CallError:
            return False

    def check_daemon(self):
        self.assertIsNone(self.d.poll(), "the daemon died:\n" + (self.t / "log").read_text()[-3000:])
        text = (self.t / "log").read_text()
        for bad in ("CRITICAL", "runtime error", "Sanitizer", "not implemented"):
            self.assertNotIn(bad, text)

    def prepare(self):
        pass

    def before_daemon(self):
        pass

    def spawn(self, *argv, **kw):
        p = subprocess.Popen([str(a) for a in argv], **kw)

        def stop():
            p.terminate()
            p.wait()
            if p.stdout:
                p.stdout.close()
        self.addCleanup(stop)
        return p

    def client(self, uid):
        c = Client(uid, self.address)
        self.addCleanup(c.close)
        return c

    def wait(self, what, seconds=10):
        end = time.time() + seconds
        while time.time() < end:
            r = what()
            if r:
                return r
            time.sleep(0.03)
        self.fail("timed out")

    def put(self, path, text, mode=0o644):
        p = self.root / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
        p.chmod(mode)
        return p

    def read(self, path):
        return (self.root / path).read_text()

    def make_root(self):
        h = crypt_compat.sha512
        self.put("etc/passwd", "root:x:0:0:root:/root:/bin/bash\nwww:x:33:33:web:/:/usr/bin/nologin\ngreeter:x:96:96::/:/usr/bin/nologin\n"
                 "anna:x:1000:1000:Anna Berg,,,:/home/anna:/bin/bash\nben:x:1001:1001:Ben:/home/ben:/bin/bash\nnopw:x:1002:1002::/home/nopw:/bin/bash\n")
        self.put("etc/shadow", f"root:!:20000::::::\nwww:!:20000::::::\ngreeter:!:20000::::::\nanna:{h('secret')}:20000:0:99999:7:::\n"
                 f"ben:{h('hunter2')}:20000:0:99999:7:::\nnopw::20000:0:99999:7:::\n", 0o600)
        self.put("etc/group", "root:x:0:\nwheel:x:10:anna\nwww:x:33:\ngreeter:x:96:\n" +
                 "".join(f"{g}:x:{i}:\n" for i, g in enumerate("audio video input render seat users".split(), 40)) +
                 "anna:x:1000:\nben:x:1001:\nnopw:x:1002:\n")
        self.put("etc/gshadow", "root:!::\nwheel:!::anna\nwww:!::\ngreeter:!::\n" +
                 "".join(f"{g}:!::\n" for g in "audio video input render seat users anna ben nopw".split()), 0o600)
        self.put("etc/os-release", 'NAME="Andesite Linux"\nVERSION_ID=1.0\n')
        self.put("etc/hostname", "rock\n")
        self.put("etc/vconsole.conf", "# keep me\nKEYMAP=\nFONT=ter\n")
        self.put("usr/share/andesite/keyboards", "# comment\nGerman\tde\t\tde-latin1\nGerman, no dead keys\tde\tnodeadkeys\tde-latin1-nodeadkeys\n"
                 "English (US, Colemak)\tus\tcolemak\tcolemak/en-latin9\nUnsafe\tzz\t\t/etc/passwd\n")
        self.put("etc/login.defs", "UID_MIN 1000\nUID_MAX 60000\nGID_MIN 1000\nGID_MAX 60000\nUSERGROUPS_ENAB yes\nCREATE_HOME yes\n")
        write_useradd_defaults(self.put)
        self.put("usr/share/zoneinfo/Europe/Berlin", "TZif2...")
        self.put("usr/share/zoneinfo/Europe/README", "text")
        (self.root / "home").mkdir()
        (self.root / "etc/dinit.d/boot.d").mkdir(parents=True)
        if self.live:
            self.put("etc/andesite/live", "")
        if self.first_start:
            self.put("etc/andesite/first-start", "")
        for prog in ("useradd", "usermod", "userdel", "gpasswd"):  # the real ones
            (self.bin / prog).symlink_to(shutil.which(prog, path="/usr/bin:/usr/sbin"))
        for prog in ("poweroff", "reboot", "service", "dinitctl", "hwclock", "dhcpcd", "dinit-monitor"):
            self.fake(prog)

    def fake(self, name, body=""):
        p = self.bin / name
        p.write_text(f'#!/bin/sh\necho "{name} $*" >>{self.t}/ran\n{body}\n')
        p.chmod(0o755)

    def ran(self):
        p = self.t / "ran"
        return [x for x in p.read_text().splitlines() if not x.startswith("dinit-monitor")] if p.exists() else []

    def denied(self, name, client, *call):
        with self.assertRaises(CallError) as e:
            client.call(*call)
        self.assertEqual(e.exception.name, name, e.exception.text)
        return e.exception.text

    def meanwhile(self, slow, other):
        """Do something slow. How long it took, and the longest that another caller waited for an answer until then."""
        waits, start = [0], time.time()
        t = threading.Thread(target=slow)
        t.start()
        while t.is_alive():
            before = time.time()
            other.get("Host.OsName")
            waits.append(time.time() - before)
        t.join()
        return time.time() - start, max(waits)

    def unlock(self, client, admin="anna", password="secret"):
        return client.call("Auth.UnlockFor", "sss", client.name, admin, password)


ADMIN_CALLS = [("Host.SetHostname", "s", "x"), ("Time.SetTimezone", "s", "Europe/Berlin"), ("Time.SetNtp", "b", False),
               ("Time.SetTime", "x", 1800000000), ("Locale.SetLanguage", "s", "de_DE.UTF-8"), ("Locale.SetKeyboard", "ss", "de", ""),
               ("Users.CreateUser", "ssbs", "eve", "", True, "x"), ("Users.DeleteUser", "sb", "ben", False),
               ("Users.SetAdmin", "sb", "ben", True), ("Users.SetAutologin", "s", "ben"), ("Users.SetPassword", "sss", "anna", "", "x"),
               ("Users.SetFullName", "ss", "anna", "x"), ("Users.SetIcon", "say", "anna", png().hex()),
               ("Packages.Install", "as", ["a"]), ("Packages.Remove", "as", ["a"]), ("Packages.Upgrade", "as", []),
               ("Packages.SetAutoCheck", "b", False), ("Packages.SetAutoInstall", "b", True),
               ("Services.Start", "s", "sshd"), ("Services.Stop", "s", "sshd"), ("Services.SetEnabled", "sb", "sshd", True),
               ("Services.Logs", "s", "sshd"), ("Network.SetAddressing", "sa{sv}", "eth0", {})]


class Permissions(Base):
    def test_admin_calls_need_a_password(self):
        def files():
            return {p: p.read_bytes() for p in (self.root / "etc").rglob("*") if p.is_file()}
        before = files()
        for call in ADMIN_CALLS:
            with self.subTest(call=call[0]):
                self.denied("AuthRequired", self.ben, *call)
        for call in ADMIN_CALLS:  # being in wheel is not enough either
            if not call[0].startswith(("Users.SetPassword", "Users.SetFullName", "Users.SetIcon")):
                self.denied("AuthRequired", self.anna, *call)
        self.assertEqual(files(), before)
        self.assertEqual([x for x in self.ran() if "list" not in x], [])

    def test_unlock(self):
        self.assertFalse(self.anna.call("Auth.IsUnlocked"))
        self.denied("AuthFailed", self.anna, "Auth.UnlockFor", "sss", self.anna.name, "", "wrong")
        self.assertEqual(self.anna.call("Auth.UnlockFor", "sss", self.anna.name, "", "secret"), 300)
        self.assertTrue(self.anna.call("Auth.IsUnlocked"))
        self.anna.call("Host.SetHostname", "s", "granite")
        # Only that connection
        other = self.client(ANNA)
        self.assertFalse(other.call("Auth.IsUnlocked"))
        self.denied("AuthRequired", other, "Host.SetHostname", "s", "x")
        self.anna.call("Auth.Lock")
        self.denied("AuthRequired", self.anna, "Host.SetHostname", "s", "x")

    def test_unlock_another_program(self):
        shell, app = self.anna, self.client(ANNA)
        shell.call("Auth.UnlockFor", "sss", app.name, "anna", "secret")
        self.assertTrue(app.call("Auth.IsUnlocked"))
        self.assertFalse(shell.call("Auth.IsUnlocked"))
        # Ben knows no password of an administrator, and Anna may not unlock his program with hers
        self.denied("NotAllowed", self.anna, "Auth.UnlockFor", "sss", self.ben.name, "anna", "secret")
        self.denied("NotAllowed", self.ben, "Auth.UnlockFor", "sss", self.ben.name, "", "hunter2")
        self.assertFalse(self.ben.call("Auth.IsUnlocked"))
        # but Anna can type her password at Ben's desk
        self.unlock(self.ben)
        self.assertTrue(self.ben.call("Auth.IsUnlocked"))

    def test_unlock_arguments(self):
        for target in ("org.andesite.System1", "", ":", ":999.999", "x" * 300):
            with self.assertRaises(CallError) as e:
                self.anna.call("Auth.UnlockFor", "sss", target, "anna", "secret")
            self.assertIn(e.exception.name, ("InvalidArgument", "NotAllowed"))
        for user in ("../anna", "anna:x", "A", "-r", "root\n"):
            self.denied("InvalidArgument", self.anna, "Auth.UnlockFor", "sss", self.anna.name, user, "secret")
        for user in ("root", "www", "nobody"):  # locked, or missing: never a match, not even the lock character
            self.denied("AuthFailed", self.anna, "Auth.UnlockFor", "sss", self.anna.name, user, "!")
        self.denied("AuthFailed", self.anna, "Auth.UnlockFor", "sss", self.anna.name, "anna", "secret" * 200)

    def test_guessing_is_slow(self):
        start = time.monotonic()
        for _ in range(2):
            self.denied("AuthFailed", self.ben, "Auth.UnlockFor", "sss", self.ben.name, "anna", "guess")
        # A failed reply is deliberately delayed. Queue the final pair in order
        # rather than requiring this client to wake up before the cooldown expires.
        failed, busy = self.ben.batch("Auth.UnlockFor", "sss", (self.ben.name, "anna", "guess"),
                                     (self.ben.name, "anna", "secret"))
        self.assertEqual(failed[:2], ["error", "AuthFailed"], failed)
        self.assertEqual(busy[:2], ["error", "Busy"], busy)
        self.assertIn("Too many", busy[2])
        self.assertGreater(time.monotonic() - start, 2.9)
        self.unlock(self.anna)  # Ben cannot lock Anna out
        log = (self.t / "log").read_text()
        self.assertNotIn("guess", log)
        self.assertNotIn("secret", log)

    def test_guessing_at_once(self):
        """Guesses that arrive together are counted one after the other."""
        r = self.ben.batch("Auth.CheckPassword", "s", *[("guess",)] * 20)
        self.assertEqual((r.count(["ok", [False]]), sum(x[:2] == ["error", "Busy"] for x in r)), (3, 17))
        self.assertTrue(self.anna.call("Auth.CheckPassword", "s", "secret"))

    def test_flood(self):
        """One user cannot start programs without end, and does not get in the way of another."""
        self.fake("quarry", "sleep 2")
        r = self.ben.batch("Packages.OwnerOf", "s", *[("/x",)] * 120)
        self.assertEqual(sum(x[:2] == ["error", "Busy"] for x in r), 120 - 64)
        self.anna.call("Users.ListUsers")
        self.ben.call("Users.ListUsers")

    def test_check_password(self):
        self.assertTrue(self.ben.call("Auth.CheckPassword", "s", "hunter2"))
        self.assertFalse(self.ben.call("Auth.CheckPassword", "s", "secret"))
        self.assertFalse(self.ben.call("Auth.IsUnlocked"))
        self.assertTrue(self.client(1002).call("Auth.CheckPassword", "s", "anything"))

    def test_system_accounts(self):
        www = self.client(DAEMON)
        self.denied("NotAllowed", www, "Power.PowerOff")
        self.denied("NotAllowed", www, "Users.ListUsers")
        greeter = self.client(96)
        greeter.call("Network.ListDevices")
        greeter.call("Power.PowerOff")
        self.denied("AuthRequired", greeter, "Users.CreateUser", "ssbs", "eve", "", True, "x")
        self.assertEqual([x for x in self.ran() if "list" not in x], ["poweroff "])

    def test_free_calls(self):
        self.ben.call("Power.Reboot")
        self.assertIn("reboot ", self.ran())
        self.assertFalse(self.ben.get("Power.CanSuspend"))
        self.denied("Unavailable", self.ben, "Power.Suspend")


class Live(Base):
    live = True

    def test_wheel_needs_no_password(self):
        self.assertTrue(self.anna.get("Host.Live"))
        self.assertTrue(self.anna.call("Auth.IsUnlocked"))
        self.anna.call("Host.SetHostname", "s", "usb")
        self.denied("AuthRequired", self.ben, "Host.SetHostname", "s", "x")


class FirstStart(Base):
    first_start = True

    def prepare(self):
        self.creation_markers = self.t / "creation-markers"
        wrap_creation_helper(self.bin / "useradd", self.root, self.creation_markers)

    def test_setup_assistant(self):
        g = self.client(96)
        g.call("Host.SetHostname", "s", "newpc")
        g.call("Time.SetTimezone", "s", "Europe/Berlin")
        with creation_diagnostics(self.root, "eve", self.creation_markers):
            g.call("Users.CreateUser", "ssbs", "eve", "Eve", True, "pw")
        self.assertEqual(self.read("home/eve/" + SKELETON_FILE), SKELETON_CONTENT)
        self.denied("AuthRequired", g, "Users.DeleteUser", "sb", "anna", True)
        self.denied("AuthRequired", g, "Packages.Remove", "as", ["a"])
        self.denied("AuthRequired", self.ben, "Host.SetHostname", "s", "x")
        (self.root / "etc/andesite/first-start").unlink()
        self.denied("AuthRequired", g, "Host.SetHostname", "s", "again")


class HostTimeLocale(Base):
    def test_hostname(self):
        self.assertEqual((self.anna.get("Host.Hostname"), self.anna.get("Host.OsVersion")), ("rock", "1.0"))
        self.unlock(self.anna)
        self.ben.signals(0)
        self.anna.call("Host.SetHostname", "s", "Granite-2")
        self.assertEqual(self.read("etc/hostname"), "Granite-2\n")
        self.assertIn(["/org/andesite/System1", "Properties", "PropertiesChanged",
                       ["org.andesite.System1.Host", {"Hostname": "Granite-2"}, []]], self.ben.signals())
        for bad in ("", "-a", "a-", "a.b", "a b", "a\nb", "x" * 64, "ü", "$(id)"):
            self.denied("InvalidArgument", self.anna, "Host.SetHostname", "s", bad)
        self.put("etc/hostname", "edited\n")  # by hand
        self.wait(lambda: self.anna.get("Host.Hostname") == "edited")

    def test_timezone(self):
        self.unlock(self.anna)
        self.anna.call("Time.SetTimezone", "s", "Europe/Berlin")
        self.assertEqual(os.readlink(self.root / "etc/localtime"), "../usr/share/zoneinfo/Europe/Berlin")
        self.assertEqual(self.anna.get("Time.Timezone"), "Europe/Berlin")
        for bad in ("", "Europe", "Europe/README", "../../../etc/passwd", "/etc/passwd", "Mars/Base", "Europe/../Europe/Berlin", "x" * 100):
            self.denied("InvalidArgument", self.anna, "Time.SetTimezone", "s", bad)

    def test_clock(self):
        self.unlock(self.anna)
        self.anna.call("Time.SetNtp", "b", False)
        self.assertIn("service disable --now chronyd", self.ran())
        self.denied("InvalidArgument", self.anna, "Time.SetTime", "x", 5)
        self.anna.call("Time.SetTime", "x", 1800000000)
        (self.root / "etc/dinit.d/boot.d/chronyd").symlink_to("/usr/lib/dinit.d/chronyd")
        self.wait(lambda: self.anna.get("Time.Ntp"))
        self.denied("Failed", self.anna, "Time.SetTime", "x", 1800000000)

    def test_locale(self):
        self.unlock(self.anna)
        self.anna.call("Locale.SetLanguage", "s", "de_DE.UTF-8")
        self.anna.call("Locale.SetKeyboard", "ss", "de,us", "nodeadkeys,")
        self.assertEqual(self.read("etc/locale.conf"), "LANG=de_DE.UTF-8\n")
        conf = self.read("etc/vconsole.conf")
        for x in ("# keep me", "KEYMAP=de-latin1-nodeadkeys", "FONT=ter", "XKBLAYOUT=de,us", "XKBVARIANT=nodeadkeys,"):
            self.assertIn(x + "\n", conf)
        self.assertEqual(self.anna.get("Locale.KeyboardLayout"), "de,us")
        for layout, variant, console in (("de", "bone", "de-latin1"), ("xx", "", "us"),
                                         ("us", "colemak", "colemak/en-latin9"), ("zz", "", "us")):
            self.anna.call("Locale.SetKeyboard", "ss", layout, variant)
            self.assertIn(f"KEYMAP={console}\n", self.read("etc/vconsole.conf"))
        for bad in ("de_DE.UTF-8\nX=1", "$(id)", "de DE", ""):
            self.denied("InvalidArgument", self.anna, "Locale.SetLanguage", "s", bad)
        for bad in (("de\nKEYMAP=x", ""), ("de", "a;b"), ("", ""), ("de", "$x"), ("DE", "")):
            self.denied("InvalidArgument", self.anna, "Locale.SetKeyboard", "ss", *bad)


class Users(Base):
    def user(self, name):
        return next((u for u in self.anna.call("Users.ListUsers") if u["name"] == name), None)

    def shadow(self, name):
        return next(x for x in self.read("etc/shadow").splitlines() if x.startswith(name + ":")).split(":")

    def test_list(self):
        self.assertEqual([u["name"] for u in self.ben.call("Users.ListUsers")], ["anna", "ben", "nopw"])
        a = self.user("anna")
        self.assertEqual((a["full_name"], a["uid"], a["admin"], a["has_password"], a["autologin"]), ("Anna Berg", 1000, True, True, False))
        self.assertFalse(self.user("nopw")["has_password"])

    def test_create_rejects_group_only_name(self):
        self.unlock(self.anna)
        name = "andesiteqa"
        self.put("etc/group", self.read("etc/group") + f"{name}:x:2000:\n")
        self.put("etc/gshadow", self.read("etc/gshadow") + f"{name}:!::\n", 0o600)
        dbs = [self.root / "etc" / db for db in ("passwd", "shadow", "group", "gshadow")]
        before = [db.read_bytes() for db in dbs]
        defs = self.read("etc/login.defs")
        for policy in ("yes", "no"):
            with self.subTest(USERGROUPS_ENAB=policy):
                self.put("etc/login.defs", defs.replace("USERGROUPS_ENAB yes", f"USERGROUPS_ENAB {policy}"))
                self.denied("InvalidArgument", self.anna, "Users.CreateUser", "ssbs", name, "", False, "x")
                self.assertEqual([db.read_bytes() for db in dbs], before)
                self.assertFalse((self.root / "home" / name).exists())

    def test_create_reserves_pending_name(self):
        self.unlock(self.anna)
        other = self.client(ANNA)
        self.unlock(other)
        (self.bin / "useradd").unlink()
        waiting, release = self.t / "child-started", self.t / "release-child"
        os.mkfifo(release)
        self.fake("useradd", f"if mkdir '{waiting}' 2>/dev/null; then read -r go < '{release}'; fi\nexit 1")
        call = ("Users.CreateUser", "ssbs", "carl", "", False, "x")
        with release.open("r+b", buffering=0) as gate, ThreadPoolExecutor(max_workers=1) as pool:
            pending = pool.submit(self.denied, "Failed", self.anna, *call)
            try:
                self.wait(waiting.is_dir)
                self.denied("Busy", other, *call)
            finally:
                gate.write(b"go\n")
            pending.result()
        # The failed child releases the reservation; a retry may reach the helper.
        self.denied("Failed", other, *call)
        self.assertEqual(sum(cmd.startswith("useradd ") for cmd in self.ran()), 2)

    def test_create_needs_readable_group_database(self):
        self.unlock(self.anna)
        (self.root / "etc/group").unlink()
        (self.bin / "useradd").unlink()
        self.fake("useradd", "exit 1")
        before = self.read("etc/passwd")
        self.denied("Failed", self.anna, "Users.CreateUser", "ssbs", "carl", "", False, "x")
        self.assertEqual(self.read("etc/passwd"), before)
        self.assertFalse((self.root / "home/carl").exists())
        self.assertFalse(any(cmd.startswith("useradd ") for cmd in self.ran()))

    def test_create_and_delete(self):
        self.unlock(self.anna)
        self.anna.call("Users.CreateUser", "ssbs", "carl", "Carl Größe", True, "p:a ss$'\"\\")
        gid = next(row.split(":")[3] for row in self.read("etc/passwd").splitlines() if row.startswith("carl:"))
        private_group = next(row for row in self.read("etc/group").splitlines() if row.startswith("carl:"))
        self.assertEqual(gid, private_group.split(":")[2])
        c = self.user("carl")
        self.assertEqual((c["full_name"], c["admin"], c["has_password"]), ("Carl Größe", True, True))
        self.assertTrue((self.root / "home/carl").is_dir())
        self.assertTrue(crypt_compat.check("p:a ss$'\"\\", self.shadow("carl")[1]))
        self.assertEqual((self.root / "etc/shadow").stat().st_mode & 0o777, 0o600)
        self.denied("InvalidArgument", self.anna, "Users.CreateUser", "ssbs", "carl", "", False, "x")
        for bad in ("", "Carl", "0x", "a b", "-x", "a:b", "a\nb", "ü", "x" * 33, "../a"):
            self.denied("InvalidArgument", self.anna, "Users.CreateUser", "ssbs", bad, "", False, "x")
        for full, pw in (("a:b", "x"), ("a\nroot::0:0", "x"), ("a,b", "x"), ("ok", ""), ("ok", "a\nroot:x")):
            self.denied("InvalidArgument", self.anna, "Users.CreateUser", "ssbs", "dora", full, False, pw)
        self.assertIsNone(self.user("dora"))
        self.anna.call("Users.SetAutologin", "s", "carl")
        self.anna.call("Users.DeleteUser", "sb", "carl", True)
        self.assertIsNone(self.user("carl"))
        self.assertFalse((self.root / "home/carl").exists())
        self.assertFalse((self.root / "etc/andesite/autologin").exists())
        self.denied("InvalidArgument", self.anna, "Users.DeleteUser", "sb", "root", True)
        self.denied("InvalidArgument", self.anna, "Users.DeleteUser", "sb", "www", True)
        self.denied("NotAllowed", self.anna, "Users.DeleteUser", "sb", "anna", True)  # the last administrator

    def test_delete_failure_keeps_settings(self):
        self.unlock(self.anna)
        self.anna.call("Users.SetAutologin", "s", "ben")
        self.ben.call("Users.SetIcon", "say", "ben", png().hex())
        icon = Path(self.user("ben")["icon"])
        (self.bin / "userdel").unlink()
        self.fake("userdel", "echo 'userdel: cannot remove user' >&2\nexit 1")
        self.denied("Failed", self.anna, "Users.DeleteUser", "sb", "ben", True)
        self.assertEqual(self.read("etc/andesite/autologin"), "ben\n")
        self.assertTrue(icon.is_file())
        self.assertIsNotNone(self.user("ben"))

    def test_password(self):
        self.denied("AuthFailed", self.ben, "Users.SetPassword", "sss", "ben", "wrong", "new")
        self.ben.call("Users.SetPassword", "sss", "ben", "hunter2", "new")
        s = self.shadow("ben")
        self.assertTrue(crypt_compat.check("new", s[1]))
        self.assertEqual(s[3:], ["0", "99999", "7", "", "", ""])
        self.denied("AuthRequired", self.ben, "Users.SetPassword", "sss", "anna", "secret", "mine")
        self.unlock(self.anna)
        self.anna.call("Users.SetPassword", "sss", "ben", "", "reset")
        self.assertTrue(crypt_compat.check("reset", self.shadow("ben")[1]))
        self.denied("AuthFailed", self.anna, "Users.SetPassword", "sss", "anna", "", "x")  # her own needs the old one
        self.denied("InvalidArgument", self.anna, "Users.SetPassword", "sss", "ben", "", "a\nb")
        self.denied("InvalidArgument", self.anna, "Users.SetPassword", "sss", "root", "", "a")
        self.assertEqual(self.read("etc/shadow").count("\n"), 6)
        self.assertFalse((self.root / "etc/shadow.lock").exists())
        log = (self.t / "log").read_text()
        for word in ("reset", "hunter2"):
            self.assertNotIn(word, log)

    def test_password_keeps_nobody_waiting(self):
        """useradd or passwd may hold the lock of the password file for a while."""
        lock = self.put("etc/shadow.lock", str(os.getpid()))
        took, waited = self.meanwhile(lambda: self.denied("Failed", self.ben, "Users.SetPassword", "sss", "ben", "hunter2", "new one"), self.anna)
        self.assertGreater(took, 0.9)
        self.assertLess(waited, took / 2)
        lock.write_text(str(self.d.pid))  # left over from before a restart: nobody else can have this PID
        self.ben.call("Users.SetPassword", "sss", "ben", "hunter2", "new one")
        self.assertTrue(self.ben.call("Auth.CheckPassword", "s", "new one"))

    def test_names_and_admin(self):
        self.ben.signals(0)
        self.ben.call("Users.SetFullName", "ss", "ben", "Ben Stein")
        self.assertEqual(self.user("ben")["full_name"], "Ben Stein")
        self.assertIn("UsersChanged", [s[2] for s in self.ben.signals()])
        self.unlock(self.anna)
        self.denied("NotAllowed", self.anna, "Users.SetAdmin", "sb", "anna", False)
        self.anna.call("Users.SetAdmin", "sb", "ben", True)
        self.assertTrue(self.user("ben")["admin"])
        self.anna.call("Users.SetAdmin", "sb", "anna", False)
        self.assertFalse(self.user("anna")["admin"])

    def test_last_administrators_at_once(self):
        """Two administrators, and both are taken away before the first change is done."""
        self.unlock(self.anna)
        self.anna.call("Users.SetAdmin", "sb", "ben", True)
        real = shutil.which("gpasswd", path="/usr/bin:/usr/sbin")
        (self.bin / "gpasswd").unlink()
        self.fake("gpasswd", f'sleep 0.5; exec {real} "$@"')
        self.unlock(self.ben, "ben", "hunter2")
        t = threading.Thread(target=lambda: self.anna.call("Users.SetAdmin", "sb", "ben", False))
        t.start()
        self.wait(lambda: any(x.startswith("gpasswd") for x in self.ran()))
        self.assertIn("only administrator", self.denied("NotAllowed", self.ben, "Users.SetAdmin", "sb", "anna", False))
        self.assertIn("only administrator", self.denied("NotAllowed", self.ben, "Users.DeleteUser", "sb", "anna", False))
        t.join()
        self.assertEqual([u["name"] for u in self.ben.call("Users.ListUsers") if u["admin"]], ["anna"])
        self.anna.call("Users.SetAdmin", "sb", "ben", True)
        self.anna.call("Users.SetAdmin", "sb", "anna", False)  # not counted any more

    def test_icon(self):
        self.ben.call("Users.SetIcon", "say", "ben", png().hex())
        icon = Path(self.user("ben")["icon"])
        self.assertEqual((icon.read_bytes(), icon.stat().st_uid, icon.stat().st_mode & 0o777), (png(), 0, 0o644))
        for bad in (b"x" * 100, b"\x89PNG\r\n\x1a\n", png(5000, 1), png() + b"\0" * (1 << 20), b"<svg/>" * 20):
            self.denied("InvalidArgument", self.ben, "Users.SetIcon", "say", "ben", bad.hex())
        # A link planted in the way is replaced, not followed
        icon.unlink()
        victim = self.put("etc/victim", "untouched")
        icon.symlink_to(victim)
        self.ben.call("Users.SetIcon", "say", "ben", png().hex())
        self.assertEqual(victim.read_text(), "untouched")
        self.ben.call("Users.SetIcon", "say", "ben", "")
        self.assertEqual(self.user("ben")["icon"], "")

    def test_autologin(self):
        self.unlock(self.anna)
        self.anna.call("Users.SetAutologin", "s", "ben")
        self.assertEqual(self.read("etc/andesite/autologin"), "ben\n")
        self.assertTrue(self.user("ben")["autologin"])
        self.denied("InvalidArgument", self.anna, "Users.SetAutologin", "s", "root")
        self.anna.call("Users.SetAutologin", "s", "")
        self.assertFalse(self.user("ben")["autologin"])


class PowerTest(Base):
    def prepare(self):
        s = "sys/class/power_supply/"
        for k, v in dict(type="Battery", status="Discharging", present="1", energy_now="30000000", energy_full="50000000",
                         power_now="10000000", capacity="60").items():
            self.put(s + "BAT0/" + k, v + "\n")
        for k, v in dict(type="Mains", online="0").items():
            self.put(s + "AC/" + k, v + "\n")
        for k, v in dict(type="Battery", scope="Device", capacity="5", status="Discharging").items():
            self.put(s + "hid-mouse/" + k, v + "\n")
        self.put("sys/power/state", "freeze mem disk\n")
        for k, v in dict(type="raw", brightness="50", max_brightness="200").items():
            self.put("sys/class/backlight/intel/" + k, v + "\n")
        self.put("sys/firmware/acpi/platform_profile", "balanced\n")
        self.put("sys/firmware/acpi/platform_profile_choices", "low-power balanced performance\n")

    def test_battery(self):
        g = lambda p: self.ben.get("Power." + p)  # noqa: E731
        self.assertEqual((g("BatteryPresent"), g("OnBattery"), g("BatteryPercent"), g("BatteryState"), g("SecondsLeft")),
                         (True, True, 60.0, "discharging", 10800))

    def test_suspend(self):
        self.ben.signals(0)
        self.ben.call("Power.Suspend")
        self.assertFalse(self.read("sys/power/state").startswith("mem"))  # accepted, not yet asleep
        self.wait(lambda: self.read("sys/power/state").startswith("mem"))
        self.assertEqual([s[2] for s in self.ben.signals(1.5) if s[1] == "Power"], ["AboutToSleep", "Resumed"])

    def test_profiles_and_brightness(self):
        self.assertEqual((self.ben.get("Power.Profile"), self.ben.get("Power.Profiles")), ("balanced", ["power-saver", "balanced", "performance"]))
        self.ben.call("Power.SetProfile", "s", "power-saver")
        self.assertTrue(self.read("sys/firmware/acpi/platform_profile").startswith("low-power"))
        self.denied("InvalidArgument", self.ben, "Power.SetProfile", "s", "low-power\nx")
        self.assertEqual(self.ben.get("Backlight.Brightness"), 0.25)
        self.ben.call("Backlight.SetBrightness", "d", 0.555)
        self.assertEqual(self.read("sys/class/backlight/intel/brightness")[:3], "111")
        self.put("sys/class/backlight/intel/brightness", "")
        self.ben.call("Backlight.SetBrightness", "d", -3)
        self.assertEqual(self.read("sys/class/backlight/intel/brightness"), "2")  # never dark
        self.denied("InvalidArgument", self.ben, "Backlight.SetBrightness", "d", float("nan"))


class CpuPowerTest(Base):
    path = "sys/devices/system/cpu/cpufreq/"
    epp = "/energy_performance_preference"
    choices = "/energy_performance_available_preferences"

    def prepare(self):
        for policy in ("policy4", "policy8"):
            self.put(self.path + policy + "/affected_cpus", policy[6:] + "\n")
            self.put(self.path + policy + self.epp, "power\n")
            self.put(self.path + policy + self.choices, "power balance_performance performance\n")
            self.put(self.path + policy + "/scaling_driver", "amd-pstate-epp\n")
        self.put(self.path + "policy9/affected_cpus", "\n")  # offline

    def test_nonzero_policies(self):
        self.assertEqual(self.ben.get("Power.Profile"), "power-saver")
        self.assertEqual(self.ben.get("Power.Profiles"), ["power-saver", "balanced", "performance"])
        self.ben.call("Power.SetProfile", "s", "performance")
        self.assertEqual(self.ben.get("Power.Profile"), "performance")
        for policy in ("policy4", "policy8"):
            self.assertEqual(self.read(self.path + policy + self.epp).strip(), "performance")

    def test_unavailable_choice_rejected_before_writing(self):
        self.put(self.path + "policy8" + self.choices, "power balance_performance\n")
        self.denied("Unavailable", self.ben, "Power.SetProfile", "s", "performance")
        self.assertEqual(self.ben.get("Power.Profile"), "power-saver")
        self.assertEqual(self.ben.get("Power.Profiles"), ["power-saver", "balanced"])
        for policy in ("policy4", "policy8"):
            self.assertEqual(self.read(self.path + policy + self.epp).strip(), "power")

    def test_policy_read_errors_rejected_before_writing(self):
        # Reading a directory after a successful open fails (EISDIR), just
        # as a sysfs policy attribute can fail during its show callback.
        for attr in ("affected_cpus", "scaling_driver"):
            with self.subTest(attr=attr):
                name = self.path + "policy8/" + attr
                path = self.root / name
                previous = self.read(name)
                path.unlink()
                path.mkdir()
                try:
                    self.denied("Unavailable", self.ben, "Power.SetProfile", "s", "performance")
                    self.assertEqual(self.ben.get("Power.Profile"), "")
                    self.assertEqual(self.ben.get("Power.Profiles"), [])
                    for policy in ("policy4", "policy8"):
                        self.assertEqual(self.read(self.path + policy + self.epp).strip(), "power")
                finally:
                    path.rmdir()
                    self.put(name, previous)

    def test_active_intel_performance_governor_rejects_nonzero_before_writing(self):
        for policy, governor in (("policy4", "performance"), ("policy8", "powersave")):
            self.put(self.path + policy + self.epp, "performance\n")
            self.put(self.path + policy + "/scaling_driver", "intel_pstate\n")
            self.put(self.path + policy + "/scaling_governor", governor + "\n")
        self.denied("Unavailable", self.ben, "Power.SetProfile", "s", "balanced")
        self.assertEqual(self.ben.get("Power.Profile"), "performance")
        self.assertEqual(self.ben.get("Power.Profiles"), ["performance"])
        for policy, governor in (("policy4", "performance"), ("policy8", "powersave")):
            self.assertEqual(self.read(self.path + policy + self.epp).strip(), "performance")
            self.assertEqual(self.read(self.path + policy + "/scaling_governor").strip(), governor)

    def test_passive_intel_governor_remains_untouched(self):
        for policy, governor in (("policy4", "performance"), ("policy8", "powersave")):
            self.put(self.path + policy + "/scaling_driver", "intel_cpufreq\n")
            self.put(self.path + policy + "/scaling_governor", governor + "\n")
        self.ben.call("Power.SetProfile", "s", "balanced")
        self.assertEqual(self.ben.get("Power.Profile"), "balanced")
        self.assertEqual(self.ben.get("Power.Profiles"), ["power-saver", "balanced", "performance"])
        for policy, governor in (("policy4", "performance"), ("policy8", "powersave")):
            self.assertEqual(self.read(self.path + policy + self.epp).strip(), "balance_performance")
            self.assertEqual(self.read(self.path + policy + "/scaling_governor").strip(), governor)


class ServicesTest(Base):
    def prepare(self):
        d = "usr/lib/dinit.d/"
        self.put(d + "sshd", "description = OpenSSH server\ntype = process\n")
        self.put(d + "getty", "description = Login on $1\n")
        self.put(d + "sysinit", "description = Early boot\n# part of the boot sequence\n")
        self.put(d + "dbus", "description = Message bus\n")
        (self.root / "etc/dinit.d/boot.d/getty@tty1").symlink_to("/usr/lib/dinit.d/getty")
        (self.root / "etc/dinit.d/boot.d/dbus").symlink_to("/usr/lib/dinit.d/dbus")
        self.fake("dinitctl", 'if [ "$1" = list ]; then echo "[{+}     ] dbus (pid: 12)"; echo "[     {X}] sshd (exit status: 1)"; fi')
        self.fake("service", '[ "$1" = logs ] && printf "line one\\nline two\\n"; true')
        self.fake("dinit-monitor", "exec sleep 20")

    def test_all(self):
        s = {x["name"]: x for x in self.ben.call("Services.ListServices")}
        self.assertEqual(set(s), {"sshd", "dbus", "getty@tty1"})
        self.assertEqual((s["sshd"]["state"], s["sshd"]["enabled"], s["sshd"]["protected"], s["sshd"]["description"]),
                         ("failed", False, False, "OpenSSH server"))
        self.assertEqual((s["dbus"]["state"], s["dbus"]["protected"]), ("running", True))
        self.assertEqual(s["getty@tty1"]["description"], "Login on tty1")
        self.unlock(self.anna)
        self.anna.call("Services.Start", "s", "sshd")
        self.anna.call("Services.SetEnabled", "sb", "sshd", True)
        self.assertEqual(self.anna.call("Services.Logs", "s", "sshd"), "line one\nline two\n")
        self.assertEqual([x for x in self.ran() if "list" not in x], ["dinitctl start sshd", "service enable sshd", "service logs sshd"])
        self.denied("NotAllowed", self.anna, "Services.Stop", "s", "dbus")
        self.denied("NotAllowed", self.anna, "Services.SetEnabled", "sb", "dbus", False)
        for bad in ("../../etc/passwd", "--help", "nothing", "", "getty", "a/b"):
            self.denied("InvalidArgument", self.anna, "Services.Start", "s", bad)

    def test_explicitly_started_services(self):
        self.put("usr/lib/dinit.d/serial-getty-port", "description = Serial login on $1\ntype = process\n")
        self.fake("dinitctl", """cat <<'LIST'
[[+]     ] sshd (pid: 12)
[[+]     ] getty@tty1 (pid: 341)
[[+]     ] serial-getty-port@ttyS0-115200 (pid: 382)
[[+]     ] missing@tty2 (pid: 383)
[[+]     ] getty@bad/name
[     {X}] dbus (exit status: 1)
LIST""")
        rows = self.ben.call("Services.ListServices")
        self.assertEqual([r["name"] for r in rows], ["dbus", "getty@tty1", "serial-getty-port@ttyS0-115200", "sshd"])
        self.assertEqual([r["state"] for r in rows], ["failed", "running", "running", "running"])
        self.assertTrue(rows[1]["enabled"])
        self.assertFalse(rows[2]["enabled"])
        self.assertEqual(rows[2]["description"], "Serial login on ttyS0-115200")

    def watched(self):
        return [set(x.split("%n ")[1].split()) for x in (self.t / "ran").read_text().splitlines() if x.startswith("dinit-monitor")]

    def test_watching(self):
        """A service that is enabled later is watched as well, and a dangling link does not end the watching."""
        self.wait(lambda: self.watched() == [{"dbus", "getty@tty1"}])
        (self.root / "etc/dinit.d/boot.d/sshd").symlink_to("/usr/lib/dinit.d/sshd")
        (self.root / "etc/dinit.d/boot.d/gone").symlink_to("/usr/lib/dinit.d/gone")
        self.wait(lambda: self.watched()[1:] == [{"dbus", "getty@tty1", "sshd"}], 5)

    def test_logs_failure(self):
        self.fake("service", '[ "$1" = logs ] && { echo "service: cannot read the log" >&2; exit 1; }; true')
        self.unlock(self.anna)
        self.assertIn("cannot read the log", self.denied("Failed", self.anna, "Services.Logs", "s", "sshd"))


class NetworkTest(Base):
    def prepare(self):
        for dev, wifi in (("eth0", False), ("wlan0", True)):
            for k, v in dict(type="1", address="02:00:00:00:00:01", carrier="1", flags="0x1003", speed="1000").items():
                self.put(f"sys/class/net/{dev}/{k}", v + "\n")
            (self.root / f"sys/class/net/{dev}/device").mkdir()
            if wifi:
                (self.root / f"sys/class/net/{dev}/phy80211").mkdir()
        self.put("sys/class/net/lo/type", "772\n")
        self.put("proc/net/route", "Iface\tDestination\tGateway\tFlags\n" "eth0\t00000000\t0101A8C0\t0003\t0\t0\t0\t0\n")
        self.put("etc/resolv.conf", "nameserver 192.168.1.1\nnameserver junk\n")
        self.put("etc/dhcpcd.conf", "hostname\n")

    def before_daemon(self):
        self.iwd = self.spawn(PY, "-I", HERE / "fake_iwd.py", self.address, self.t / "slow", stdout=subprocess.PIPE, text=True)

    def networks(self):
        return {n["ssid"]: n for n in self.ben.call("Network.ListWifi")}

    def test_devices(self):
        d = {x["name"]: x for x in self.ben.call("Network.ListDevices")}
        self.assertEqual(set(d), {"eth0", "wlan0"})
        self.assertEqual((d["eth0"]["type"], d["eth0"]["gateway"], d["eth0"]["dns"], d["eth0"]["speed"], d["wlan0"]["type"]),
                         ("ethernet", "192.168.1.1", ["192.168.1.1"], 1000, "wifi"))
        self.assertEqual((self.ben.get("Network.State"), self.ben.get("Network.PrimaryType")), ("online", "ethernet"))

    def test_wifi(self):
        self.wait(lambda: len(self.networks()) == 4)
        self.assertTrue(self.ben.get("Network.WifiEnabled"))
        n = self.networks()
        self.assertEqual((n["Home"]["security"], n["Home"]["strength"], n["Home"]["known"]), ("psk", 100, False))
        self.denied("Failed", self.ben, "Network.ConnectWifi", "ss", "Home", "")
        self.denied("InvalidArgument", self.ben, "Network.ConnectWifi", "ss", "Home", "short")
        self.assertIn("password", self.denied("Failed", self.ben, "Network.ConnectWifi", "ss", "Home", "wrong password"))
        self.ben.call("Network.ConnectWifi", "ss", "Home", "correct horse")
        self.wait(lambda: self.ben.get("Network.Ssid") == "Home")
        self.assertEqual(self.ben.get("Network.Strength"), 100)
        self.wait(lambda: self.networks()["Home"]["connected"])
        self.ben.call("Network.DisconnectWifi")
        self.ben.call("Network.ConnectWifi", "ss", "Home", "")  # known now
        self.ben.call("Network.ForgetWifi", "s", "Home")
        self.wait(lambda: not self.networks()["Home"]["known"])
        self.ben.call("Network.ConnectWifi", "ss", "Café", "")
        self.denied("Unavailable", self.ben, "Network.ConnectWifi", "ss", "Uni", "whatever password")
        self.denied("Failed", self.ben, "Network.ConnectWifi", "ss", "Hidden", "some password")
        self.ben.call("Network.ConnectWifi", "ss", "Hidden", "hidden password")
        self.wait(lambda: self.ben.get("Network.Ssid") == "Hidden")
        self.denied("InvalidArgument", self.ben, "Network.ConnectWifi", "ss", "x" * 33, "")
        self.denied("InvalidArgument", self.ben, "Network.ForgetWifi", "s", "Unknown")
        self.ben.call("Network.ScanWifi")
        log = (self.t / "log").read_text()
        self.assertNotIn("horse", log)

    def test_new_password_keeps_nobody_waiting(self):
        self.wait(lambda: len(self.networks()) == 4)
        self.ben.call("Network.ConnectWifi", "ss", "Home", "correct horse")
        self.wait(lambda: self.networks()["Home"]["known"])
        (self.t / "slow").write_text("1")  # iwd takes a second to forget the old password
        took, waited = self.meanwhile(lambda: self.ben.call("Network.ConnectWifi", "ss", "Home", "correct horse"), self.anna)
        self.assertGreater(took, 0.9)
        self.assertLess(waited, took / 2)
        self.assertEqual(self.iwd.stdout.readline() + self.iwd.stdout.readline(), "passphrase correct horse\n" * 2)

    def test_wifi_off(self):
        self.wait(lambda: self.networks())
        self.ben.call("Network.SetWifiEnabled", "b", False)
        self.wait(lambda: not self.ben.get("Network.WifiEnabled"))
        self.assertIn("turned off", self.denied("Unavailable", self.ben, "Network.ScanWifi"))
        self.ben.call("Network.SetWifiEnabled", "b", True)
        self.wait(lambda: self.networks())

    def test_agent_answers_only_iwd(self):
        self.wait(lambda: self.networks())
        r = subprocess.run(["gdbus", "call", "--address", self.address, "--dest", "org.andesite.System1", "--object-path",
                            "/org/andesite/System1/agent", "--method", "net.connman.iwd.Agent.RequestPassphrase", "/net/connman/iwd/0/3/net1"],
                           capture_output=True, text=True)
        self.assertIn("Not for you", r.stderr)

    def test_dhcp_dns_round_trip(self):
        self.unlock(self.anna)

        def apply(device, servers):
            self.anna.call("Network.SetAddressing", "sa{sv}", device, {"dhcp": ["b", True], "dns": ["as", servers]})

        # Both use DHCP. Only Wi-Fi has an explicit override; the global
        # resolver may come from a different connection (including a VPN).
        override = ["9.9.9.9", "2620:fe::fe"]
        apply("wlan0", override)
        saved = self.read("etc/dhcpcd.conf")
        devices = {d["name"]: d for d in self.ben.call("Network.ListDevices")}
        for name, expected in (("eth0", []), ("wlan0", override)):
            d = devices[name]
            self.assertTrue(d["dhcp"])
            self.assertEqual(d["dns"], ["192.168.1.1"])
            self.assertEqual(d["configured_dns"], expected)
            apply(name, d["configured_dns"])
            self.assertEqual(self.read("etc/dhcpcd.conf"), saved)

        # Clearing the override restores automatic DNS without touching resolv.conf.
        apply("wlan0", [])
        self.assertEqual(self.read("etc/dhcpcd.conf"), "hostname\n")
        self.assertEqual(self.read("etc/resolv.conf"), "nameserver 192.168.1.1\nnameserver junk\n")

    def test_addressing(self):
        self.unlock(self.anna)
        good = {"dhcp": ["b", False], "address": ["s", "10.0.0.2/24"], "gateway": ["s", "10.0.0.1"], "dns": ["as", ["9.9.9.9", "2620:fe::fe"]]}
        self.anna.call("Network.SetAddressing", "sa{sv}", "eth0", good)
        conf = self.read("etc/dhcpcd.conf")
        self.assertIn("hostname\n", conf)
        self.assertIn("interface eth0\nstatic ip_address=10.0.0.2/24\nstatic routers=10.0.0.1\nstatic domain_name_servers=9.9.9.9 2620:fe::fe\n", conf)
        self.assertIn("dhcpcd --rebind eth0", self.ran())
        self.assertFalse(next(d for d in self.ben.call("Network.ListDevices") if d["name"] == "eth0")["dhcp"])
        for k, v in (("address", "10.0.0.2"), ("address", "10.0.0.2/99"), ("address", "1.1.1.1/8\nx"), ("gateway", "10.0.0.1 x"), ("dns", ["a b"])):
            bad = dict(good, **{k: [good[k][0], v]})
            self.denied("InvalidArgument", self.anna, "Network.SetAddressing", "sa{sv}", "eth0", bad)
        for dev in ("lo", "../x", "eth1", "eth0\nx"):
            self.denied("InvalidArgument", self.anna, "Network.SetAddressing", "sa{sv}", dev, good)
        self.anna.call("Network.SetAddressing", "sa{sv}", "eth0", {"dhcp": ["b", True]})
        self.assertEqual(self.read("etc/dhcpcd.conf"), "hostname\n")


class NetworkEvents(NetworkTest):
    wrapper = ("unshare", "--net")

    def event(self, up):
        """The kernel reports something about the loopback device, which is not in the list."""
        subprocess.run(["nsenter", f"--net=/proc/{self.d.pid}/ns/net", sys.executable, "-Ic", "import fcntl, socket, struct\n"
                        f"fcntl.ioctl(socket.socket(), 0x8914, struct.pack('16sH22x', b'lo', {int(up)}))"], check=True)  # SIOCSIFFLAGS

    def announced(self, seconds):
        return [s[2] for s in self.ben.signals(seconds)].count("DevicesChanged")

    def test_changes(self):
        self.event(True)
        self.announced(0.7)
        self.event(False)
        self.assertEqual(self.announced(0.7), 0)
        self.put("sys/class/net/wlan0/carrier", "0\n")
        self.event(True)
        self.assertEqual(self.announced(0.7), 1)
        self.put("etc/resolv.conf", "nameserver 192.168.1.2\n")
        self.assertEqual(self.announced(1), 1)
        self.assertEqual(self.ben.call("Network.ListDevices")[0]["dns"], ["192.168.1.2"])


for name in dir(NetworkTest):  # they need no events
    if name.startswith("test_"):
        setattr(NetworkEvents, name, None)


class PackagesTest(Base):
    def prepare(self):
        import test_quarry
        self.tq = test_quarry
        (self.bin / "quarry").symlink_to(QUARRY)
        self.repo = self.t / "repo"
        self.repo.mkdir()
        subprocess.run([QUARRY, "keygen", self.t / "k.sec", self.t / "k.pub"], check=True)
        (self.root / "usr/share/quarry/keys").mkdir(parents=True)
        shutil.copy(self.t / "k.pub", self.root / "usr/share/quarry/keys")
        self.put("etc/quarry.d/t.repo", f"url = file://{self.repo}\n")
        self.serial = 1
        self.pkg("lib", soname="lib.so.1")
        self.pkg("paint", app="org.x.Paint.desktop\tPaint\tDraw pictures\tGraphics;GTK\torg.x.Paint", depend="lib>=1", command="paint")
        self.pkg("bash")
        self.publish()
        subprocess.run([QUARRY, "--root", self.root, "-qy", "install", "bash"], check=True)
        self.put("usr/share/andesite/app-icons/org.x.Paint.svg", "<svg/>")

    def pkg(self, name, version="1.0-1", files=None, **kw):
        for old in self.repo.glob(f"{name}-[0-9]*.qpk"):
            old.unlink()
        return self.tq.make_qpk(self.repo / f"{name}-{version}.x86_64.qpk", name, version,
                                files or {f"usr/bin/{name}": self.tq.F(f"{name} {version}", 0o755)}, **kw)

    def publish(self):
        self.serial += 1
        text = f"serial = {self.serial}\n"
        for q in sorted(self.repo.glob("*.qpk")):
            text += "\n" + self.tq.andesite.read_pkginfo(q) + \
                f"file = {q.name}\ncsize = {q.stat().st_size}\nsha256 = {self.tq.sha(q.read_bytes())}\n"
        (self.repo / "andesite.db").write_text(text)
        subprocess.run([QUARRY, "sign", self.t / "k.sec", self.repo / "andesite.db", self.repo / "andesite.db.sig"], check=True)

    def finish(self, client, job):
        self.wait(lambda: client.get("Job.State", path=job) in ("done", "failed", "cancelled"))
        return client.get("Job.State", path=job), client.get("Job.Message", path=job)

    def names(self, method):
        return [p["name"] for p in self.ben.call(method)]

    def test_failure_reason_after_long_output(self):
        self.wait(lambda: self.names("Packages.ListInstalled"))
        (self.bin / "quarry").unlink()
        self.fake("quarry", r'''case " $* " in
*" install "*)
  i=0; while [ "$i" -lt 1200 ]; do
    echo "warning: noise $i xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" >&2
    i=$((i+1))
  done
  echo "error: the real reason" >&2
  exit 1;;
*) exit 0;;
esac''')
        self.unlock(self.anna)
        self.assertEqual(self.finish(self.anna, self.anna.call("Packages.Install", "as", ["paint"])), ("failed", "the real reason"))

    def test_queries(self):
        self.wait(lambda: self.names("Packages.ListInstalled") == ["bash"])
        app, = self.ben.call("Packages.ListApps")
        self.assertEqual((app["package"], app["id"], app["name"], app["categories"], app["installed"], app["icon"]),
                         ("paint", "org.x.Paint.desktop", "Paint", ["Graphics", "GTK"], False, f"{self.root}/usr/share/andesite/app-icons/org.x.Paint.svg"))
        self.assertEqual([p["name"] for p in self.ben.call("Packages.Search", "s", "draw PICT")], ["paint"])
        self.assertEqual(self.ben.call("Packages.ProviderOf", "s", "paint"), ["paint"])
        self.assertEqual(self.ben.call("Packages.ProviderOf", "s", "nope"), [])
        self.assertEqual(self.ben.call("Packages.OwnerOf", "s", "/usr/bin/bash"), "bash")
        self.assertEqual(self.ben.call("Packages.OwnerOf", "s", "/usr/bin/none"), "")
        d = self.ben.call("Packages.Details", "s", "paint")
        self.assertEqual((d["depends"], d["installed"], d["files"]), (["lib>=1"], False, []))
        for bad in ("--help", "../x", "nope", ""):
            self.denied("InvalidArgument", self.ben, "Packages.Details", "s", bad)

    def test_install_upgrade_remove(self):
        self.wait(lambda: self.names("Packages.ListInstalled"))
        self.unlock(self.anna)
        self.ben.signals(0)
        job = self.anna.call("Packages.Install", "as", ["paint"])
        self.assertEqual(self.finish(self.anna, job)[0], "done")
        self.wait(lambda: self.names("Packages.ListInstalled") == ["bash", "lib", "paint"])
        sig = [s for s in self.ben.signals() if s[0] == job]
        self.assertEqual([s[3] for s in sig if s[2] == "Finished"], [[True, "Finished"]])
        pct = [s[3][1]["Percent"] for s in sig if s[2] == "PropertiesChanged"]
        self.assertEqual((pct[-1], pct), (100, sorted(pct)))
        self.assertEqual(self.ben.call("Packages.Details", "s", "lib")["required_by"], ["paint"])
        self.assertEqual(self.ben.call("Packages.ListApps")[0]["icon"], "org.x.Paint")
        self.pkg("lib", "1.1-1", soname="lib.so.1")
        self.publish()
        job = self.ben.call("Packages.Refresh")  # anybody may look
        self.finish(self.ben, job)
        self.wait(lambda: self.ben.get("Packages.Updates") == 1)
        self.assertGreater(self.ben.get("Packages.LastCheck"), 1700000000)
        self.assertEqual([(u["name"], u["installed"], u["version"]) for u in self.ben.call("Packages.ListUpdates")], [("lib", "1.0-1", "1.1-1")])
        self.finish(self.anna, self.anna.call("Packages.Upgrade", "as", []))
        self.wait(lambda: self.ben.get("Packages.Updates") == 0)
        state, text = self.finish(self.anna, self.anna.call("Packages.Remove", "as", ["lib"]))
        self.assertEqual(state, "failed")
        self.assertIn("cannot remove", text)
        self.finish(self.anna, self.anna.call("Packages.Remove", "as", ["paint"]))
        self.wait(lambda: self.names("Packages.ListInstalled") == ["bash"])  # lib went along
        self.denied("NotAllowed", self.anna, "Packages.Remove", "as", ["bash"])
        for bad in (["--root"], ["nope"], [], ["a b"], ["../x"], ["/etc/shadow", "paint"]):
            self.denied("InvalidArgument", self.anna, "Packages.Install", "as", bad)

    def test_local_file(self):
        self.wait(lambda: self.names("Packages.ListInstalled"))
        self.unlock(self.anna)
        f = self.t / "mine.qpk"
        self.tq.make_qpk(f, "mine", "1-1", {"usr/bin/mine": self.tq.F("x")})
        f.chmod(0o600)
        self.denied("Failed", self.anna, "Packages.Install", "as", [str(f)])  # root's, private
        os.chown(f, ANNA, ANNA)
        link = self.t / "link.qpk"
        link.symlink_to("/etc/shadow")
        self.denied("Failed", self.anna, "Packages.Install", "as", [str(link)])
        self.assertEqual(self.finish(self.anna, self.anna.call("Packages.Install", "as", [str(f)]))[0], "done")
        self.wait(lambda: "mine" in self.names("Packages.ListInstalled"))
        self.assertEqual(list((self.root / "var/cache/andesite/uploads").iterdir()), [])
        self.put("junk", "junk")
        state, text = self.finish(self.anna, self.anna.call("Packages.Install", "as", [str(self.root / "junk")]))
        self.assertEqual(state, "failed")

    def test_from_another_distribution(self):
        """quarry-debian makes packages when they are asked for, so this is the one kind of unknown name that quarry gets."""
        self.wait(lambda: self.names("Packages.ListInstalled"))
        self.unlock(self.anna)
        self.denied("InvalidArgument", self.anna, "Packages.Install", "as", ["debian-paint"])
        self.pkg("quarry-debian")
        self.publish()
        subprocess.run([QUARRY, "--root", self.root, "-q", "sync"], check=True)
        subprocess.run([QUARRY, "--root", self.root, "-qy", "install", "quarry-debian"], check=True)
        self.wait(lambda: "quarry-debian" in self.names("Packages.ListInstalled"))
        self.denied("InvalidArgument", self.anna, "Packages.Install", "as", ["other-paint"])
        (self.bin / "quarry").unlink()
        self.fake("quarry", f'echo "automatic=$QUARRY_AUTOMATIC" >>{self.t}/ran')
        self.assertEqual(self.finish(self.anna, self.anna.call("Packages.Install", "as", ["debian-paint"]))[0], "done")
        self.assertTrue(any(x.endswith(" install -- debian-paint") for x in self.ran()), self.ran())
        f = self.t / "mine.deb"
        f.write_text("x")
        os.chown(f, ANNA, ANNA)
        self.finish(self.anna, self.anna.call("Packages.Install", "as", [str(f)]))
        self.assertTrue(any(re.search(r" install -- /\S*/uploads/\d+\.deb$", x) for x in self.ran()), self.ran())
        (self.t / "ran").unlink()
        self.finish(self.anna, self.anna.call("Packages.Refresh"))  # asked for, so the first list may come
        self.assertIn("automatic=", self.ran())

    def test_copying_a_file_keeps_nobody_waiting(self):
        self.unlock(self.anna)
        f = self.t / "big.qpk"
        with open(f, "wb") as o:
            o.truncate(256 << 20)
        os.chown(f, ANNA, ANNA)
        jobs = []

        def fine():
            took, waited = self.meanwhile(lambda: jobs.append(self.anna.call("Packages.Install", "as", [str(f)])), self.ben)
            self.assertEqual(self.finish(self.anna, jobs[-1])[0], "failed")
            return waited < took / 2
        self.assertTrue(any(fine() for _ in range(3)))
        self.assertEqual(list((self.root / "var/cache/andesite/uploads").iterdir()), [])

    def test_changed_once(self):
        """Programs load the list of packages again for each of these signals."""
        self.wait(lambda: self.names("Packages.ListInstalled"))
        self.unlock(self.anna)
        self.ben.signals(1.5)
        self.finish(self.anna, self.anna.call("Packages.Install", "as", ["paint"]))
        self.assertEqual([s[2] for s in self.ben.signals(2.5)].count("Changed"), 1)
        subprocess.run([QUARRY, "--root", self.root, "-qy", "remove", "paint"], check=True)  # on the command line
        self.assertEqual([s[2] for s in self.ben.signals(2.5)].count("Changed"), 1)

    def test_background_process(self):
        """An install script may leave something running that keeps quarry's standard error open."""
        self.wait(lambda: self.names("Packages.ListInstalled"))
        (self.bin / "quarry").unlink()
        self.fake("quarry", "sleep 20 &\nexit 0")
        self.unlock(self.anna)
        first = self.anna.call("Packages.Install", "as", ["paint"])
        self.assertEqual(self.finish(self.anna, first)[0], "done")
        self.wait(lambda: not self.ben.get("Packages.Busy"))

    def test_cancel(self):
        self.wait(lambda: self.names("Packages.ListInstalled"))
        (self.bin / "quarry").unlink()
        self.fake("quarry", "trap 'kill $!; exit 130' INT; printf 'progress\\t10\\t1\\tDownloading\\n'; sleep 20 & wait $!")
        self.unlock(self.anna)
        first = self.anna.call("Packages.Install", "as", ["paint"])
        second = self.anna.call("Packages.Install", "as", ["lib"])
        self.wait(lambda: self.ben.get("Job.Percent", path=first) == 10)
        self.assertTrue(self.ben.get("Packages.Busy"))
        with self.assertRaises(CallError) as e:
            self.ben.call("Job.Cancel", path=first)
        self.assertEqual(e.exception.name, "AuthRequired")
        self.anna.call("Job.Cancel", path=second)
        self.assertEqual(self.finish(self.ben, second)[0], "cancelled")
        self.anna.call("Job.Cancel", path=first)
        self.assertEqual(self.finish(self.ben, first), ("cancelled", "Cancelled"))
        self.wait(lambda: not self.ben.get("Packages.Busy"))

    def test_options(self):
        self.assertTrue(self.ben.get("Packages.AutoCheck"))
        self.unlock(self.anna)
        self.anna.call("Packages.SetAutoInstall", "b", True)
        self.anna.call("Packages.SetAutoCheck", "b", False)
        self.assertEqual(self.read("etc/andesite/updates.conf"), "auto_install=yes\nauto_check=no\n")


class ProgramsTest(Base):
    """What may be opened as the administrator."""
    def prepare(self):
        # says who it is and what it got, to the "compositor"
        self.program = self.put("usr/libexec/gpartedbin", f"#!{sys.executable} -I\nimport os, socket, time\n"
                                "s = socket.socket(fileno=int(os.environ['WAYLAND_SOCKET']))\n"
                                "s.send(repr((os.getuid(), os.getsid(0) == os.getpid(), os.environ.get('LANG'), os.environ.get('DISPLAY'), os.sys.argv[1:])).encode())\n"
                                "s.recv(1)\n", 0o755)
        self.put("etc/locale.conf", "LANG=de_DE.UTF-8\n")
        self.package("gparted", "origin = trixie\ndepend = debian-lib>=2\ndepend = musl\n")
        self.package("lib", "origin = trixie\ndepend = debian-gparted\n")  # in a circle

    def package(self, name, text):
        self.put(f"var/lib/quarry/installed/debian-{name}/info", f"name = debian-{name}\n{text}")

    def refused(self, error, client, name="gparted", kind="socket"):
        with self.assertRaises(CallError) as e:
            client._do("start", name, kind)
        self.assertEqual(e.exception.name, error, e.exception.text)
        return e.exception.text

    def test_start(self):
        self.refused("AuthRequired", self.anna)
        self.refused("AuthRequired", self.ben)
        self.unlock(self.anna)
        self.refused("InvalidArgument", self.anna, kind="file")
        for x11 in ("0", ":", ":0.0", ":0x", "host:0", ":123456"):
            with self.assertRaises(CallError) as e:
                self.anna._do("start", "gparted", "socket", x11)
            self.assertEqual(e.exception.name, "InvalidArgument")
        self.assertEqual(self.anna._do("start", "gparted", "socket"), repr((0, True, "de_DE.UTF-8", None, [])))
        # the client has closed its end, so it ends and can be opened again
        self.wait(lambda: "gparted has ended" in (self.t / "log").read_text() or None)
        self.assertIn("':12'", self.anna._do("start", "gparted", "socket", ":12"))

    def test_only_these(self):
        self.unlock(self.anna)
        for name in ("bash", "", "../gparted", "/usr/libexec/gpartedbin"):
            self.refused("NotAllowed", self.anna, name)
        self.refused("NotAllowed", self.ben, "bash")  # before a password is asked for

    def test_only_from_a_signed_archive(self):
        self.unlock(self.anna)
        self.package("lib", "origin = file\n")
        self.assertIn("debian-lib", self.refused("NotAllowed", self.anna))
        shutil.rmtree(self.root / "var/lib/quarry/installed/debian-lib")
        self.refused("NotAllowed", self.anna)

    def test_only_a_file_of_root(self):
        self.unlock(self.anna)
        self.program.chmod(0o775)
        self.refused("Unavailable", self.anna)
        self.program.chmod(0o755)
        os.chown(self.program, ANNA, ANNA)
        self.refused("Unavailable", self.anna)
        self.program.unlink()
        self.program.symlink_to("/usr/bin/env")
        self.refused("Unavailable", self.anna)


class StorageTest(Base):
    def test_unknown_devices(self):
        self.assertEqual(self.ben.call("Storage.ListVolumes"), [])
        for m in ("Mount", "Unmount", "Eject"):
            for bad in ("/dev/null", "/dev/../etc/passwd", "", "/dev/nothing"):
                self.denied("InvalidArgument", self.ben, "Storage." + m, "s", bad)


def with_users():
    """The bus refuses users the host does not know, so run where /etc/passwd has them too."""
    if os.geteuid() or os.environ.get("ANDESITED_TEST_NS"):
        return
    with tempfile.NamedTemporaryFile("w", prefix="passwd.", delete=False) as f:
        text = Path("/etc/passwd").read_text()
        have = {x.split(":")[2] for x in text.splitlines() if x.count(":") > 2}
        f.write(text.rstrip("\n") + "\n" + "".join(f"test{u}:x:{u}:{u}::/:/bin/false\n" for u in (96, 1000, 1001, 1002) if str(u) not in have))
        os.fchmod(f.fileno(), 0o644)
    script = 'mount --bind "$0" /etc/passwd && rm -f "$0" && exec "$@"'
    os.execvpe("unshare", ["unshare", "-m", "sh", "-c", script, f.name, sys.executable, "-B"] + sys.argv, dict(os.environ, ANDESITED_TEST_NS="1"))


if __name__ == "__main__":
    with_users()
    unittest.main(warnings="ignore")
