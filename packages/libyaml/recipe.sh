name=libyaml
version=0.2.7
release=2
summary="YAML parser and writer"
url="https://pyyaml.org/wiki/LibYAML"
license="MIT"
sources=("https://github.com/yaml/libyaml/releases/download/$version/yaml-$version.tar.gz")
sha256=("0c39256b8be0fc689f5c7bfdea1bc9f3fb1fd648468fd3cc6fd375e09ffb6f13")
depends=(musl)

build() { ./configure --prefix=/usr --libdir=/usr/lib --disable-static && make -j"$JOBS"; }

package() { make DESTDIR="$PKG" install; }
