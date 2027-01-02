#!/usr/bin/env python3
"""Units of systemd as dinit services: text in, text or a refusal out."""
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/debian"))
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

PLAIN = "[Service]\nUser=someone\nExecStart=/usr/bin/x\n"


class Units(unittest.TestCase):
    def refused(self, text, why=""):
        with self.assertRaisesRegex(ValueError, why, msg=text):
            units.convert(text)

    def has(self, text, *lines):
        r = units.convert(text).splitlines()
        for line in lines:
            self.assertIn(line, r)
        return r

    def test_whole(self):
        self.assertEqual(units.convert("""\
# A server
[Unit]
Description=Files "over" #HTTP
Documentation=man:darkhttpd(8)
After=network-online.target remote-fs.target
Wants=network-online.target

[Service]
Type=notify
User=www-data
Environment=A=1 "B=two words"
ExecStart=/usr/sbin/serve --dir '/srv/my files' \\
  ; a comment in between
  --port 8080
Restart=on-failure
RestartSec=1min 500ms
TimeoutStopSec=0

[Install]
WantedBy=multi-user.target
Alias=files.service"""), """\
# Made from a unit of systemd
# It was to wait for an address, which may come later here
description = "Files over HTTP"
type = process
command = /usr/bin/env A=1 "B=two words" /usr/sbin/serve --dir "/srv/my files" --port 8080
run-as = www-data
load-options: export-passwd-vars
working-dir = /
depends-on: sysinit
waits-for: network
after: network
log-type = buffer
restart = on-failure
restart-delay = 60.5
restart-limit-interval = 10
restart-limit-count = 5
start-timeout = 90
stop-timeout = 0
""")

    def test_debian(self):
        """Debian's own units: what protects them is missing in dinit, or they start as root."""
        for unit, why in ((REDIS, "PIDFile|Group"), (POSTGRES_CLUSTER, "AssertPathExists"), (POSTGRES_META, "ExecReload"), (MOSQUITTO, "ExecReload"), (NGINX, "ConditionFile")):
            self.refused(unit, why)

    def test_root(self):
        for user in ("", "User=root\n", "User=0\n", "User=1000\n", "User=Root\n", "User=%i\n", "User=\n", "User=a\nUser=root\n", "User=a b\n", "DynamicUser=yes\n"):
            self.refused("[Service]\nExecStart=/usr/bin/x\n" + user)
        for prefix in "-@:+!|":
            self.refused(f"[Service]\nUser=a\nExecStart={prefix}/usr/bin/x\n", "path")

    def test_unknown(self):
        """Nothing that protects is dropped, also when it hides behind the end of a line."""
        for line in ("NoNewPrivileges=yes", "ProtectSystem=strict", "Group=x", "UMask=077", "PrivateTmp=no", "user=b", "EnvironmentFile=/etc/x", "ExecStartPre=/bin/x", "Bad"):
            self.refused(PLAIN + line)
        for end in ("\\\\", "\\ ", "\\\t", "\\\\\\"):
            self.refused("[Service]\nUser=a\nExecStart=/bin/echo tag" + end + "\nNoNewPrivileges=yes\n")
            self.refused(PLAIN + "SyslogIdentifier=x" + end + "\nUser=root\n")
        for text in ("\ufeff" + PLAIN, PLAIN.replace("\n", "\r\n"), PLAIN + "# a\rUser=root\n", PLAIN + "\0", PLAIN + "SyslogIdentifier=x\\", PLAIN + "[Socket]\n",
                     PLAIN + "[Unit\n", "ExecStart=/x\n" + PLAIN, PLAIN + "# " + "a" * units.MAX):
            self.refused(text)
        self.refused("[Service]\nUser=a\nExecStart=/bin/echo \\x41\n", "backslash")

    def test_commands(self):
        for value in ("/bin/a ; /bin/b", "/bin/a $B", "/bin/a %i", "bin/a", "'/bin/a", "/bin/a 'say \"x\"'", "/bin/a=b"):
            self.refused(f"[Service]\nUser=a\nExecStart={value}\n")
        self.refused(PLAIN + "ExecStart=/bin/b\n", "twice")
        self.refused("[Service]\nUser=a\n", "nothing")
        self.has("[Service]\nUser=a\nExecStart=/bin/a #b '' x\u00a0y\n", 'command = /bin/a "#b" "" "x\u00a0y"')
        for value in ("A", "1A=2", "A=$B", "A=%h"):
            self.refused(PLAIN + f"Environment={value}\n")

    def test_lives(self):
        """What dinit would take for something else."""
        for lines in ("Type=forking", "Type=dbus", "Type=oneshot", "RemainAfterExit=yes", "Type=oneshot\nRemainAfterExit=yes\nRestart=always", "ExecStop=/bin/stop",
                      "Restart=on-abort", "StandardOutput=null\nStandardError=journal", "StandardError=null", "StandardOutput=inherit", "StandardOutput=append:/x",
                      "WorkingDirectory=~", "WorkingDirectory=-/x", "WorkingDirectory=/a/../b"):
            self.refused(PLAIN + lines + "\n")
        self.has(PLAIN + "Type=oneshot\nRemainAfterExit=True\nExecStop=/bin/stop now\n", "type = scripted", "stop-command = /bin/stop now", "restart = no", "start-timeout = 0")
        self.has(PLAIN + "StandardOutput=null\n", "log-type = none")
        self.has(PLAIN, "restart = no", "stop-timeout = 90", "working-dir = /", "log-type = buffer")
        self.has(PLAIN + "Restart=always\n", "restart = yes", "restart-delay = 0.1")

    def test_times(self):
        for value in ("1M", "-1", "1e3", "9" * 310, "99999999", "5x", "s", "1 2 3 x", "1us", "infinity s"):
            self.refused(PLAIN + f"TimeoutStartSec={value}\n", "TimeoutStartSec")
        for value, want in (("infinity", "0"), ("2min 30s", "150"), ("1.5", "1.5"), ("2h", "7200"), ("1 min", "60")):
            self.has(PLAIN + f"TimeoutStartSec={value}\n", f"start-timeout = {want}")
        self.refused(PLAIN + "RestartSec=infinity\nRestart=always\n")

    def test_others(self):
        for lines in ("After=postgresql.service", "Wants=a.socket", "Requires=network-online.target", "Requisite=network.target", "Conflicts=b.service", "PartOf=network.target", "Before=network.target",
                      "After=multi-user.target", "ConditionPathExists=/x"):
            self.refused("[Unit]\n" + lines + "\n" + PLAIN)
        self.refused(PLAIN + "[Install]\nWantedBy=other.service\n", "belongs")
        self.refused(PLAIN + "[Install]\nAlso=x.socket\n")
        self.assertNotIn("after: network", self.has("[Unit]\nAfter=syslog.target\n" + PLAIN, "depends-on: sysinit"))


if __name__ == "__main__":
    unittest.main()
