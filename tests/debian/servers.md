# Servers from Debian, started by an ordinary user

Debian's server packages install their programs but none of their systemd units, and their
maintainer scripts never run (see [foreign.md](../../docs/foreign.md)). This table records what
`tests/debian/servers.sh` does to start Redis, PostgreSQL, MariaDB, Mosquitto and nginx by hand
as the ordinary user `test` (uid 1000), ask each one something and stop it. No server and no
Debian maintainer script runs as root.

Each server gets its own directory under `/home/test/servers/NAME`, owned by `test`, with its
data, socket, pid, log and private configuration in it. The script uses high loopback ports (and
MariaDB only a Unix socket). Before each server runs, the root-side test harness creates a
private network namespace and brings up only its loopback
interface. It fails if this cannot be done, rather than using the host network. The server and
clients themselves still run as the ordinary user, and their fixed ports cannot reach a listener
on the host.
It installs these Debian 13 packages: `debian-redis-server`, `debian-postgresql`,
`debian-mariadb-server`, `debian-mosquitto`, `debian-mosquitto-clients` and `debian-nginx`.

| Server (Debian 13 package) | Directories it needs as an ordinary user | Settings it needs | First steps |
|---|---|---|---|
| **Redis** (`redis-server` 8.0.2) | A writable `data/` directory for `dir`; the config, pid and log files in its user directory. Debian's `/var/lib/redis`, `/run/redis` and `/var/log/redis` are not writable by `test`; the `redis-tools` postinst would have created the `redis` user and those directories. | Own `redis.conf`: `bind 127.0.0.1`, `port 16379`, `daemonize no`, `dir`, `pidfile`, `logfile`, `save ""`, `appendonly no`. Debian's `/etc/redis/redis.conf` is readable, but it sets `daemonize yes`, `pidfile /run/redis/redis-server.pid`, `logfile /var/log/redis/redis-server.log` and `dir /var/lib/redis`; the `redis-server` postinst would make the file owned by `redis:redis`, mode 0640. | Write the config, start `redis-server redis.conf` in the foreground; no database initialisation is needed. Ask `redis-cli -h 127.0.0.1 -p 16379 ping` -> `PONG`. Stop the launched process with SIGTERM and require a clean exit. (It has persistence disabled.) |
| **PostgreSQL** (`postgresql` -> `postgresql-17` 17.12) | An empty `data/` directory for `initdb`, a writable `socket/` directory and a log file. Debian's install scripts would have created the `postgres` user, `/var/lib/postgresql/17/main`, `/etc/postgresql/17/main`, `/var/run/postgresql` and `/var/log/postgresql`; none of that exists here. | Use the binaries in `/usr/lib/postgresql/17/bin` directly: `/usr/bin/psql` is a wrapper that expects a Debian cluster under `/etc/postgresql`. Run `initdb -D data -U test --auth=trust --encoding=UTF8 --locale=C`; start `postgres -D data -k socket -p 15432 -c listen_addresses= -c shared_buffers=16MB` (own socket directory, no TCP listener; 15432 is the socket's port). | Initialise the cluster as `test` with `initdb` (Debian's `pg_createcluster` never runs). Start `postgres`, ask `psql -h socket -p 15432 -U test -d postgres -AtqX -c 'SELECT 1'` -> `1`. Stop with `pg_ctl -D data -m fast -w stop`. |
| **MariaDB** (`mariadb-server` 11.8.9) | A writable `data/` directory, plus the socket, pid and log paths. Debian's install scripts would have created the `mysql` user, `/var/lib/mysql`, `/run/mysqld`, `/var/log/mysql` and `/etc/mysql/debian.cnf`. The installed `/etc/mysql/mariadb.conf.d/50-server.cnf` sets `pid-file=/run/mysqld/mysqld.pid` and `/etc/mysql/mariadb.cnf` sets `socket=/run/mysqld/mysqld.sock`; neither is writable for `test`. | Own `my.cnf` passed with `--defaults-file`: `basedir=/usr`, `datadir`, `socket`, `pid-file`, `skip-networking`, `log-error`, `lc-messages-dir=/usr/share/mariadb`, `plugin-dir=/usr/lib/mysql/plugin`, `innodb_buffer_pool_size=16M`, `performance_schema=OFF`. Initialise with `mariadb-install-db --no-defaults --basedir=/usr --datadir=data --force --auth-root-authentication-method=socket --auth-root-socket-user=test --skip-test-db`, which creates `root@localhost` and a second all-privilege `test@localhost` account for the OS user `test`. | Run `mariadb-install-db` as `test` to create the system tables and the `test@localhost` socket account, then start `mariadbd --defaults-file=my.cnf`. Ask `mariadb --no-defaults --socket=socket -u test -NBe 'SELECT 1'` -> `1`. Stop with `mariadb-admin --no-defaults --socket=socket -u test shutdown`. |
| **Mosquitto** (`mosquitto` 2.0.21 + `mosquitto-clients`) | Nothing persistent with `persistence false`; a log file or stderr. Debian's `/var/lib/mosquitto`, `/var/log/mosquitto` and `/run/mosquitto` are not writable by `test`; the postinst would create the `mosquitto` user and fix ownership of `/var/lib/mosquitto` and the log file. The installed `/etc/mosquitto/mosquitto.conf` logs to `/var/log/mosquitto/mosquitto.log` and persists in `/var/lib/mosquitto/`. | Own config: `listener 18884 127.0.0.1`, `allow_anonymous true`, `persistence false`, `log_dest stderr`. The client commands (`mosquitto_pub`, `mosquitto_sub`) are in the separate `mosquitto-clients` package. | Write the config and start `mosquitto -c mosquitto.conf` in the foreground; no initialisation is needed. Ask with a retained publish (`mosquitto_pub -h 127.0.0.1 -p 18884 -r -t andesite/test -m ok`) and a subscriber (`mosquitto_sub -h 127.0.0.1 -p 18884 -t andesite/test -C 1 -W 5`) -> `ok`. Stop with SIGTERM and wait. |
| **nginx** (`nginx` 1.26.3 + `nginx-common`) | A prefix with `docroot/` and five writable temp directories (`client_body_temp_path`, `proxy_temp_path`, `fastcgi_temp_path`, `uwsgi_temp_path`, `scgi_temp_path`), plus pid and error log paths. Debian's `/etc/nginx/nginx.conf` uses `user www-data`, `pid /run/nginx.pid`, logs in `/var/log/nginx`, and its default site serves `/var/www/html` on port 80 with root-owned logs; the postinst would have created the log files and the default page as root. | Own config without a `user` line: `worker_processes 1`, pid and error log in the user directory, temp paths in it, `http` with `access_log off`, and one server on `127.0.0.1:18080` with `root` its own `docroot/` and `index index.html`. No system module include is needed for a static page. | Write the docroot index and temp directories, then start `nginx -p prefix -c nginx.conf -g 'daemon off;'` in the foreground. Ask with an HTTP `GET /` through bash `/dev/tcp/127.0.0.1/18080` -> `200` and the page text. Stop with SIGQUIT and wait. |

The settings in each row are relative to the server's directory, except the installed system
paths named in the table. The small memory settings for PostgreSQL and MariaDB are only to keep
the test light.

Run it on an unpacked Andesite root with `PREPARE=1` (or after `trial.sh` has prepared the root).
The test host needs `unshare` with network namespace support and the `ip` command from iproute2.
The package preparation step still needs access to the Debian repository; no server test has
access to the host's network:

```sh
sudo PREPARE=1 tests/debian/servers.sh ROOT
```

The script prints `OK NAME: ...` for each server after stopping it, and exits non-zero if any
server cannot start or answer. Its working files and helper remain under
`ROOT/home/test/servers` for inspection; the next run replaces them.

## Evidence and limits

The startup commands in the table were exercised on extracted Debian 13 packages, not on an
unpacked Andesite root. The isolated test runner was additionally checked with scratch command
stubs: a refusal to create the network namespace or bring up its loopback stops all five
tests before any client runs; a nonzero exit of the spawned Redis child is no longer reported
as success. Those tests do not create a real network namespace or start an actual service.
A successful proof run on the matching Andesite root is still needed for all five servers.
