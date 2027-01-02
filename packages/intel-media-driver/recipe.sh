name=intel-media-driver
version=26.3.5
release=1
summary="Intel VA-API hardware media driver for Broadwell and newer graphics"
url="https://github.com/intel/media-driver"
license="MIT AND BSD-3-Clause"
sources=("media-driver-$version.tar.gz::https://github.com/intel/media-driver/archive/refs/tags/intel-media-$version.tar.gz")
sha256=("76f41c06cefc91d57e0b7d366b7a91b8420ec77939326491795f9fb26afca7e7")
# iHD's VA init symbol is API 1.24; use the upstream-matched GMMLib baseline.
depends=(gcc-libs "intel-gmmlib>=22.10.2" "libva>=2.24.1" libdrm)
makedepends=(cmake ninja)

build() {
	cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
		-DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_SYSCONFDIR=/etc -DLIBVA_DRIVERS_PATH=/usr/lib/dri \
		-DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_SKIP_RPATH=ON -DCMAKE_DISABLE_FIND_PACKAGE_X11=ON \
		-DENABLE_NONFREE_KERNELS=OFF -DBUILD_KERNELS=OFF -DBUILD_CMRTLIB=OFF \
		-DMEDIA_RUN_TEST_SUITE=OFF -DINSTALL_DRIVER_SYSCONF=OFF
	# Only the shared VA driver is installed; the unused static archive is huge.
	ninja -C build -j"$JOBS" iHD_drv_video
}

package() {
	DESTDIR="$PKG" cmake --install build
	install -Dm644 LICENSE.md "$PKG/usr/share/licenses/$name/LICENSE.md"
}
