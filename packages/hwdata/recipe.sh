name=hwdata
version=0.414
release=1
summary="Hardware identification databases"
url="https://github.com/vcrhonek/hwdata"
license="GPL-2.0-or-later"
sources=("hwdata-$version.tar.gz::https://github.com/vcrhonek/hwdata/archive/refs/tags/v$version.tar.gz")
sha256=("553944a95d4ffedab13745a16a9fa552394f05b273b4a8318b11b0d456b23159")

build() { ./configure --prefix=/usr --libdir=/usr/lib --datadir=/usr/share --disable-blacklist; }

package() { make DESTDIR="$PKG" install; }
