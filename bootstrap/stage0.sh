#!/bin/bash
# shellcheck disable=SC2034,SC2164  # used by common.sh; step runs functions with set -e
# stage0: a cross toolchain for $DISTRO_TARGET, compiled by the host's gcc.
#
#   build/stage0/bin/<target>-gcc, sysroot in build/stage0/sysroot
#
# Resumable: finished steps leave a stamp in build/stage0/.stamps; delete a
# stamp (and those after it) to run a step again. The cleanup step after check
# removes temporary step directories but keeps the GCC tree, so libgcc-static,
# musl and gcc-pass2 can be rerun without rebuilding gcc-pass1.
# shellcheck source=common.sh
. "$(dirname "$0")/common.sh"

STAGE=stage0
STAMPS=$STAGE0/.stamps
WORK=$BUILD/work/stage0
export PATH=$STAGE0/bin:$PATH
# without this the default is "-g -O2", which doubles the time and size
export CFLAGS="-O2 -pipe" CXXFLAGS="-O2 -pipe"
export CFLAGS_FOR_TARGET=$CFLAGS CXXFLAGS_FOR_TARGET=$CXXFLAGS
mkdir -p "$STAGE0"

headers() {
	merged_usr "$SYSROOT"
	unpack linux
	make -C linux ARCH=x86_64 INSTALL_HDR_PATH="$SYSROOT/usr" headers_install
	rm -rf linux
}

binutils() {
	unpack binutils
	rm -rf binutils-build && mkdir binutils-build && cd binutils-build
	../binutils/configure --prefix="$STAGE0" --target="$TARGET" \
		--with-sysroot="$SYSROOT" --disable-multilib --disable-nls \
		--disable-werror --disable-gprofng --disable-gdb \
		--enable-default-hash-style=gnu --enable-new-dtags \
		--with-lib-path="=/usr/lib"
	make MAKEINFO=true
	make MAKEINFO=true install
	cd .. && rm -rf binutils binutils-build
}

# One gcc tree serves both passes: first the compiler and a static libgcc,
# enough to compile musl; then, with musl in the sysroot, everything else.
gcc_pass1() {
	unpack_gcc
	rm -rf gcc-build && mkdir gcc-build && cd gcc-build
	../gcc/configure --prefix="$STAGE0" --target="$TARGET" \
		--with-sysroot="$SYSROOT" "${GCC_COMMON[@]}" \
		--disable-libgomp --disable-libitm --disable-libquadmath \
		--disable-libvtv --disable-libstdcxx-pch
	make MAKEINFO=true all-gcc
	make MAKEINFO=true install-gcc
}

libgcc_static() {
	unpack_musl
	cd musl
	make ARCH=x86_64 prefix=/usr DESTDIR="$SYSROOT" install-headers
	cd ../gcc-build
	# no libc yet, so only the static libgcc
	rm -rf "$TARGET/libgcc"
	make MAKE="make enable_shared=no" MAKEINFO=true all-target-libgcc
	make MAKE="make enable_shared=no" MAKEINFO=true install-target-libgcc
}

musl() {
	unpack_musl
	cd musl
	./configure --prefix=/usr --syslibdir=/usr/lib --target="$TARGET" \
		CC="$TARGET-gcc" CFLAGS="$ANDESITE_CFLAGS"
	make
	make DESTDIR="$SYSROOT" install
	ln -sfn libc.so "$SYSROOT/usr/lib/ld-musl-x86_64.so.1"
	cd .. && rm -rf musl
}

gcc_pass2() {
	cd gcc-build
	rm -rf "$TARGET/libgcc" gcc/libgcc*
	make MAKEINFO=true all
	make MAKEINFO=true install
	# run-time libraries that programs of stage1 link to
	cp -a "$STAGE0/$TARGET"/lib/lib{gcc_s,stdc++}.so* "$SYSROOT/usr/lib/"
	rm -f "$SYSROOT"/usr/lib/*.py
}

cleanup() {
	# Keep gcc and gcc-build for resuming the later GCC steps.
	rm -rf "$WORK/linux" "$WORK/binutils" "$WORK/binutils-build" "$WORK/musl" "$WORK/check"
}

check() {
	mkdir -p check && cd check
	cat >t.cc <<-EOF
	#include <iostream>
	#include <stdexcept>
	#include <thread>
	int main() {
		int n = 0;
		std::thread t([&] { try { throw std::runtime_error("x"); } catch (std::exception &) { n = 42; } });
		t.join();
		std::cout << n << std::endl;
		return n != 42;
	}
	EOF
	"$TARGET-g++" -O2 -o t t.cc
	"$TARGET-g++" -O2 -static -o t-static t.cc
	"$TARGET-readelf" -hld t
	"$TARGET-readelf" -h t | grep -q 'Type:.*DYN'
	"$TARGET-readelf" -l t | grep -q /lib/ld-musl-x86_64.so.1
	"$SYSROOT/usr/lib/libc.so" --library-path "$SYSROOT/usr/lib" ./t
	./t-static
	[ -z "$(find "$STAGE0" -type d -name lib64)" ]
	cd .. && rm -rf check
}

step headers headers
step binutils binutils
step gcc-pass1 gcc_pass1
step libgcc-static libgcc_static
step musl musl
step gcc-pass2 gcc_pass2
step check check
step cleanup cleanup
say "stage0 is ready: $STAGE0/bin/$TARGET-gcc"
