#!/bin/bash
# Starts Redis, PostgreSQL, MariaDB, Mosquitto and nginx from Debian as the ordinary user
# test, asks each one something and stops it, on an unpacked Andesite.
# As root: tests/debian/servers.sh ROOT
# after trial.sh has prepared ROOT, or with PREPARE=1.
set -eu
root=$(realpath "$1") here=$(realpath "$(dirname "$0")")
# shellcheck source=tests/debian/inside.sh
. "$here/inside.sh"
[ -z "${PREPARE-}" ] || { prepare; inside root 'quarry sync'; }

inside root 'quarry --yes install debian-redis-server debian-postgresql debian-mariadb-server debian-mosquitto debian-mosquitto-clients debian-nginx > /tmp/servers-install.log 2>&1 || { tail -40 /tmp/servers-install.log; exit 1; }; rm -f /tmp/servers-install.log'

rm -rf "$root/home/test/servers"
install -d -o 1000 -g 1000 "$root/home/test" "$root/home/test/servers"
cat > "$root/home/test/servers/run" <<'INNER'
#!/bin/bash
# Runs one server as the ordinary user; never as root.
set -eu
name=$1
base=/home/test/servers/$name
user=$(id -un)
pid=
cleanup() {
	[ -n "${pid:-}" ] || return 0
	if kill -0 "$pid" 2>/dev/null; then
		kill "$pid" 2>/dev/null || true
		for _ in 1 2 3 4 5 6 7 8 9 10; do
			kill -0 "$pid" 2>/dev/null || break
			sleep 0.2
		done
		kill -9 "$pid" 2>/dev/null || true
	fi
	wait "$pid" 2>/dev/null || true
	pid=
}
trap cleanup EXIT

redis_run() {
	rm -rf "$base"
	mkdir -p "$base/data"
	cat > "$base/redis.conf" <<EOF
bind 127.0.0.1
port 16379
daemonize no
dir $base/data
pidfile $base/redis.pid
logfile $base/redis.log
save ""
appendonly no
EOF
	redis-server "$base/redis.conf" &
	pid=$!
	for _ in {1..100}; do
		if [ "$(redis-cli -h 127.0.0.1 -p 16379 ping 2>/dev/null || true)" = PONG ]; then
			# Stop only the child we launched, never a server reached by a client.
			if ! kill -TERM "$pid" || ! wait "$pid"; then
				echo "Redis did not stop cleanly" >&2
				return 1
			fi
			pid=
			echo "OK redis: PONG on 127.0.0.1:16379"
			return 0
		fi
		kill -0 "$pid" 2>/dev/null || break
		sleep 0.1
	done
	cat "$base/redis.log" >&2 || true
	return 1
}

