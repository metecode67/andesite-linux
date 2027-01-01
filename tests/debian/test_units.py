#!/usr/bin/env python3
"""Tests of systemd unit to dinit service conversion: pure text in, pure text out."""
import sys
import unittest
from pathlib import Path

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "src/debian"))
import units  # noqa: E402


# The units shipped by Debian 13 (redis-server 8.0.2-3+deb13u3,
# postgresql-common 278+deb13u1, mosquitto 2.0.21-1, nginx-common 1.26.3-3+deb13u12).
REDIS = """\
[Unit]
Description=Advanced key-value store
After=network.target
Documentation=http://redis.io/documentation, man:redis-server(1)

[Service]
Type=notify
ExecStart=/usr/bin/redis-server /etc/redis/redis.conf --supervised systemd --daemonize no
PIDFile=/run/redis/redis-server.pid
TimeoutStopSec=0
Restart=always
User=redis
Group=redis
RuntimeDirectory=redis
RuntimeDirectoryMode=2755

UMask=007
PrivateTmp=true
LimitNOFILE=65535
PrivateDevices=true
ProtectHome=true
ProtectSystem=strict
ReadWritePaths=-/var/lib/redis
ReadWritePaths=-/var/log/redis
ReadWritePaths=-/var/run/redis

CapabilityBoundingSet=
LockPersonality=true
MemoryDenyWriteExecute=true
NoNewPrivileges=true
PrivateUsers=true
ProtectClock=true
ProtectControlGroups=true
ProtectHostname=true
ProtectKernelLogs=true
ProtectKernelModules=true
ProtectKernelTunables=true
ProtectProc=invisible
RemoveIPC=true
RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX
RestrictNamespaces=true
RestrictRealtime=true
RestrictSUIDSGID=true
SystemCallArchitectures=native
SystemCallFilter=@system-service
SystemCallFilter=~ @privileged @resources

ReadWriteDirectories=-/etc/redis
NoExecPaths=/
ExecPaths=/usr/bin/redis-server /usr/lib /lib

[Install]
WantedBy=multi-user.target
Alias=redis.service
"""

POSTGRES_CLUSTER = """\
[Unit]
Description=PostgreSQL Cluster %i
AssertPathExists=/etc/postgresql/%I/postgresql.conf
RequiresMountsFor=/etc/postgresql/%I /var/lib/postgresql/%I
PartOf=postgresql.service
ReloadPropagatedFrom=postgresql.service
Before=postgresql.service
After=network.target

[Service]
Type=forking
ExecStart=-/usr/bin/pg_ctlcluster --skip-systemctl-redirect %i start
TimeoutStartSec=0
ExecStop=/usr/bin/pg_ctlcluster --skip-systemctl-redirect -m fast %i stop
TimeoutStopSec=1h
ExecReload=/usr/bin/pg_ctlcluster --skip-systemctl-redirect %i reload
PIDFile=/run/postgresql/%i.pid
SyslogIdentifier=postgresql@%i
OOMScoreAdjust=-900

[Install]
WantedBy=multi-user.target
"""

POSTGRES_META = """\
[Unit]
Description=PostgreSQL RDBMS

[Service]
Type=oneshot
ExecStart=/bin/true
ExecReload=/bin/true
RemainAfterExit=on

[Install]
WantedBy=multi-user.target
"""

MOSQUITTO = """\
[Unit]
Description=Mosquitto MQTT Broker
Documentation=man:mosquitto.conf(5) man:mosquitto(8)
After=network-online.target
Wants=network-online.target

[Service]
Type=notify
NotifyAccess=main
ExecStart=/usr/sbin/mosquitto -c /etc/mosquitto/mosquitto.conf
ExecReload=/bin/kill -HUP $MAINPID
Restart=on-failure
ExecStartPre=/bin/mkdir -m 740 -p /var/log/mosquitto
ExecStartPre=/bin/chown mosquitto:mosquitto /var/log/mosquitto
ExecStartPre=/bin/mkdir -m 740 -p /run/mosquitto
ExecStartPre=/bin/chown mosquitto:mosquitto /run/mosquitto

[Install]
WantedBy=multi-user.target
"""

NGINX = """\
[Unit]
Description=A high performance web server and a reverse proxy server
Documentation=man:nginx(8)
After=network-online.target remote-fs.target nss-lookup.target
Wants=network-online.target
ConditionFileIsExecutable=/usr/sbin/nginx

[Service]
Type=forking
PIDFile=/run/nginx.pid
ExecStartPre=/usr/sbin/nginx -t -q -g 'daemon on; master_process on;'
ExecStart=/usr/sbin/nginx -g 'daemon on; master_process on;'
ExecReload=/usr/sbin/nginx -g 'daemon on; master_process on;' -s reload
ExecStop=-/sbin/start-stop-daemon --quiet --stop --retry QUIT/5 --pidfile /run/nginx.pid
TimeoutStopSec=5
KillMode=mixed

[Install]
WantedBy=multi-user.target
"""

