#!/bin/sh
# Use real tar/gzip and only disposable files.
set -eu
tgz=$1
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"

printf 'requested data\n' > 'family photos'
printf 'wrong\n' > family
printf 'wrong\n' > photos
printf 'literal brackets\n' > '[a]'
printf 'wrong\n' > a
printf 'leading dash\n' > ./-dash

"$tgz" 'backup file' 'family photos' '[a]' '-dash'
test "$(tar -tzf 'backup file.tgz')" = 'family photos
[a]
-dash'
tar -xOf 'backup file.tgz' 'family photos' | cmp - 'family photos'

# GNU tar normally unquotes backslash escapes even in command-line names.
# Include both distinct files so the wrong lookup would silently save data.
printf 'literal backslash data\n' > 'name\npair'
printf 'unrelated data\n' > "$(printf 'name\npair')"
"$tgz" 'literal backup' 'name\npair'
test "$(tar --quoting-style=literal -tzf 'literal backup.tgz')" = 'name\npair'
tar --no-unquote -xOf 'literal backup.tgz' -- 'name\npair' | cmp - 'name\npair'
"$tgz" - 'name\npair' > literal-stdout.tgz
test "$(tar --quoting-style=literal -tzf literal-stdout.tgz)" = 'name\npair'
tar --no-unquote -xOf literal-stdout.tgz -- 'name\npair' | cmp - 'name\npair'
cp 'backup file.tgz' expected.tgz
if "$tgz" 'backup file' a; then
	echo 'tgz unexpectedly replaced an archive' >&2
	exit 1
fi
cmp expected.tgz 'backup file.tgz'

if "$tgz" missing 'family photos' absent; then
	echo 'tgz unexpectedly succeeded with missing input' >&2
	exit 1
fi
test ! -e missing.tgz

ln -s nonexistent linked.tgz
if "$tgz" linked 'family photos'; then
	echo 'tgz unexpectedly followed a missing symlink target' >&2
	exit 1
fi
test -L linked.tgz
test ! -e nonexistent
mkfifo pipe.tgz
# Guard against waiting on an existing named pipe.
if timeout 3 "$tgz" pipe 'family photos'; then
	echo 'tgz unexpectedly wrote to a named pipe' >&2
	exit 1
else
	test "$?" -ne 124
fi
test -p pipe.tgz

# Explicit standard output, and observe the status of tar through gzip.
"$tgz" - 'family photos' > stdout.tgz
tar -xOf stdout.tgz 'family photos' | cmp - 'family photos'
if "$tgz" - absent > failed-stdout; then
	echo 'tgz stdout unexpectedly succeeded with missing input' >&2
	exit 1
fi
test ! -e ./-.tgz

# A named archive inside the source directory must not include its
# temporary output. Directory and source names both contain spaces.
mkdir 'source dir'
printf 'nested\n' > 'source dir/data'
"$tgz" 'source dir/whole' 'source dir'
test "$(tar -tzf 'source dir/whole.tgz')" = 'source dir/
source dir/data'

# With no source arguments, both documented default forms archive ".".
mkdir default
printf 'default source\n' > default/item
(
	cd default
	"$tgz" > ../default-stdout.tgz
	test "$(tar -tzf ../default-stdout.tgz)" = './
./item'
	"$tgz" named
	test "$(tar -tzf named.tgz)" = './
./item'
)

# Deterministically simulate another writer publishing a file during
# compression. The archive command must fail without replacing that file.
real_gzip=$(command -v gzip)
export real_gzip
target="$work/racing.tgz"
export target
mkdir bin
cat > bin/gzip <<'SH'
#!/bin/sh
set -e
"$real_gzip" "$@"
printf 'other writer\n' > "$target"
SH
chmod +x bin/gzip
if PATH="$work/bin:$PATH" "$tgz" racing 'family photos'; then
	echo 'tgz unexpectedly overwrote a concurrent writer' >&2
	exit 1
fi
test "$(cat racing.tgz)" = 'other writer'

# A failed compressor cannot leave a seemingly successful backup either.
cat > bin/gzip <<'SH'
#!/bin/sh
printf partial
exit 3
SH
if PATH="$work/bin:$PATH" "$tgz" compression-failed 'family photos'; then
	echo 'tgz unexpectedly succeeded with a failing compressor' >&2
	exit 1
fi
test ! -e compression-failed.tgz

# All named-output paths, including failures, clean up their scratch file.
test -z "$(find . -name '.tgz.tmp.*' -print)"
