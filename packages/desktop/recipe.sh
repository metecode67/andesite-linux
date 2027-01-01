name=desktop
version=$DISTRO_VERSION
release=4
summary="The complete Andesite desktop"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
# web-browser is andesite-browser, unless another package that provides it (dillo) is installed already.
# zip and unzip are the archive tools Files runs; unzip comes from libarchive.
depends=(andesite-shell pipewire wireplumber alsa-utils mpv web-browser notify-send grim orca zip unzip)
