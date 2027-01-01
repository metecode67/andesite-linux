name=llvm
version=23.1.8
release=2
summary="LLVM compiler infrastructure: tools and headers"
url="https://llvm.org/"
license="Apache-2.0 WITH LLVM-exception"
sources=("https://github.com/llvm/llvm-project/releases/download/llvmorg-$version/llvm-project-$version.src.tar.xz")
sha256=("3c29e3e3f31b01df916fabbbf3590bb1901e6e88f96daa1891f9722a33916433")
depends=(llvm-libs zlib zstd gcc-libs)
makedepends=(cmake ninja python)
subpackages=(llvm-libs clang)
summary_llvm_libs="LLVM library, used by the graphics drivers to compile shaders for the processor"
depends_llvm_libs=(musl gcc-libs zlib zstd)
summary_clang="Clang, the C, C++ and Objective-C compiler of LLVM"
depends_clang=(llvm-libs llvm gcc musl)   # llvm has the linker plugin for -flto

tools="llvm-ar llvm-ranlib llvm-nm llvm-objcopy llvm-strip llvm-objdump llvm-readobj llvm-readelf llvm-size llvm-strings
	llvm-symbolizer llvm-addr2line llvm-cxxfilt llvm-dwarfdump llvm-profdata llvm-cov llvm-as llvm-dis llvm-link llvm-mc
	opt llc lli"

build() {
	# Only what is named here is built and installed, so that the CMake files do not ask for the static archives.
	# Mesa needs the clang library and its headers; no package or profile uses
	# clang-format, clang-scan-deps, the libclang C API or llvm-tblgen.
	local parts="LLVM LTO LLVMgold llvm-config llvm-headers cmake-exports $tools
		clang clang-cpp clang-headers clang-resource-headers clang-cmake-exports"
	CFLAGS+=" -g0" CXXFLAGS+=" -g0"
	export CFLAGS CXXFLAGS
	cmake -G Ninja -S llvm -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="-DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="-DNDEBUG" \
		-DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_SKIP_RPATH=ON -DLLVM_ENABLE_PROJECTS=clang \
		-DLLVM_TARGETS_TO_BUILD="X86;AMDGPU" -DLLVM_HOST_TRIPLE="$TARGET" -DLLVM_DEFAULT_TARGET_TRIPLE="$TARGET" \
		-DLLVM_BUILD_LLVM_DYLIB=ON -DLLVM_LINK_LLVM_DYLIB=ON -DCLANG_LINK_CLANG_DYLIB=ON -DLLVM_ENABLE_RTTI=ON \
		-DLLVM_ENABLE_ZLIB=FORCE_ON -DLLVM_ENABLE_ZSTD=FORCE_ON -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_CURL=OFF \
		-DLLVM_ENABLE_FFI=OFF -DLLVM_ENABLE_Z3_SOLVER=OFF -DLLVM_ENABLE_LIBPFM=OFF -DLLVM_BINUTILS_INCDIR=/usr/include \
		-DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF -DCLANG_INCLUDE_TESTS=OFF \
		-DLLVM_ENABLE_BINDINGS=OFF -DLLVM_PARALLEL_LINK_JOBS=1 -DLLVM_INSTALL_UTILS=OFF \
		-DCLANG_VENDOR="$DISTRO_NAME" -DLLVM_DISTRIBUTION_COMPONENTS="$(echo $parts | tr ' ' ';')"
	ninja -C build -j"$JOBS" -l$((JOBS * 3 / 2)) distribution
}

package() {
	DESTDIR="$PKG" ninja -C build install-distribution
	# The linker's plugin for -flto. It stays here with libLTO, because the CMake files of LLVM look for both.
	mkdir -p "$PKG/usr/lib/bfd-plugins"
	ln -s ../LLVMgold.so "$PKG/usr/lib/bfd-plugins/LLVMgold.so"
}

package_llvm_libs() {
	mkdir -p "$SUBPKG/usr/lib"
	mv "$PKG"/usr/lib/libLLVM*.so.* "$SUBPKG/usr/lib/"
}

package_clang() {
	mkdir -p "$SUBPKG"/usr/{bin,lib/cmake,include}
	mv "$PKG"/usr/bin/*clang* "$SUBPKG/usr/bin/"
	mv "$PKG"/usr/lib/clang "$PKG"/usr/lib/libclang* "$SUBPKG/usr/lib/"
	mv "$PKG/usr/lib/cmake/clang" "$SUBPKG/usr/lib/cmake/"
	mv "$PKG"/usr/include/clang* "$SUBPKG/usr/include/"
	if [ -d "$PKG/usr/share/clang" ]; then mkdir -p "$SUBPKG/usr/share"; mv "$PKG/usr/share/clang" "$SUBPKG/usr/share/"; fi
}
