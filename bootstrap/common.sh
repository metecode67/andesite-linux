#!/bin/bash
# Shared helpers for stage0.sh and stage1.sh. Source this, do not run it.
# shellcheck disable=SC2034,SC2054  # variables are used by the sourcing scripts
set -euo pipefail

TOP=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)
# shellcheck source=../distro.conf
. "$TOP/distro.conf"

TARGET=$DISTRO_TARGET
BUILD_TRIPLE=x86_64-pc-linux-gnu
BUILD=$(realpath -m "${ANDESITE_BUILD:-$TOP/build}")
# Nested calls to bootstrap/enter run from a different working directory.
export ANDESITE_BUILD=$BUILD
SOURCES=$BUILD/sources
LOGS=$BUILD/logs
STAGE0=$BUILD/stage0
SYSROOT=$STAGE0/sysroot
STAGE1=$BUILD/stage1
CPUS=${ANDESITE_JOBS:-$(nproc)}
[[ $CPUS =~ ^[1-9][0-9]*$ ]] || { echo "error: ANDESITE_JOBS must be a positive integer" >&2; exit 1; }
export MAKEFLAGS=${MAKEFLAGS:--j$CPUS -l$((CPUS * 3 / 2))}
export LC_ALL=C TZ=UTC0 SOURCE_DATE_EPOCH
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS CC CXX CONFIG_SITE PKG_CONFIG_PATH
umask 022

