#!/bin/bash
# Starts servers from Debian as an ordinary user, asks each something and stops it: what servers.md says.
# As root: tests/debian/servers.sh ROOT, after trial.sh has prepared ROOT (or with PREPARE=1). ROOT gets
# changed. The servers see a network of their own, without any other computer.
set -eu
[ "$(realpath "$1")" != / ] || { echo "ROOT is a system that may break, not this one" >&2; exit 2; }
root=$(realpath "$1") here=$(realpath "$(dirname "$0")")
# shellcheck source=tests/debian/inside.sh
. "$here/inside.sh"
[ -z "${PREPARE-}" ] || { prepare; inside root 'quarry sync'; }
inside root 'quarry --yes install debian-redis-server debian-postgresql debian-mariadb-server debian-mosquitto debian-mosquitto-clients debian-nginx > /tmp/install.log 2>&1 ||
	{ tail -40 /tmp/install.log; exit 1; }'

rm -rf "$root/home/test/servers"
install -d -o 1000 -g 1000 "$root/home/test/servers"
cat > "$root/home/test/servers.sh" <<'E'
# serve SIGNAL ANSWER QUESTION COMMAND...: the command stays in the foreground, as under dinit
serve() {
	local signal=$1 want=$2 ask=$3 got='' pid i rc=0
	shift 3
	"$@" > log 2>&1 < /dev/null &
	pid=$!
	for ((i = 0; ; i++)); do
		got=$(timeout 5 bash -c "$ask" 2> /dev/null) || got=
		# First whether it is there: something else could have answered
		kill -0 $pid 2> /dev/null || { wait $pid || rc=$?; echo "$name ended by itself ($rc)"; return 1; }
		[ "$got" != "$want" ] || break
		[ $i -lt 100 ] || { kill -9 $pid; echo "$name gave no answer but '$got'"; return 1; }
		sleep 0.2
	done
	kill -s "$signal" $pid
	for ((i = 0; i < 100; i++)); do kill -0 $pid 2> /dev/null || break; sleep 0.1; done
	[ $i -lt 100 ] || { kill -9 $pid; echo "$name did not stop"; return 1; }
	wait $pid || rc=$?
	[ $rc = 0 ] || { echo "$name stopped with $rc"; return 1; }
	echo "$name answered '$got' after $SECONDS s and stopped"
}

name=$1 d=/home/test/servers/$1
mkdir "$d"; cd "$d"
case $name in
redis)
	mkdir data
	serve TERM PONG 'redis-cli -p 6379 ping' redis-server --bind 127.0.0.1 --port 6379 --daemonize no --dir "$d/data" ;;
postgresql)
	PATH=$(echo /usr/lib/postgresql/*/bin):$PATH
	initdb -D data -U test -A peer -E UTF8 --locale=C > init.log 2>&1 || { tail init.log; exit 1; }
	serve INT 1 "psql -h $d -U test -d postgres -AtqX -c 'SELECT 1'" postgres -D data -k "$d" -c listen_addresses= ;;
mariadb)
	mariadb-install-db --no-defaults --datadir="$d/data" --auth-root-authentication-method=socket --auth-root-socket-user=test --skip-test-db > init.log 2>&1 ||
		{ tail init.log; exit 1; }
	serve TERM 1 "mariadb --no-defaults -S $d/socket -u test -NBe 'SELECT 1'" mariadbd --no-defaults --datadir="$d/data" --socket="$d/socket" --pid-file="$d/pid" --skip-networking ;;
mosquitto)
	printf 'listener 1883 127.0.0.1\nallow_anonymous true\n' > conf
	serve TERM ok 'mosquitto_pub -r -t a -m ok; mosquitto_sub -t a -C 1 -W 3' mosquitto -c conf ;;
nginx)
	mkdir www; echo hello > www/index.html
	cat > conf <<-C
		daemon off; pid $d/pid; error_log stderr;
		events {}
		http {
			access_log off;
			$(for x in client_body proxy fastcgi uwsgi scgi; do echo "${x}_temp_path $d/$x;"; done)
			server { listen 127.0.0.1:8080; root $d/www; }
		}
	C
	serve QUIT hello 'exec 3<> /dev/tcp/127.0.0.1/8080; printf "GET / HTTP/1.0\r\n\r\n" >&3; tail -n 1 <&3' nginx -e stderr -p "$d" -c "$d/conf" ;;
ended) ! serve TERM ok 'echo ok' false ;; # another one answers in its place
deaf) ! serve TERM ok 'echo ok' bash -c 'trap "" TERM; while :; do sleep 1; done' ;;
esac || { tail -n 20 log; exit 1; }
E

export root
export -f inside
bad=0
for name in ended deaf redis postgresql mariadb mosquitto nginx; do
	# Everything that is left ends with the first process
	timeout -k 5 180 unshare -n -p -f --kill-child bash -c "ip link set lo up; inside test 'bash servers.sh $name'" || { echo "FAILED: $name"; bad=1; }
done
exit $bad