GOOD = """\
# Example service with the settings that can be converted.
[Unit]
Description=Example key-value store
Documentation=https://example.org/
After=network.target

[Service]
Type=simple
User=example
ExecStart=/usr/bin/example --config '/etc/example.conf' --name "two words"
WorkingDirectory=/var/lib/example
Environment="EXAMPLE_A=1" "EXAMPLE_B=two words"
Restart=on-failure
RestartSec=2s
TimeoutStartSec=1min
TimeoutStopSec=30
StandardOutput=journal

[Install]
WantedBy=multi-user.target
"""


class Conversion(unittest.TestCase):
    def test_good_unit(self):
        self.assertEqual(units.convert(GOOD), """\
description = Example key-value store
type = process
command = /usr/bin/env EXAMPLE_A=1 "EXAMPLE_B=two words" /usr/bin/example --config /etc/example.conf --name "two words"
working-dir = /var/lib/example
run-as = example
depends-on: sysinit
after: network
log-type = buffer
restart = on-failure
restart-delay = 2
start-timeout = 60
stop-timeout = 30
smooth-recovery = no
""")

    def test_mixed_environment_sources_are_refused(self):
        service = "[Service]\nUser=example\nExecStart=/usr/bin/true\n"
        defaults = 'Environment="LABEL=default value"\n'
        filename = "EnvironmentFile=/etc/example.env\n"
        # The file is read later; its assignments override Environment=.
        # A text-only converter cannot know whether any of the names overlap.
        for settings in (defaults + filename, filename + defaults):
            with self.subTest(settings=settings), self.assertRaisesRegex(ValueError, "override"):
                units.convert(service + settings)
        self.assertIn('command = /usr/bin/env "LABEL=default value" /usr/bin/true\n',
                      units.convert(service + defaults))
        self.assertIn("env-file = /etc/example.env\n", units.convert(service + filename))
        self.assertIn("env-file = /etc/example.env\n",
                      units.convert(service + defaults + "Environment=\n" + filename))
        self.assertIn('command = /usr/bin/env "LABEL=default value" /usr/bin/true\n',
                      units.convert(service + filename + "EnvironmentFile=\n" + defaults))

    def test_redis_without_hardening(self):
        text = """\
[Unit]
Description=Advanced key-value store
After=network.target
[Service]
Type=simple
ExecStart=/usr/bin/redis-server /etc/redis/redis.conf --daemonize no
Restart=always
User=redis
[Install]
WantedBy=multi-user.target
"""
        out = units.convert(text)
        self.assertIn("type = process\n", out)
        self.assertIn("command = /usr/bin/redis-server /etc/redis/redis.conf --daemonize no\n", out)
        self.assertIn("run-as = redis\n", out)
        self.assertIn("after: network\n", out)
        self.assertIn("restart = true\n", out)

    def test_forking_and_stop(self):
        out = units.convert("""\
[Service]
Type=forking
User=www-data
ExecStart=/usr/sbin/example -g "a b"
ExecStop=/usr/bin/example --stop
PIDFile=/run/example.pid
Restart=always
""")
        self.assertIn("type = bgprocess\n", out)
        self.assertIn('command = /usr/sbin/example -g "a b"\n', out)
        self.assertIn("stop-command = /usr/bin/example --stop\n", out)
        self.assertIn("pid-file = /run/example.pid\n", out)
        self.assertIn("run-as = www-data\n", out)
        self.assertIn("restart = true\n", out)
        self.assertIn("smooth-recovery = no\n", out)

    def test_oneshot_and_null_output(self):
        out = units.convert("""\
[Service]
Type=oneshot
User=example
ExecStart=/bin/true
RemainAfterExit=no
StandardOutput=null
StandardError=null
""")
        self.assertIn("type = scripted\n", out)
        self.assertIn("command = /bin/true\n", out)
        self.assertIn("log-type = none\n", out)
        self.assertIn("restart = false\n", out)
        self.assertNotIn("smooth-recovery", out)

    def test_continuation_comments_and_crlf(self):
        text = "# a comment\r\n[Unit]\r\nDescription=Line one \\\r\n    line two\r\n" \
               "[Service]\r\nUser=example\r\nExecStart=/usr/bin/echo a \\\r\n    b\r\n; another comment\r\n"
        out = units.convert(text)
        self.assertIn("description = Line one line two\n", out)
        self.assertIn("command = /usr/bin/echo a b\n", out)

    def test_bytes_and_reset_semantics(self):
        text = b"[Service]\nUser=example\nExecStart=/bin/false\nExecStart=\nExecStart=/bin/true\n"
        out = units.convert(text)
        self.assertIn("command = /bin/true\n", out)
        self.assertNotIn("/bin/false", out)

    def test_debian_units_are_refused(self):
        # Redis has a user but systemd-only hardening and notification settings.
        with self.assertRaises(ValueError) as e:
            units.convert(REDIS)
        self.assertIn("RuntimeDirectory", str(e.exception))
        # These start their daemon from root and change user themselves: refused.
        for unit in (POSTGRES_CLUSTER, POSTGRES_META, MOSQUITTO, NGINX):
            with self.subTest(unit=unit.splitlines()[0]):
                with self.assertRaises(ValueError) as e:
                    units.convert(unit)
                self.assertIn("User", str(e.exception))