postgres_run() {
	rm -rf "$base"
	mkdir -p "$base/data" "$base/socket"
	local pgbin=
	for d in /usr/lib/postgresql/*/bin; do
		[ -x "$d/initdb" ] && pgbin=$d
	done
	[ -n "$pgbin" ] || { echo "no PostgreSQL binaries in /usr/lib/postgresql" >&2; return 1; }
	"$pgbin/initdb" -D "$base/data" -U "$user" -A trust --encoding=UTF8 --locale=C >"$base/initdb.log" 2>&1 || {
		cat "$base/initdb.log" >&2
		return 1
	}
	"$pgbin/postgres" -D "$base/data" -k "$base/socket" -p 15432 -c listen_addresses= -c shared_buffers=16MB >"$base/postgres.log" 2>&1 &
	pid=$!
	for _ in {1..200}; do
		if [ "$("$pgbin/psql" -h "$base/socket" -p 15432 -U "$user" -d postgres -AtqX -c 'SELECT 1' 2>/dev/null || true)" = 1 ]; then
			"$pgbin/pg_ctl" -D "$base/data" -m fast -w stop >/dev/null 2>&1 || kill "$pid" 2>/dev/null || true
			wait "$pid" || true
			pid=
			echo "OK postgresql: SELECT 1 returned 1"
			return 0
		fi
		kill -0 "$pid" 2>/dev/null || break
		sleep 0.1
	done
	cat "$base/postgres.log" >&2 || true
	return 1
}

mariadb_run() {
	rm -rf "$base"
	mkdir -p "$base/data"
	mariadb-install-db --no-defaults --basedir=/usr --datadir="$base/data" --force \
		--auth-root-authentication-method=socket --auth-root-socket-user="$user" --skip-test-db >"$base/install-db.log" 2>&1 || {
		cat "$base/install-db.log" >&2
		return 1
	}
	cat > "$base/my.cnf" <<EOF
[mariadbd]
basedir=/usr
datadir=$base/data
socket=$base/mariadb.sock
pid-file=$base/mariadb.pid
skip-networking
log-error=$base/mariadb.log
lc-messages-dir=/usr/share/mariadb
plugin-dir=/usr/lib/mysql/plugin
innodb_buffer_pool_size=16M
performance_schema=OFF
EOF
	mariadbd --defaults-file="$base/my.cnf" &
	pid=$!
	for _ in {1..300}; do
		if [ "$(mariadb --no-defaults --socket="$base/mariadb.sock" -u "$user" -NBe 'SELECT 1' 2>/dev/null || true)" = 1 ]; then
			mariadb-admin --no-defaults --socket="$base/mariadb.sock" -u "$user" shutdown >/dev/null 2>&1 || kill "$pid" 2>/dev/null || true
			wait "$pid" || true
			pid=
			echo "OK mariadb: SELECT 1 returned 1"
			return 0
		fi
		kill -0 "$pid" 2>/dev/null || break
		sleep 0.1
	done
	cat "$base/mariadb.log" >&2 || true
	return 1
}

mosquitto_run() {
	rm -rf "$base"
	mkdir -p "$base"
	cat > "$base/mosquitto.conf" <<EOF
listener 18884 127.0.0.1
allow_anonymous true
persistence false
log_dest stderr
EOF
	mosquitto -c "$base/mosquitto.conf" >"$base/mosquitto.log" 2>&1 &
	pid=$!
	for _ in {1..100}; do
		if mosquitto_pub -h 127.0.0.1 -p 18884 -r -t andesite/test -m ok >/dev/null 2>&1 &&
			[ "$(mosquitto_sub -h 127.0.0.1 -p 18884 -t andesite/test -C 1 -W 5 2>/dev/null || true)" = ok ]; then
			kill "$pid" 2>/dev/null || true
			wait "$pid" || true
			pid=
			echo "OK mosquitto: message ok"
			return 0
		fi
		kill -0 "$pid" 2>/dev/null || break
		sleep 0.1
	done
	cat "$base/mosquitto.log" >&2 || true
	return 1
}

nginx_run() {
	rm -rf "$base"
	mkdir -p "$base/docroot" "$base/tmp"/{client,proxy,fastcgi,uwsgi,scgi}
	echo "andesite nginx" > "$base/docroot/index.html"
	cat > "$base/nginx.conf" <<EOF
worker_processes 1;
pid $base/nginx.pid;
error_log $base/nginx-error.log notice;
events {
	worker_connections 64;
}
http {
	access_log off;
	client_body_temp_path $base/tmp/client;
	proxy_temp_path $base/tmp/proxy;
	fastcgi_temp_path $base/tmp/fastcgi;
	uwsgi_temp_path $base/tmp/uwsgi;
	scgi_temp_path $base/tmp/scgi;
	server {
		listen 127.0.0.1:18080;
		server_name localhost;
		root $base/docroot;
		index index.html;
	}
}
EOF
	nginx -p "$base" -c "$base/nginx.conf" -g 'daemon off;' >"$base/nginx.log" 2>&1 &
	pid=$!
	for _ in {1..100}; do
		if { exec 3<>/dev/tcp/127.0.0.1/18080; } 2>/dev/null; then
			printf 'GET / HTTP/1.0\r\nHost: localhost\r\n\r\n' >&3
			IFS= read -r -t 5 -d '' response <&3 || true
			exec 3<&-
			case $response in
			*" 200 "*"andesite nginx"*)
				kill -QUIT "$pid" 2>/dev/null || true
				wait "$pid" || true
				pid=
				echo "OK nginx: GET / returned 200"
				return 0 ;;
			esac
		fi
		kill -0 "$pid" 2>/dev/null || break
		sleep 0.1
	done
	cat "$base/nginx-error.log" "$base/nginx.log" >&2 || true
	return 1
}

case $name in
redis) redis_run ;;
postgresql) postgres_run ;;
mariadb) mariadb_run ;;
mosquitto) mosquitto_run ;;
nginx) nginx_run ;;
*) echo "unknown server: $name" >&2; exit 2 ;;
esac
INNER
chown 1000:1000 "$root/home/test/servers/run"
chmod 755 "$root/home/test/servers/run"

# inside() isolates mounts, not network sockets. Run each server and its client
# in a fresh network namespace; the fixed loopback ports must never reach a
# listener on the host. If unshare or bringing up this namespace's lo fails,
# do not fall back to the host network.
run_server() {
	unshare --net -- bash -c '
		set -eu
		here=$1 root=$2 name=$3
		ip link set dev lo up
		. "$here/inside.sh"
		inside test "bash /home/test/servers/run $name"
	' _ "$here" "$root" "$1"
}

failed=0
for name in redis postgresql mariadb mosquitto nginx; do
	printf '== %s\n' "$name"
	if ! run_server "$name"; then
		printf 'FAILED %s\n' "$name" >&2
		failed=1
	fi
done
exit "$failed"
