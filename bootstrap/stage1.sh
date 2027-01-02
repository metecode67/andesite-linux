#!/bin/bash
# shellcheck disable=SC2034,SC2164  # used by common.sh; step runs functions with set -e
# stage1: a seed root in build/stage1 that can compile packages natively.
#
# The first part is cross-compiled with stage0. Perl, bison, flex and pkgconf
# do not cross-compile well, so they are built inside the new root with its
# own compiler. Nothing of stage1 is ever shipped.
#
# Resumable like stage0; stamps are in build/stage1.stamps.
# shellcheck source=common.sh
. "$(dirname "$0")/common.sh"

STAGE=stage1
STAMPS=$BUILD/stage1.stamps
WORK=$BUILD/work/stage1
export PATH=$STAGE0/bin:$PATH
# without this the default is "-g -O2", which doubles the time and size
export CFLAGS="-O2 -pipe" CXXFLAGS="-O2 -pipe"
export CFLAGS_FOR_TARGET=$CFLAGS CXXFLAGS_FOR_TARGET=$CXXFLAGS
[ -e "$STAGE0/.stamps/check" ] || die "run bootstrap/stage0.sh first"
[ -e "$STAGE1/usr/bin" ] || rm -rf "$STAMPS"

CROSS=(--build="$BUILD_TRIPLE" --host="$TARGET" --prefix=/usr --sbindir=/usr/bin
	--libdir=/usr/lib --sysconfdir=/etc --localstatedir=/var)

skeleton() {
	merged_usr "$STAGE1"
	mkdir -p "$STAGE1"/{etc,proc,sys,dev,tmp,run,root,build,var/tmp}
	chmod 1777 "$STAGE1"/{tmp,var/tmp}
	echo 'root:x:0:0:root:/root:/bin/bash
nobody:x:65534:65534:nobody:/:/usr/bin/false' >"$STAGE1/etc/passwd"
	echo 'root:x:0:
tty:x:5:
nobody:x:65534:' >"$STAGE1/etc/group"
	echo '127.0.0.1 localhost' >"$STAGE1/etc/hosts"
	# libc, kernel headers and the gcc run-time libraries, as stage0 made them
	cp -a "$SYSROOT/usr/include" "$SYSROOT/usr/lib" "$STAGE1/usr/"
	ln -sf ../lib/libc.so "$STAGE1/usr/bin/ldd"
}