class Refusals(unittest.TestCase):
    def refused(self, text, reason):
        with self.assertRaises(ValueError) as e:
            units.convert(text)
        self.assertIn(reason.lower(), str(e.exception).lower())
        return str(e.exception)

    def service(self, **settings):
        return "[Service]\n" + "".join(f"{k}={v}\n" for k, v in settings.items())

    def test_root_or_no_user(self):
        self.refused("[Service]\nExecStart=/bin/true\n", "no User")
        self.refused(self.service(User="", ExecStart="/bin/true"), "no User")
        self.refused(self.service(User="root", ExecStart="/bin/true"), "root")
        self.refused(self.service(User="0", ExecStart="/bin/true"), "root")
        self.refused(self.service(User="123", ExecStart="/bin/true"), "numeric")
        self.refused(self.service(User="bad:user", ExecStart="/bin/true"), "user name")

    def test_protective_and_unknown_settings(self):
        for setting in ("ProtectHome=true", "PrivateTmp=true", "NoNewPrivileges=true", "UMask=007",
                        "LimitNOFILE=65535", "CapabilityBoundingSet=", "RestrictSUIDSGID=true",
                        "SystemCallFilter=@system-service", "ReadWritePaths=-/var/lib/x", "KillMode=mixed",
                        "RuntimeDirectory=example", "ExecStartPre=/bin/true", "ExecReload=/bin/kill -HUP $MAINPID",
                        "Group=example", "RemainAfterExit=yes", "NoSuchSetting=1"):
            with self.subTest(setting=setting):
                key = setting.partition("=")[0]
                text = "[Service]\nUser=example\nExecStart=/bin/true\n" + setting + "\n"
                self.refused(text, key)

    def test_unit_and_install_refusals(self):
        self.refused("[Unit]\nConditionPathExists=/etc/x\n" + self.service(User="example", ExecStart="/bin/true"),
                     "ConditionPathExists")
        self.refused("[Unit]\nRequires=other.service\n" + self.service(User="example", ExecStart="/bin/true"),
                     "Requires")
        self.refused(self.service(User="example", ExecStart="/bin/true") + "[Install]\nWantedBy=multi-user.target\n"
                     "Unknown=x\n", "Unknown")

    def test_bad_types_and_commands(self):
        for text, reason in [
            (self.service(User="example", Type="notify", ExecStart="/bin/true"), "notify"),
            (self.service(User="example", Type="dbus", ExecStart="/bin/true"), "Type"),
            (self.service(User="example", Type="forking", ExecStart="/bin/true"), "PIDFile"),
            (self.service(User="example", Type="simple", PIDFile="/run/x.pid", ExecStart="/bin/true"), "PIDFile"),
            (self.service(User="example", ExecStart="-/bin/true"), "prefix"),
            (self.service(User="example", ExecStart="true"), "absolute"),
            (self.service(User="example", ExecStart="/bin/sh -c 'echo %i'"), "specifier"),
            (self.service(User="example", ExecStart="/bin/echo $HOME"), "variable"),
            (self.service(User="example", ExecStart="/bin/echo 'unclosed"), "command"),
            ("[Service]\nUser=example\nExecStart=/bin/true\nExecStart=/bin/false\n", "one ExecStart"),
            (self.service(User="example"), "no ExecStart"),
            (self.service(User="example", ExecStart="/bin/true", Restart="on-abnormal"), "Restart"),
            (self.service(User="example", ExecStart="/bin/true", Restart="always", Type="oneshot"), "oneshot"),
            (self.service(User="example", ExecStart="/bin/true", TimeoutStopSec="soon"), "time"),
            (self.service(User="example", ExecStart="/bin/true", Environment="NOTANASSIGNMENT"), "Environment"),
            (self.service(User="example", ExecStart="/bin/true", StandardOutput="tty"), "StandardOutput"),
            (self.service(User="example", ExecStart="/bin/true", WorkingDirectory="relative"), "WorkingDirectory"),
        ]:
            with self.subTest(text=text):
                self.refused(text, reason)

    def test_damaged_and_oversized_input(self):
        self.refused("User=example\n", "outside a section")
        self.refused("[Service]\nnot a setting\n", "Setting=Value")
        self.refused("[Service]\nUser=example\nExecStart=/bin/true \\\n", "unfinished continuation")
        self.refused("[Socket]\nListenStream=/run/x\n", "Socket")
        self.refused("[Service]\nUser=example\nExecStart=/bin/true\n#" + "x" * units.MAX_UNIT, "too large")
        self.refused("[Service]\nUser=example\0\nExecStart=/bin/true\n", "control")
        self.refused(b"[Service]\nUser=example\nExecStart=/bin/true\n\xff", "UTF-8")
        with self.assertRaises(ValueError):
            units.convert(b"[Service]\nUser=example\nExecStart=/bin/true\n" + b"x" * units.MAX_UNIT)


if __name__ == "__main__":
    unittest.main()
