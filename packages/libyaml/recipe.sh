name=libyaml
version=0.2.5
release=1
summary="YAML parser and writer"
url="https://pyyaml.org/wiki/LibYAML"
license="MIT"
sources=("https://pyyaml.org/download/libyaml/yaml-$version.tar.gz")
sha256=("c642ae9b75fee120b2d96c712538bd2cf283228d2337df2cf2988e3c02678ef4")
depends=(musl)

build() { ./configure --prefix=/usr --libdir=/usr/lib --disable-static && make -j"$JOBS"; }

package() { make DESTDIR="$PKG" install; }
