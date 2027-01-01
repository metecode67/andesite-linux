#!/bin/sh
# Exercise the installed merger, including an input error with a readable sibling.
set -eu
bin=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"

printf '10:00:00.000200 close(3) = 0\n' > log.100
printf '10:00:00.000100 read(3, "", 0) = 0' > log.101
printf '101 10:00:00.000100 read(3, "", 0) = 0\n100 10:00:00.000200 close(3) = 0\n' > expected
"$bin" log > actual
cmp expected actual

chmod 000 log.100
if [ ! -r log.100 ]; then
	if "$bin" log > actual 2> errors; then
		echo 'partial trace on a real read error was reported as success' >&2
		exit 1
	fi
	test -s errors
fi
chmod 600 log.100

# The package builder may run as root. Simulate a processing failure on
# the second file, after some readable output has already entered the pipe.
export REAL_SED
REAL_SED=$(command -v sed)
mkdir mock-bin
cat > mock-bin/sed <<'SED'
#!/bin/sh
case "$2" in
	's/^\('*)
		if ! IFS= read -r line && [ -z "$line" ]; then
			echo 'failed to read trace line' >&2
			exit 2
		fi
		case "$line" in
			*'read(3,'*)
				echo 'test: trace processing failed' >&2
				exit 2
				;;
		esac
		printf '%s\n' "$line" | "$REAL_SED" "$@"
		;;
	*) exec "$REAL_SED" "$@" ;;
esac
SED
chmod +x mock-bin/sed
if PATH="$tmp/mock-bin:$PATH" "$bin" log > actual 2> errors; then
	echo 'a failed log processing stage was reported as success' >&2
	exit 1
fi
grep -Fq 'test: trace processing failed' errors

if "$bin" absent > actual 2> errors; then exit 1; fi
grep -Fq 'strace output not found' errors

# A sorter can fail after producing its output. A successful final grep
# must not hide that exit status either.
rm mock-bin/sed
REAL_SORT=$(command -v sort)
export REAL_SORT
cat > mock-bin/sort <<'SORT'
#!/bin/sh
"$REAL_SORT" "$@"
echo 'test: sorting failed' >&2
exit 2
SORT
chmod +x mock-bin/sort
if PATH="$tmp/mock-bin:$PATH" "$bin" log > actual 2> errors; then
	echo 'a failed sorting stage was reported as success' >&2
	exit 1
fi
grep -Fq 'test: sorting failed' errors

printf 'this is not a trace\n' > malformed.100
if "$bin" malformed > actual 2> errors; then exit 1; fi
grep -Fq 'files do not look like log files' errors