binutils() {
	unpack binutils
	rm -rf binutils-build && mkdir binutils-build && cd binutils-build
	../binutils/configure "${CROSS[@]}" --target="$TARGET" \
		--disable-multilib --disable-nls --disable-werror --disable-gprofng \
		--disable-gdb --enable-shared --enable-plugins \
		--enable-default-hash-style=gnu --enable-new-dtags \
		--with-lib-path=/usr/lib
	make MAKEINFO=true
	make MAKEINFO=true DESTDIR="$STAGE1" install
	rm -f "$STAGE1"/usr/lib/*.la
	cd .. && rm -rf binutils binutils-build
}

gcc() {
	unpack_gcc
	rm -rf gcc-build && mkdir gcc-build && cd gcc-build
	../gcc/configure "${CROSS[@]}" --target="$TARGET" --libexecdir=/usr/lib \
		"${GCC_COMMON[@]}" --with-build-sysroot="$SYSROOT" \
		--with-native-system-header-dir=/usr/include \
		--disable-libgomp --disable-libitm --disable-libquadmath \
		--disable-libvtv --disable-libstdcxx-pch
	make MAKEINFO=true
	make MAKEINFO=true DESTDIR="$STAGE1" install
	rm -f "$STAGE1"/usr/lib/*.la
	ln -sf gcc "$STAGE1/usr/bin/cc"
	cd .. && rm -rf gcc gcc-build
}

# cross <name> [configure options]: the plain autotools case
cross() {
	local name=$1
	shift
	unpack "$name"
	cd "$name"
	FORCE_UNSAFE_CONFIGURE=1 ./configure "${CROSS[@]}" --disable-nls "$@"
	make MAKEINFO=true
	make MAKEINFO=true DESTDIR="$STAGE1" install
	rm -f "$STAGE1"/usr/lib/*.la
	cd .. && rm -rf "$name"
}

bash_shell() {
	# musl supports getcwd(NULL, 0). Bash guesses otherwise when cross
	# compiling, and its fallback loses the cwd across the build bind mount.
	cross bash --without-bash-malloc --disable-readline bash_cv_getcwd_malloc=yes
	ln -sf bash "$STAGE1/usr/bin/sh"
}

gawk() {
	cross gawk --disable-extensions --disable-pma --without-mpfr --without-readline
	ln -sf gawk "$STAGE1/usr/bin/awk"
}

bzip2() {
	unpack bzip2
	cd bzip2
	make CC="$TARGET-gcc" AR="$TARGET-ar" RANLIB="$TARGET-ranlib" bzip2
	install -m755 bzip2 "$STAGE1/usr/bin/bzip2"
	ln -sf bzip2 "$STAGE1/usr/bin/bunzip2"
	ln -sf bzip2 "$STAGE1/usr/bin/bzcat"
	cd .. && rm -rf bzip2
}

zstd() {
	unpack zstd
	make -C zstd/programs CC="$TARGET-gcc" HAVE_ZLIB=0 HAVE_LZMA=0 HAVE_LZ4=0 zstd
	install -m755 zstd/programs/zstd "$STAGE1/usr/bin/zstd"
	rm -rf zstd
}

# native <name> <commands>: compile inside the new root
native() {
	local name=$1
	unpack "$name"
	rm -rf "$STAGE1/build/$name"
	mv "$name" "$STAGE1/build/"
	"$TOP/bootstrap/enter" /usr/bin/bash -ec "cd /build/$name; $2"
	rm -rf "$STAGE1/build/$name"
}

perl() {
	native perl './Configure -des -Dprefix=/usr -Dvendorprefix=/usr \
		-Dsitebin=/usr/bin -Dscriptdir=/usr/bin -Dcc=gcc -Dusethreads \
		-Dlibpth=/usr/lib -Dlibs="-lm" -Dman1dir=none -Dman3dir=none \
		-Duseshrplib -Accflags=-D_GNU_SOURCE
		make; make install'
}

plain='./configure --prefix=/usr --disable-nls --disable-static; make MAKEINFO=true; make MAKEINFO=true install'

# What later builds rely on: C, C++ with exceptions and threads, autotools.
check() {
	mkdir -p "$STAGE1/build/check"
	cat >"$STAGE1/build/check/a.c" <<-EOF
	#include <stdio.h>
	int main(void) { puts("C works"); return 0; }
	EOF
	cat >"$STAGE1/build/check/b.cc" <<-EOF
	#include <atomic>
	#include <iostream>
	#include <stdexcept>
	#include <thread>
	#include <vector>
	int main() {
		std::atomic<int> caught = 0;
		std::vector<std::jthread> v;
		for (int i = 0; i < 8; i++)
			v.emplace_back([&] { try { throw std::runtime_error("x"); } catch (const std::exception &) { caught++; } });
		v.clear();
		std::cout << "C++ works: " << caught << " exceptions in threads\n";
		return caught != 8;
	}
	EOF
	"$TOP/bootstrap/enter" /usr/bin/bash -exc 'cd /build/check
		gcc -O2 -Wall -o a a.c; ./a
		g++ -O2 -Wall -std=c++20 -o b b.cc; ./b; ldd ./b
		g++ -O2 -std=c++20 -static -o bs b.cc; ./bs
		perl -e "use POSIX; use threads; print threads->create(sub { \"perl works\n\" })->join"
		test -z "$(find /usr -name "*lib64*" -type d)"
		! strings -a /usr/bin/gcc | grep -i ubuntu'
	native sed "$plain; sed --version"
	rm -rf "$STAGE1/build/check"
}

# GNU make still has declarations which C23, the default of GCC 15 and later, rejects
gnu_make() { CFLAGS="$CFLAGS -std=gnu17" cross make --without-guile; }

small_tools() {
	step make gnu_make
	step bash bash_shell
	step coreutils cross coreutils --enable-no-install-program=kill,uptime --without-selinux
	step findutils cross findutils
	step grep cross grep --disable-perl-regexp
	step sed cross sed
	step gawk gawk
	# configure can only find this out by running a program
	step diffutils cross diffutils gl_cv_func_strcasecmp_works=yes
	step tar cross tar
	step gzip cross gzip
	step xz cross xz --disable-static --disable-doc
	step patch cross patch
	step m4 cross m4
	step bzip2 bzip2
	step zstd zstd
}

compiler() {
	step binutils binutils
	step gcc gcc
}

step skeleton skeleton
# "stage1.sh small": only these, to retry one while the compiler still builds
if [ "${1:-}" = small ]; then
	small_tools
	exit
fi
# The small ones are mostly single-threaded configure scripts: build the
# compiler, which is not, at the same time. Each half gets its own process
# group so stopping stage1 stops both of them and their active steps.
stop_stage1() {
	trap - INT TERM HUP
	local -a pids=()
	local p
	if [ -n "${small:-}" ]; then
		pids+=("$small")
	fi
	if [ -n "${big:-}" ]; then
		pids+=("$big")
	fi
	# Catch jobs launched just before a signal arrived, before their PID was
	# assigned to small or big.
	while IFS= read -r p; do
		if [ -n "$p" ] && [ "$p" != "${small:-}" ] && [ "$p" != "${big:-}" ]; then
			pids+=("$p")
		fi
	done < <(jobs -p 2>/dev/null || true)
	stop_groups "${pids[@]}"
	for p in "${pids[@]}"; do
		wait "$p" 2>/dev/null || true
	done
	exit 130
}

small='' big=''
trap stop_stage1 INT TERM HUP
set -m
( set +m; STAGE_GROUP=1; small_tools ) & small=$!
( set +m; STAGE_GROUP=1; compiler ) & big=$!
set +m
rc=0
wait "$small" || rc=1
small=''
wait "$big" || rc=1
big=''
trap - INT TERM HUP
[ $rc -eq 0 ] || die "stage1 is incomplete, see above"
step perl perl
step flex native flex "$plain; ln -sf flex /usr/bin/lex"
step bison native bison "$plain"
step pkgconf native pkgconf "$plain; ln -sf pkgconf /usr/bin/pkg-config"
step check check
say "stage1 is ready: $STAGE1 (enter it with bootstrap/enter)"
