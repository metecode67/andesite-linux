# What servers from Debian need

Debian's packages of servers install their programs, and nothing that systemd's units or the install scripts
would do: no user, no directory in `/var` or `/run`, no first database. This is what each needed to run
as an ordinary user, in the foreground and with everything of its own in one directory (`DIR`), as it would run
under dinit. `servers.sh` starts them this way, asks each something and stops it, in a network of their own:

```sh
sudo PREPARE=1 tests/debian/servers.sh ROOT  # ROOT: an unpacked Andesite, which gets changed
```

| Server | First steps | Command | Signal to stop | Why Debian's own settings do not do |
|---|---|---|---|---|
| Redis | an empty `DIR/data` | `redis-server --daemonize no --dir DIR/data` | TERM | `/etc/redis/redis.conf` goes to the background and writes to `/var/lib/redis`, `/var/log/redis` and `/run/redis` |
| PostgreSQL | `initdb -D DIR/data -A peer -E UTF8` | `postgres -D DIR/data -k DIR` | INT; with TERM it waits until everybody has left | `psql` and `pg_ctlcluster` of Debian look for a cluster in `/etc/postgresql`. The programs are in `/usr/lib/postgresql/VERSION/bin` |
| MariaDB | `mariadb-install-db --datadir=DIR/data --auth-root-authentication-method=socket --auth-root-socket-user=USER` | `mariadbd --datadir=DIR/data --socket=DIR/socket --pid-file=DIR/pid` | TERM | `/etc/mysql` has its socket and PID file in `/run/mysqld` |
| Mosquitto | none | `mosquitto -c FILE` | TERM | `/etc/mosquitto/mosquitto.conf` writes to `/var/log/mosquitto` and `/var/lib/mosquitto`. Without a file it listens to this computer only |
| nginx | none | `nginx -e stderr -p DIR -c FILE` with `daemon off;` | QUIT, which lets answers end | `/etc/nginx/nginx.conf` wants root for port 80, the user `www-data`, `/var/log/nginx`, `/var/lib/nginx` and `/run/nginx.pid` |

For nginx, `FILE` names the PID file and the five directories for temporary files (`client_body_temp_path`,
`proxy_temp_path`, `fastcgi_temp_path`, `uwsgi_temp_path`, `scgi_temp_path`).

So a service for one of these needs a user, a directory of this user, one command before the first start and
one to run. None of them needs root, unless it listens below port 1024.