say() { printf '\033[1m==> %s\033[0m\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

# fetch <file>: keep a verified copy of the pinned source in the shared cache.
fetch() (
	local file url sum dest part
	read -r file url sum < <(awk -v f="$1" '$1 == f' "$TOP/bootstrap/sources.list") ||
		die "$1 is not in bootstrap/sources.list"
	mkdir -p "$SOURCES"
	dest=$SOURCES/$file
	if [ -f "$dest" ] && printf '%s  %s\n' "$sum" "$dest" | sha256sum --check --status; then
		return 0
	fi
	say "fetching $file"
	# Verify a private temporary file before replacing the cache entry; parallel
	# fetches must not see or remove each other's partial downloads.
	part=$(mktemp "$SOURCES/.$file.part.XXXXXX")
	trap 'rm -f -- "$part"' EXIT
	trap 'exit 130' INT TERM HUP
	curl -fSL --retry 5 --retry-delay 5 -o "$part" "$url" || die "could not fetch $file"
	printf '%s  %s\n' "$sum" "$part" | sha256sum --check --status ||
		die "$file does not match its pinned sha256"
	chmod 0644 "$part"
	mv -fT -- "$part" "$dest"
)

# srcfile <name>: the file of sources.list which starts with "<name>-<digit>"
srcfile() {
	awk -v n="$1" '$1 ~ "^" n "-[0-9]" { print $1; exit }' "$TOP/bootstrap/sources.list"
}

# unpack <name>: fresh copy of a source tree in $WORK/<name>, prints nothing
unpack() {
	local file
	file=$(srcfile "$1")
	[ -n "$file" ] || die "no source called $1"
	fetch "$file"
	rm -rf "${WORK:?}/$1"
	mkdir -p "$WORK/$1"
	tar -xf "$SOURCES/$file" -C "$WORK/$1" --strip-components=1 --no-same-owner
}

# unpack_gcc: gcc with gmp, mpfr and mpc inside its tree, and no lib64
unpack_gcc() {
	local lib
	unpack gcc
	for lib in gmp mpfr mpc; do
		unpack $lib
		mv "$WORK/$lib" "$WORK/gcc/$lib"
	done
	sed -i '/m64=/s/lib64/lib/' "$WORK/gcc/gcc/config/i386/t-linux64"
	# gmp's "long long" probe is not valid C23
	sed -i '/long long t1;/,+1s/()/(...)/' "$WORK/gcc/gmp/configure"
}

# unpack_musl: musl with the security fixes of the musl package
unpack_musl() {
	local p
	unpack musl
	for p in "$TOP"/packages/musl/*.patch; do
		patch -d "$WORK/musl" -p1 --quiet <"$p"
	done
}

# stop_groups <pgid>...: stop process groups within a bounded time. A child
# that ignores TERM is killed after a short grace period, and no unbounded
# wait runs before the escalation can happen.
stop_groups() {
	[ "$#" -gt 0 ] || return 0
	local -a pids=("$@")
	local i=0 any p
	for p in "${pids[@]}"; do
		kill -TERM -- "-$p" 2>/dev/null || true
	done
	while :; do
		any=0
		for p in "${pids[@]}"; do
			if kill -0 -- "-$p" 2>/dev/null; then
				any=1
			fi
		done
		[ "$any" -eq 0 ] && return 0
		if [ "$i" -ge 40 ]; then
			for p in "${pids[@]}"; do
				kill -KILL -- "-$p" 2>/dev/null || true
			done
			return 0
		fi
		sleep 0.05
		i=$((i + 1))
	done
}

# stop_step: interrupt the active step's whole process group, including curl
# and compiler children, so a stopped bootstrap leaves no work behind. Inside
# a stage1 parallel group the whole group is stopped by stop_stage1 instead.
stop_step() {
	trap - INT TERM HUP
	if [ -n "${STAGE_GROUP:-}" ]; then
		exit 130
	fi
	local -a pids=()
	local p
	if [ -n "${step_child:-}" ]; then
		pids+=("$step_child")
	else
		while IFS= read -r p; do
			if [ -n "$p" ]; then
				pids+=("$p")
			fi
		done < <(jobs -p 2>/dev/null || true)
	fi
	stop_groups "${pids[@]}"
	for p in "${pids[@]}"; do
		wait "$p" 2>/dev/null || true
	done
	exit 130
}

# step <name> <function>: run once, output to the log, stamp when finished
step() {
	local name=$1 log
	shift
	[ -e "$STAMPS/$name" ] && return 0
	mkdir -p "$STAMPS" "$LOGS" "$WORK"
	log=$LOGS/$STAGE-$name.log
	say "$STAGE: $name"
	local start=$SECONDS rc=0
	step_child=''
	# Install the trap before starting the child so a signal during group
	# setup still stops the job; the fallback to jobs -p in stop_step covers
	# the gap before step_child is assigned.
	trap stop_step INT TERM HUP
	if [ -z "${STAGE_GROUP:-}" ]; then
		set -m
	fi
	(set +m; set -e; cd "$WORK"; "$@") >"$log" 2>&1 </dev/null &
	step_child=$!
	if [ -z "${STAGE_GROUP:-}" ]; then
		set +m
	fi
	wait "$step_child" || rc=$?
	trap - INT TERM HUP
	step_child=
	if [ $rc -ne 0 ]; then
		tail -n 30 "$log" >&2
		die "$STAGE: $name failed, see $log"
	fi
	echo "$((SECONDS - start))s" >"$STAMPS/$name"
}

# merged_usr <root>: the directory skeleton and /usr links of the distribution
merged_usr() {
	local d
	mkdir -p "$1"/usr/{bin,lib,include,share}
	for d in bin sbin; do ln -sfn usr/bin "$1/$d"; done
	for d in lib lib64; do ln -sfn usr/lib "$1/$d"; done
	ln -sfn bin "$1/usr/sbin"
	ln -sfn lib "$1/usr/lib64"
}

# GCC options which define the ABI and defaults; the same in every stage and
# in packages/gcc.
GCC_COMMON=(
	--disable-multilib --disable-nls --disable-libsanitizer --disable-libssp
	--disable-symvers --disable-bootstrap --disable-werror
	--enable-languages=c,c++ --enable-default-pie --enable-default-ssp
	--enable-__cxa_atexit --enable-initfini-array --enable-threads=posix
	--enable-shared --enable-tls --enable-cet=auto --with-arch=x86-64
	--with-linker-hash-style=gnu
	--with-pkgversion="$DISTRO_NAME"
)
